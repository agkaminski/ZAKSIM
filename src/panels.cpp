/* ZAKSIM - window of the debugger: menu, code, registers, MMU, stack and breakpoints */

#include "panels.h"

#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "imgui_internal.h"

using namespace ImGui;

static const char *const areaNames[] = { "Common 0", "Bank", "Common 1" };

Panels::Panels(Session &session) : s(session), d(session.d), m(session.m), draft()
{
	bool floppies = m->type == machine_zak180;

	windows = {
		{ "Disassembly", &Panels::disassembly, true },
		{ "Registers", &Panels::registers, true },
		{ "MMU", &Panels::mmu, true },
		{ "Stack", &Panels::stack, true },
		{ "Call stack", &Panels::callStack, true },
		{ "Breakpoints", &Panels::breakpoints, true },
		{ "Logical memory", &Panels::logicalMemory, true },
		{ "Physical memory", &Panels::physicalMemory, true },
		{ "VRAM", &Panels::videoMemory, true },
		{ floppies ? "Floppy image" : "CF image", &Panels::diskImage, true },
		{ "Z180 I/O", &Panels::cpuIo, true },
		{ "I/O space", &Panels::portSpace, true },
		{ floppies ? "FDC 82077" : "CF card", floppies ? &Panels::fdc : &Panels::cf, true },
		{ "PIO", &Panels::pio, true },
		{ "AY-3-8912", &Panels::sound, true },
		{ "VGA", &Panels::video, true },
		{ "Keyboard", &Panels::keyboard, true }
	};
	disk.space = floppies ? Space::floppy1 : Space::cf;
	logical.cursor = 0x8000;
	logical.scroll = true;
}

/* ---------- Common parts ---------- */

const char *panels_fileName(const char *path)
{
	const char *slash = (path != nullptr) ? strrchr(path, '/') : nullptr;

	return (slash != nullptr) ? slash + 1 : (path != nullptr) ? path : "";
}

void panels_field(const char *name, const char *format, ...)
{
	va_list args;

	TextColored(colour::dim, "%s", name);
	SameLine(CalcTextSize("0").x * 14);
	va_start(args, format);
	TextV(format, args);
	va_end(args);
}

void Panels::edit(const std::string &title, uint32_t value, unsigned digits,
	const std::function<void(uint32_t)> &apply)
{
	editTitle = title;
	editMax = (digits >= 8) ? 0xffffffff : (1u << (4 * digits)) - 1;
	snprintf(editText, sizeof(editText), "%0*X", (int)digits, (unsigned)value);
	editApply = apply;
	editOpen = 2;
	editWrong = false;
}

void Panels::editDialog()
{
	bool ok;

	/* The focus given by the click would close it if it was opened in the same frame */
	if (editOpen != 0 && --editOpen == 0) {
		OpenPopup("Change");
	}
	if (!BeginPopup("Change")) {
		return;
	}
	TextColored(colour::dim, "%s", editTitle.c_str());
	if (IsWindowAppearing()) {
		SetKeyboardFocusHere();
	}
	SetNextItemWidth(CalcTextSize("0").x * 24);
	ok = InputText("##value", editText, sizeof(editText),
		ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
	SameLine();
	ok = Button("Set") || ok;
	if (ok) {
		int32_t number;

		editWrong = !debug_evaluate(d, editText, &number) || (uint32_t)number > editMax;
		if (!editWrong) {
			editApply((uint32_t)number);
			CloseCurrentPopup();
		}
	}
	if (editWrong) {
		TextColored(colour::changed, "Expected a hexadecimal number up to %X", editMax);
	}
	EndPopup();
}

/* A value that can be clicked to change it */
void Panels::value(const char *name, uint32_t v, uint32_t old, unsigned digits, float labelWidth,
	const std::function<void(uint32_t)> &apply)
{
	float x = GetCursorPosX();

	TextColored(colour::dim, "%s", name);
	SameLine();
	SetCursorPosX(x + CalcTextSize("0").x * labelWidth);
	PushStyleColor(ImGuiCol_Text, (s.showChanges() && v != old) ? colour::changed : GetStyleColorVec4(ImGuiCol_Text));
	Text("%0*X", (int)digits, (unsigned)v);
	PopStyleColor();
	if (s.paused && apply) {
		if (IsItemHovered()) {
			ImVec2 min = GetItemRectMin(), max = GetItemRectMax();

			GetWindowDrawList()->AddLine(ImVec2(min.x, max.y), max, GetColorU32(colour::accent));
			SetMouseCursor(ImGuiMouseCursor_Hand);
		}
		if (IsItemClicked()) {
			edit(name, v, digits, apply);
		}
	}
}

void Panels::goTo(uint16_t addr)
{
	cursor = addr;
	showCursor = true;
	SetWindowFocus("Disassembly");
}

void Panels::goToPc()
{
	cursor = m->cpu.pc;
	showCursor = true;
}

void Panels::showLogical(uint16_t addr)
{
	logical.cursor = addr;
	logical.nibble = 0;
	logical.follow = 0;
	logical.scroll = true;
	SetWindowFocus("Logical memory");
}

void Panels::showPhysical(uint32_t addr)
{
	physical.cursor = addr;
	physical.nibble = 0;
	physical.scroll = true;
	SetWindowFocus("Physical memory");
}

/* ---------- Menu, toolbar and layout ---------- */

void Panels::menu()
{
	if (!BeginMainMenuBar()) {
		return;
	}
	if (BeginMenu("File")) {
		if (MenuItem("Load symbols...")) {
			s.request = Request::loadSymbols;
		}
		for (unsigned i = 0; i < d->setsCount; ++i) {
			PushID((int)i);
			if (BeginMenu(panels_fileName(d->sets[i].path))) {
				MenuItem("Enabled", nullptr, &d->sets[i].enabled);
				if (MenuItem("Remove")) {
					debug_removeSymbols(d, i);
				}
				EndMenu();
			}
			PopID();
		}
		Separator();
		if (MenuItem("Save physical memory...")) {
			s.request = Request::saveMemory;
		}
		Separator();
		if (MenuItem("Hide the debugger", "Ctrl+Alt+D")) {
			close = true;
		}
		EndMenu();
	}
	if (BeginMenu("Run")) {
		if (MenuItem(s.paused ? "Continue" : "Pause", "F5", false, s.hasRom)) {
			s.paused ? s.resume() : s.pause();
		}
		if (MenuItem("Step into", "F11", false, s.paused && s.hasRom)) {
			s.stepInto();
		}
		if (MenuItem("Step over", "F10", false, s.paused && s.hasRom)) {
			s.stepOver();
		}
		if (MenuItem("Step out", "Shift+F11", false, s.paused && s.hasRom)) {
			s.stepOut();
		}
		if (MenuItem("Run to cursor", "F4", false, s.paused && s.hasRom)) {
			s.runTo(cursor);
		}
		Separator();
		if (MenuItem("Set PC to cursor", nullptr, false, s.paused)) {
			m->cpu.pc = cursor;
			m->cpu.halted = false;
			m->cpu.sleeping = false;
		}
		if (MenuItem("Reset", "Ctrl+Alt+R", false, s.hasRom)) {
			s.reset();
		}
		EndMenu();
	}
	if (BeginMenu("Breakpoints")) {
		if (MenuItem("Toggle at cursor", "F9")) {
			toggleBreakpoint(cursor);
		}
		if (MenuItem("Add...")) {
			newBreakpoint(debug_execute, false, cursor, cursor);
		}
		Separator();
		if (MenuItem("Enable all")) {
			enableAll(true);
		}
		if (MenuItem("Disable all")) {
			enableAll(false);
		}
		if (MenuItem("Remove all")) {
			while (d->count != 0) {
				debug_remove(d, d->count - 1);
			}
		}
		EndMenu();
	}
	if (BeginMenu("View")) {
		if (MenuItem("Go to address...", "Ctrl+G")) {
			focusGo = true;
		}
		if (MenuItem("Go to PC", "Ctrl+P")) {
			goTo(m->cpu.pc);
		}
		Separator();
		MenuItem("Physical addresses in code", nullptr, &physicalColumn);
		MenuItem("Bytes of instructions", nullptr, &bytesColumn);
		EndMenu();
	}
	if (BeginMenu("Window")) {
		for (Window &w : windows) {
			MenuItem(w.name, nullptr, &w.open);
		}
		Separator();
		if (MenuItem("Restore the layout")) {
			resetLayout = true;
		}
		EndMenu();
	}
	EndMainMenuBar();
}

void Panels::command(const char *label, bool enabled, const std::function<void()> &run)
{
	BeginDisabled(!enabled);
	if (Button(label)) {
		run();
	}
	EndDisabled();
	SameLine();
}

void Panels::toolbar()
{
	uint64_t cycles = m->cpu.cycles;
	bool paused = s.paused, steps = paused && s.hasRom;

	PushStyleColor(ImGuiCol_Button, ImVec4(.16f, .45f, .25f, 1));
	PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(.2f, .56f, .31f, 1));
	PushStyleColor(ImGuiCol_ButtonActive, ImVec4(.24f, .65f, .36f, 1));
	command(paused ? "Continue  F5###run" : "Pause  F5###run", s.hasRom, [&] { paused ? s.resume() : s.pause(); });
	PopStyleColor(3);
	command("Step into  F11", steps, [&] { s.stepInto(); });
	command("Step over  F10", steps, [&] { s.stepOver(); });
	command("Step out  Shift+F11", steps, [&] { s.stepOut(); });
	command("Run to cursor  F4", steps, [&] { s.runTo(cursor); });
	command("Reset", s.hasRom, [&] { s.reset(); });

	SameLine(0, 24);
	AlignTextToFramePadding();
	if (!s.hasRom) {
		TextColored(colour::symbol, "No EPROM image");
	}
	else if (s.paused) {
		TextColored(colour::symbol, "Paused%s%s", (d->reason[0] != '\0') ? ": " : "", d->reason);
	}
	else {
		TextColored(colour::good, "Running");
	}
	SameLine(0, 24);
	TextColored(colour::dim, "%s   cycle %llu   %.6f s", machine_name(m), (unsigned long long)cycles,
		(double)cycles / MACHINE_HZ);
}

void Panels::shortcuts()
{
	const ImGuiIO &io = GetIO();

	if (IsKeyPressed(ImGuiKey_F5, false) && s.hasRom) {
		s.paused ? s.resume() : s.pause();
	}
	else if (IsKeyPressed(ImGuiKey_F11)) {
		io.KeyShift ? s.stepOut() : s.stepInto();
	}
	else if (IsKeyPressed(ImGuiKey_F10)) {
		s.stepOver();
	}
	else if (IsKeyPressed(ImGuiKey_F4, false)) {
		s.runTo(cursor);
	}
	else if (IsKeyPressed(ImGuiKey_F9, false)) {
		toggleBreakpoint(cursor);
	}
	else if (io.KeyCtrl && !io.KeyAlt && IsKeyPressed(ImGuiKey_G, false)) {
		focusGo = true;
	}
	else if (io.KeyCtrl && !io.KeyAlt && IsKeyPressed(ImGuiKey_P, false)) {
		goTo(m->cpu.pc);
	}
}

void Panels::layout(ImGuiID id, ImVec2 size)
{
	ImGuiID upper, lower, left, middle, right, lowerLeft, lowerRight, rightUp, rightDown, middleUp, middleDown;

	DockBuilderRemoveNode(id);
	DockBuilderAddNode(id, (ImGuiDockNodeFlags)ImGuiDockNodeFlags_DockSpace);
	DockBuilderSetNodeSize(id, size);
	DockBuilderSplitNode(id, ImGuiDir_Down, .37f, &lower, &upper);
	DockBuilderSplitNode(upper, ImGuiDir_Left, .42f, &left, &upper);
	DockBuilderSplitNode(upper, ImGuiDir_Left, .46f, &middle, &right);
	DockBuilderSplitNode(middle, ImGuiDir_Up, .52f, &middleUp, &middleDown);
	DockBuilderSplitNode(right, ImGuiDir_Up, .52f, &rightUp, &rightDown);
	DockBuilderSplitNode(lower, ImGuiDir_Left, .5f, &lowerLeft, &lowerRight);

	const ImGuiID places[] = { left, middleUp, middleDown, rightUp, rightUp, rightDown, lowerLeft, lowerLeft,
		lowerLeft, lowerLeft, lowerRight, lowerRight, lowerRight, lowerRight, lowerRight, lowerRight, lowerRight };
	for (ImGuiID place : places) {
		/* Tabs have their own buttons */
		DockBuilderGetNode(place)->SetLocalFlags((ImGuiDockNodeFlags)ImGuiDockNodeFlags_NoCloseButton);
	}
	for (size_t i = 0; i < windows.size(); ++i) {
		DockBuilderDockWindow(windows[i].name, places[i]);
		windows[i].open = true;
	}
	DockBuilderFinish(id);
	settle = 6;
}

void Panels::draw()
{
	const ImGuiViewport *viewport = GetMainViewport();
	const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoDocking |
		ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus;
	float bar = GetFrameHeight() + 2 * GetStyle().WindowPadding.y;
	ImVec2 pos, size;
	ImGuiID id;

	shortcuts();
	if (seenStops != s.stops) {
		seenStops = s.stops;
		cursor = m->cpu.pc;
		showCursor = true;
	}
	menu();

	pos = viewport->WorkPos;
	size = viewport->WorkSize;
	SetNextWindowPos(pos);
	SetNextWindowSize(ImVec2(size.x, bar));
	Begin("Toolbar", nullptr, flags);
	toolbar();
	End();

	pos.y += bar;
	size.y -= bar;
	SetNextWindowPos(pos);
	SetNextWindowSize(size);
	PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
	Begin("Panels", nullptr, flags);
	PopStyleVar();
	id = GetID("panels");
	if (DockBuilderGetNode(id) == nullptr || resetLayout) {
		layout(id, size);
		resetLayout = false;
	}
	DockSpace(id);
	End();

	for (Window &w : windows) {
		if (w.open) {
			if (Begin(w.name, &w.open)) {
				(this->*w.draw)();
			}
			End();
		}
	}
	if (settle != 0) {
		/* Activate the most useful tabs. The one with the focus is chosen in the next frame. */
		const char *const active[] = { "Disassembly", "Logical memory", "Stack",
			(m->type == machine_zak180) ? "FDC 82077" : "CF card" };

		if (--settle < IM_ARRAYSIZE(active)) {
			SetWindowFocus(active[settle]);
		}
	}

	Begin("Panels");
	editDialog();
	breakpointDialog();
	End();
}

/* ---------- Disassembly ---------- */

int Panels::findExecute(uint16_t addr) const
{
	uint32_t physicalAddr = z180_translate(&m->cpu, addr);

	for (unsigned i = 0; i < d->count; ++i) {
		const struct debug_breakpoint *b = &d->breakpoints[i];
		uint32_t a = b->physical ? physicalAddr : addr;

		if (b->event == debug_execute && a >= b->from && a <= b->to) {
			return (int)i;
		}
	}

	return -1;
}

void Panels::toggleBreakpoint(uint16_t addr)
{
	int index = findExecute(addr);

	if (index < 0) {
		debug_add(d, debug_execute, false, addr, addr);
	}
	else {
		debug_remove(d, (unsigned)index);
	}
}

void Panels::enableAll(bool enable)
{
	for (unsigned i = 0; i < d->count; ++i) {
		d->breakpoints[i].enabled = enable;
	}
	debug_update(d);
}

/* Instructions have different lengths, so look for a sequence that ends at the address */
uint16_t Panels::previous(uint16_t addr) const
{
	for (int back = 24; back > 0; --back) {
		int at = addr - back, last = at;

		if (at < 0) {
			continue;
		}
		while (at < addr) {
			struct disasm code;

			debug_disasm(d, (uint16_t)at, &code);
			last = at;
			at += code.length;
		}
		if (at == addr) {
			return (uint16_t)last;
		}
	}

	return (addr != 0) ? (uint16_t)(addr - 1) : 0;
}

void Panels::disassembly()
{
	const float w = CalcTextSize("0").x, h = GetTextLineHeight() + 1;
	const ImGuiIO &io = GetIO();
	const struct debug_symbol *symbol;
	ImDrawList *list = GetWindowDrawList();
	float xPhysical = w * 10, xBytes = physicalColumn ? w * 17 : w * 10,
		xText = bytesColumn ? xBytes + w * 13 : xBytes, xComment = xText + w * 22;
	float bottomY;
	ImVec2 size;
	int at, rows;

	symbol = debug_symbol(d, cursor);
	AlignTextToFramePadding();
	if (symbol != nullptr) {
		TextColored(colour::symbol, "%s", symbol->name);
		SameLine();
		TextColored(colour::dim, "  %s", panels_fileName(d->sets[symbol->set].path));
		SameLine();
	}
	else {
		TextColored(colour::dim, "No symbols here");
		SameLine();
	}
	SetCursorPosX(ImMax(GetCursorPosX(), GetContentRegionMax().x - w * 26));
	TextColored(colour::dim, "Go to:");
	SameLine();
	SetNextItemWidth(-1);
	if (focusGo) {
		SetWindowFocus();
		SetKeyboardFocusHere();
		focusGo = false;
	}
	PushStyleColor(ImGuiCol_Text, goWrong ? colour::changed : GetStyleColorVec4(ImGuiCol_Text));
	if (InputTextWithHint("##go", "address, symbol", goText, sizeof(goText),
			ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll)) {
		uint32_t target;

		goWrong = !debug_parseAddress(d, goText, &target) || target > 0xffff;
		if (!goWrong) {
			goTo((uint16_t)target);
		}
	}
	else if (IsItemEdited()) {
		goWrong = false;
	}
	PopStyleColor();

	size = GetContentRegionAvail();
	rows = (int)(size.y / h);
	if (rows < 3 || !BeginChild("code", ImVec2(0, 0), 0, ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoScrollbar)) {
		if (rows >= 3) {
			EndChild();
		}
		return;
	}
	list = GetWindowDrawList();

	if (IsWindowHovered() && io.MouseWheel != 0) {
		for (int i = 0; i < (int)ImAbs(io.MouseWheel * 3); ++i) {
			struct disasm code;

			debug_disasm(d, top, &code);
			if (io.MouseWheel > 0) {
				top = previous(top);
			}
			else if (top + code.length <= 0xffff) {
				top = (uint16_t)(top + code.length);
			}
		}
	}
	if (IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !IsAnyItemActive()) {
		struct disasm code;

		debug_disasm(d, cursor, &code);
		if (IsKeyPressed(ImGuiKey_DownArrow) && cursor + code.length <= 0xffff) {
			cursor = (uint16_t)(cursor + code.length);
			showCursor = true;
		}
		if (IsKeyPressed(ImGuiKey_UpArrow)) {
			cursor = previous(cursor);
			showCursor = true;
		}
		if (IsKeyPressed(ImGuiKey_PageUp)) {
			for (int i = 0; i < rows - 2; ++i) {
				top = previous(top);
			}
			cursor = top;
		}
		if (IsKeyPressed(ImGuiKey_PageDown)) {
			top = bottom;
			cursor = top;
		}
	}
	if (showCursor && (cursor < top || cursor >= bottom || bottom < top)) {
		top = cursor;
		for (int i = 0; i < rows / 3; ++i) {
			top = previous(top);
		}
	}

	bottomY = GetCursorScreenPos().y + size.y;
	bottom = top;
	at = top;
	while (at <= 0xffff && GetCursorScreenPos().y + h <= bottomY) {
		uint16_t addr = (uint16_t)at;
		ImVec2 p = GetCursorScreenPos();
		struct disasm code;
		char text[96];
		bool isPc = s.paused && addr == m->cpu.pc;
		int breakpoint = findExecute(addr);

		symbol = debug_symbol(d, addr);
		if (symbol != nullptr && symbol->address == addr) {
			snprintf(text, sizeof(text), "%s:", symbol->name);
			list->AddText(ImVec2(p.x + w * 4, p.y), GetColorU32(colour::symbol), text);
			Dummy(ImVec2(1, h - GetStyle().ItemSpacing.y));
			p = GetCursorScreenPos();
			if (p.y + h > bottomY) {
				break;
			}
		}

		debug_disasm(d, addr, &code);
		if (isPc) {
			list->AddRectFilled(p, ImVec2(p.x + size.x, p.y + h), IM_COL32(110, 90, 20, 200));
		}
		else if (addr == cursor) {
			list->AddRectFilled(p, ImVec2(p.x + size.x, p.y + h), IM_COL32(60, 75, 100, 150));
		}

		PushID(at);
		if (InvisibleButton("gutter", ImVec2(w * 3.5f, h - GetStyle().ItemSpacing.y + 0.01f))) {
			toggleBreakpoint(addr);
			breakpoint = findExecute(addr);
		}
		SameLine(0, 0);
		if (InvisibleButton("line", ImVec2(ImMax(size.x - w * 3.5f, w), h - GetStyle().ItemSpacing.y + 0.01f),
				ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight)) {
			cursor = addr;
			showCursor = false;
		}
		if (BeginPopupContextItem("context")) {
			cursor = addr;
			if (MenuItem("Run to cursor", "F4", false, s.paused && s.hasRom)) {
				s.runTo(addr);
			}
			if (MenuItem("Toggle breakpoint", "F9")) {
				toggleBreakpoint(addr);
			}
			if (breakpoint >= 0) {
				if (MenuItem("Breakpoint enabled", nullptr, &d->breakpoints[breakpoint].enabled)) {
					debug_update(d);
				}
				if (MenuItem("Edit breakpoint...")) {
					editBreakpoint(breakpoint);
				}
			}
			if (MenuItem("Set PC here", nullptr, false, s.paused)) {
				m->cpu.pc = addr;
				m->cpu.halted = false;
				m->cpu.sleeping = false;
			}
			Separator();
			if (code.hasAddress && !code.hasPort) {
				if (MenuItem("Go to the operand")) {
					goTo(code.address);
				}
				if (MenuItem("Show the operand in memory")) {
					showLogical(code.address);
				}
			}
			if (MenuItem("Show in memory")) {
				showLogical(addr);
			}
			EndPopup();
		}
		PopID();

		if (breakpoint >= 0) {
			if (d->breakpoints[breakpoint].enabled) {
				list->AddCircleFilled(ImVec2(p.x + w, p.y + h / 2), h * .3f, IM_COL32(230, 70, 60, 255), 16);
			}
			else {
				list->AddCircle(ImVec2(p.x + w, p.y + h / 2), h * .27f, IM_COL32(230, 70, 60, 255), 16);
			}
		}
		if (isPc) {
			list->AddTriangleFilled(ImVec2(p.x + w * 2.1f, p.y + h * .2f), ImVec2(p.x + w * 3.2f, p.y + h * .5f),
				ImVec2(p.x + w * 2.1f, p.y + h * .8f), IM_COL32(255, 215, 70, 255));
		}

		snprintf(text, sizeof(text), "%04X", addr);
		list->AddText(ImVec2(p.x + w * 4, p.y), GetColorU32(colour::dim), text);
		if (physicalColumn) {
			snprintf(text, sizeof(text), "%05X", z180_translate(&m->cpu, addr));
			list->AddText(ImVec2(p.x + xPhysical, p.y), GetColorU32(colour::dim), text);
		}
		if (bytesColumn) {
			int length = 0;

			for (unsigned i = 0; i < code.length; ++i) {
				length += snprintf(text + length, sizeof(text) - (size_t)length, "%02X ", code.bytes[i]);
			}
			list->AddText(ImVec2(p.x + xBytes, p.y), GetColorU32(colour::dim), text);
		}
		list->AddText(ImVec2(p.x + xText, p.y),
			GetColorU32((code.flow == disasm_invalid) ? colour::changed : GetStyleColorVec4(ImGuiCol_Text)), code.text);

		text[0] = '\0';
		if (code.hasPort) {
			snprintf(text, sizeof(text), "; %s", debug_portName(m, (uint8_t)code.address));
		}
		else if (code.hasAddress) {
			char name[80];

			debug_format(d, code.address, name, sizeof(name));
			if (name[0] != '\0') {
				snprintf(text, sizeof(text), "; %s", name);
			}
		}
		list->AddText(ImVec2(p.x + xComment, p.y), GetColorU32(colour::accent), text);

		bottom = addr;
		at += code.length;
	}
	showCursor = false;
	EndChild();
}

/* ---------- Registers ---------- */

void Panels::registers()
{
	static const struct {
		const char *name;
		uint8_t mask;
	} flags[] = { { "S", Z180_SF }, { "Z", Z180_ZF }, { "H", Z180_HF }, { "P/V", Z180_PF }, { "N", Z180_NF },
		{ "C", Z180_CF } };
	struct z180 *cpu = &m->cpu;
	const struct z180 *old = &s.before;
	const char *disk = (m->type == machine_zak180) ? "FDC" : "CF";
	unsigned mode = cpu->im;

	auto pair = [&](const char *name, uint8_t *set, const uint8_t *oldSet, unsigned high, unsigned low) {
		TableNextColumn();
		value(name, (uint32_t)(set[high] << 8 | set[low]), (uint32_t)(oldSet[high] << 8 | oldSet[low]), 4, 5,
			[=](uint32_t v) {
				set[high] = (uint8_t)(v >> 8);
				set[low] = (uint8_t)v;
			});
	};
	auto word = [&](const char *name, uint16_t *reg, uint16_t oldValue) {
		TableNextColumn();
		value(name, *reg, oldValue, 4, 5, [=](uint32_t v) { *reg = (uint16_t)v; });
	};

	if (BeginTable("registers", 3)) {
		pair("AF", cpu->r, old->r, z180_A, z180_F);
		pair("AF'", cpu->alt, old->alt, z180_A, z180_F);
		TableNextColumn();
		value("PC", cpu->pc, old->pc, 4, 5, [this](uint32_t v) {
			m->cpu.pc = (uint16_t)v;
			m->cpu.halted = false;
			m->cpu.sleeping = false;
			goTo((uint16_t)v);
		});
		pair("BC", cpu->r, old->r, z180_B, z180_C);
		pair("BC'", cpu->alt, old->alt, z180_B, z180_C);
		word("SP", &cpu->sp, old->sp);
		pair("DE", cpu->r, old->r, z180_D, z180_E);
		pair("DE'", cpu->alt, old->alt, z180_D, z180_E);
		word("IX", &cpu->ix, old->ix);
		pair("HL", cpu->r, old->r, z180_H, z180_L);
		pair("HL'", cpu->alt, old->alt, z180_H, z180_L);
		word("IY", &cpu->iy, old->iy);
		TableNextColumn();
		value("I", cpu->i, old->i, 2, 5, [cpu](uint32_t v) { cpu->i = (uint8_t)v; });
		TableNextColumn();
		value("R", cpu->refresh, old->refresh, 2, 5, [cpu](uint32_t v) { cpu->refresh = (uint8_t)v; });
		TableNextColumn();
		value("IM", mode, old->im, 1, 5, [cpu](uint32_t v) {
			if (v <= 2) {
				cpu->im = (uint8_t)v;
			}
		});
		EndTable();
	}

	Spacing();
	TextColored(colour::dim, "Flags");
	for (const auto &flag : flags) {
		bool on = cpu->r[z180_F] & flag.mask;

		SameLine(0, CalcTextSize("0").x * 1.5f);
		TextColored(on ? colour::good : GetStyleColorVec4(ImGuiCol_TextDisabled), "%s", flag.name);
		if (IsItemClicked() && s.paused) {
			cpu->r[z180_F] ^= flag.mask;
		}
	}
	TextColored(colour::dim, "IFF1 %d   IFF2 %d   %s", cpu->ief1, cpu->ief2,
		cpu->sleeping ? "SLP" : cpu->halted ? "HALT" : "");
	Separator();

	TextColored(colour::dim, "Interrupt lines");
	auto line = [&](const char *name, bool active, unsigned enable, const char *source) {
		bool enabled = cpu->itc & (1u << enable);

		TextColored(active ? colour::symbol : GetStyleColorVec4(ImGuiCol_Text), "%s %s", name,
			!active ? "off" : enabled ? "pending" : "active");
		SameLine();
		TextColored(colour::dim, "(%s%s)", source, enabled ? "" : ", disabled");
	};
	line("INT0", cpu->int0, 0, "PIO");
	line("INT1", cpu->int1, 1, disk);
	line("INT2", cpu->int2, 2, "VBLANK");
	Separator();
	TextColored(colour::dim, "DMA0 %s     DMA1 %s", (cpu->dstat & 0x40) ? "on" : "idle",
		(cpu->dstat & 0x80) ? "on" : "idle");
	TextColored(colour::dim, "Raster line %u%s", m->vga.line, (m->vga.line >= VGA_HEIGHT) ? ", VBLANK" : "");
}

/* ---------- MMU ---------- */

void Panels::mmu()
{
	const struct z180 *cpu = &m->cpu;
	const float w = CalcTextSize("0").x;
	unsigned bank = (cpu->cbar & 0xfu) << 12, common = (cpu->cbar >> 4) << 12;
	const unsigned from[3] = { 0, bank, common }, to[3] = { bank, common, 0x10000 };
	uint32_t addr;

	auto reg = [&](const char *name, unsigned number, uint8_t v, uint8_t old) {
		value(name, v, old, 2, (float)strlen(name) + 1,
			[this, number](uint32_t x) { z180_writeRegister(&m->cpu, number, (uint8_t)x); });
	};
	reg("CBAR", z180_CBAR, cpu->cbar, s.before.cbar);
	SameLine(0, w * 3);
	reg("BBR", z180_BBR, cpu->bbr, s.before.bbr);
	SameLine(0, w * 3);
	reg("CBR", z180_CBR, cpu->cbr, s.before.cbr);
	Spacing();

	if (BeginTable("areas", 3, ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingFixedFit)) {
		TableSetupColumn("Area");
		TableSetupColumn("Logical");
		TableSetupColumn("Physical");
		TableHeadersRow();
		for (unsigned i = 0; i < 3; ++i) {
			TableNextRow();
			TableNextColumn();
			TextUnformatted(areaNames[i]);
			TableNextColumn();
			if (from[i] >= to[i]) {
				TextColored(colour::dim, "-");
				TableNextColumn();
				TextColored(colour::dim, "-");
				continue;
			}
			Text("%04X-%04X", from[i], to[i] - 1);
			TableNextColumn();
			Text("%05X-%05X", z180_translate(cpu, (uint16_t)from[i]), z180_translate(cpu, (uint16_t)(to[i] - 1)));
		}
		EndTable();
	}
	Spacing();
	TextColored(colour::dim, m->romOn ? "ROM enabled (00000-03FFF)" : "ROM disabled (00000-03FFF is RAM)");
	Separator();

	TextColored(colour::dim, "Translate");
	SetNextItemWidth(w * 14);
	InputText("##translate", translateText, sizeof(translateText));
	SameLine();
	if (!debug_parseAddress(d, translateText, &addr)) {
		TextColored(colour::changed, "?");
	}
	else if (addr > 0xffff) {
		TextColored(colour::changed, "logical addresses end at FFFF");
	}
	else {
		uint32_t translated = z180_translate(cpu, (uint16_t)addr);

		Text("%04X = %05X  %s", addr, translated, debug_area(m, translated));
		if (IsItemClicked()) {
			showPhysical(translated);
		}
	}
}

/* ---------- Stack ---------- */

void Panels::stack()
{
	const float w = CalcTextSize("0").x;
	struct debug_caller callers[128];
	unsigned count = debug_callers(d, callers, 128);
	ImGuiListClipper clipper;

	clipper.Begin((0x10000 - m->cpu.sp) / 2, GetTextLineHeightWithSpacing());
	while (clipper.Step()) {
		for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
			uint16_t addr = (uint16_t)(m->cpu.sp + 2 * i);
			uint16_t data = (uint16_t)(debug_peek(d, addr) | debug_peek(d, (uint16_t)(addr + 1)) << 8);
			bool changed = s.changed(z180_translate(&m->cpu, addr)) ||
				s.changed(z180_translate(&m->cpu, (uint16_t)(addr + 1)));

			TextColored(colour::dim, "%04X", addr);
			if (IsItemClicked()) {
				showLogical(addr);
			}
			SameLine(0, w);
			TextColored(changed ? colour::changed : GetStyleColorVec4(ImGuiCol_Text), "%04X", data);
			if (IsItemClicked()) {
				showLogical(data);
			}
			for (unsigned j = 0; j < count; ++j) {
				if (callers[j].sp == addr) {
					char name[80];

					debug_format(d, data, name, sizeof(name));
					SameLine(0, w);
					TextColored(colour::symbol, "%s", (name[0] != '\0') ? name : "return address");
					if (IsItemClicked()) {
						goTo(data);
					}
				}
			}
		}
	}
}

void Panels::callStack()
{
	struct debug_caller callers[64];
	unsigned count = debug_callers(d, callers, 64);
	uint16_t addr = m->cpu.pc;

	if (!BeginTable("calls", 3, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY)) {
		return;
	}
	TableSetupColumn("Address");
	TableSetupColumn("Function");
	TableSetupColumn("Stack");
	TableSetupScrollFreeze(0, 1);
	TableHeadersRow();
	for (unsigned i = 0; i <= count; ++i) {
		char name[80], label[16];

		TableNextRow();
		TableNextColumn();
		snprintf(label, sizeof(label), "%04X##%u", addr, i);
		if (Selectable(label, false, ImGuiSelectableFlags_SpanAllColumns)) {
			goTo(addr);
		}
		debug_format(d, addr, name, sizeof(name));
		TableNextColumn();
		TextColored(colour::symbol, "%s", name);
		TableNextColumn();
		if (i > 0) {
			TextColored(colour::dim, "%04X", callers[i - 1].sp);
		}
		if (i < count) {
			addr = callers[i].ret;
		}
	}
	EndTable();
	SetItemTooltip("Found by looking for return addresses on the stack, so it may be inexact");
}

/* ---------- Breakpoints ---------- */

static const char *const eventNames[] = {
	"Execute", "Memory read", "Memory write", "Memory access", "I/O read", "I/O write", "I/O access", "Interrupt",
	"Undefined opcode", "HALT with interrupts off"
};

static const char *const irqNames[] = {
	"any", "NMI", "INT0", "INT1", "INT2", "PRT0", "PRT1", "DMA0", "DMA1", "CSI/O", "ASCI0", "ASCI1"
};

static bool isMemory(enum debug_event event)
{
	return event == debug_memoryRead || event == debug_memoryWrite || event == debug_memoryAccess;
}

static bool isIo(enum debug_event event)
{
	return event == debug_ioRead || event == debug_ioWrite || event == debug_ioAccess;
}

void Panels::breakpoints()
{
	bool selected;

	if (Button("Add...")) {
		newBreakpoint(debug_execute, false, cursor, cursor);
	}
	SameLine();
	selected = selectedBreakpoint >= 0 && selectedBreakpoint < (int)d->count;
	BeginDisabled(!selected);
	if (Button("Edit...")) {
		editBreakpoint(selectedBreakpoint);
	}
	SameLine();
	if (Button("Remove") || (selected && IsWindowFocused() && !IsAnyItemActive() &&
			IsKeyPressed(ImGuiKey_Delete, false))) {
		debug_remove(d, (unsigned)selectedBreakpoint);
	}
	EndDisabled();
	Spacing();

	if (!BeginTable("breakpoints", 5,
			ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY)) {
		return;
	}
	TableSetupColumn("");
	TableSetupColumn("Type");
	TableSetupColumn("Address");
	TableSetupColumn("Condition");
	TableSetupColumn("Hits");
	TableSetupScrollFreeze(0, 1);
	TableHeadersRow();
	for (unsigned i = 0; i < d->count; ++i) {
		struct debug_breakpoint *b = &d->breakpoints[i];
		char text[64];

		PushID((int)i);
		TableNextRow();
		TableNextColumn();
		PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0, 0));
		if (Checkbox("##enabled", &b->enabled)) {
			debug_update(d);
		}
		PopStyleVar();

		TableNextColumn();
		snprintf(text, sizeof(text), "%s%s", eventNames[b->event],
			isMemory(b->event) || b->event == debug_execute ? (b->physical ? ", physical" : ", logical") : "");
		if (Selectable(text, selectedBreakpoint == (int)i,
				ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick | ImGuiSelectableFlags_AllowOverlap)) {
			selectedBreakpoint = (int)i;
			if (IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
				if (b->event == debug_execute && !b->physical) {
					goTo((uint16_t)b->from);
				}
				else {
					editBreakpoint((int)i);
				}
			}
		}

		TableNextColumn();
		if (b->event == debug_interrupt) {
			TextUnformatted((b->from < IM_ARRAYSIZE(irqNames)) ? irqNames[b->from] : "?");
		}
		else if (b->event != debug_trap && b->event != debug_halt) {
			int digits = isIo(b->event) ? 2 : b->physical ? 5 : 4;

			if (b->from == b->to) {
				Text("%0*X", digits, b->from);
			}
			else {
				Text("%0*X-%0*X", digits, b->from, digits, b->to);
			}
			if (b->event == debug_execute && !b->physical) {
				debug_format(d, (uint16_t)b->from, text, sizeof(text));
				if (text[0] != '\0') {
					SameLine();
					TextColored(colour::symbol, "%s", text);
				}
			}
		}
		TableNextColumn();
		TextColored(colour::dim, "%s", b->condition);
		TableNextColumn();
		Text("%u", b->hits);
		PopID();
	}
	EndTable();
}

void Panels::newBreakpoint(enum debug_event event, bool isPhysical, uint32_t from, uint32_t to)
{
	draft = {};
	draft.enabled = true;
	draft.event = event;
	draft.physical = isPhysical;
	draft.from = from;
	draft.to = to;
	snprintf(draftFrom, sizeof(draftFrom), "%0*X", isPhysical ? 5 : 4, from);
	snprintf(draftTo, sizeof(draftTo), "%0*X", isPhysical ? 5 : 4, to);
	if (from == to) {
		draftTo[0] = '\0';
	}
	draftIndex = -1;
	draftOpen = true;
	draftError.clear();
}

void Panels::editBreakpoint(int index)
{
	struct debug_breakpoint b = d->breakpoints[index];

	newBreakpoint(b.event, b.physical, b.from, b.to);
	draft = b;
	draftIndex = index;
}

void Panels::breakpointDialog()
{
	const float w = CalcTextSize("0").x;
	int event = draft.event;
	bool range, ok = false;

	if (draftOpen) {
		OpenPopup("Breakpoint");
		draftOpen = false;
	}
	SetNextWindowPos(GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(.5f, .5f));
	if (!BeginPopupModal("Breakpoint", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
		return;
	}

	SetNextItemWidth(w * 28);
	if (Combo("Stop on", &event, eventNames, IM_ARRAYSIZE(eventNames))) {
		if (event == debug_interrupt) {
			draft.from = 0;
		}
		draft.event = (enum debug_event)event;
	}
	range = isMemory(draft.event) || isIo(draft.event) || draft.event == debug_execute;
	if (range) {
		if (!isIo(draft.event)) {
			if (RadioButton("Logical", !draft.physical)) {
				draft.physical = false;
			}
			SameLine();
			if (RadioButton("Physical", draft.physical)) {
				draft.physical = true;
			}
		}
		if (IsWindowAppearing()) {
			SetKeyboardFocusHere();
		}
		SetNextItemWidth(w * 28);
		InputText(isIo(draft.event) ? "Port" : "Address", draftFrom, sizeof(draftFrom), ImGuiInputTextFlags_AutoSelectAll);
		SetNextItemWidth(w * 28);
		InputTextWithHint("Last address", "for a range", draftTo, sizeof(draftTo));
	}
	else if (draft.event == debug_interrupt) {
		int source = (int)draft.from;

		SetNextItemWidth(w * 28);
		Combo("Source", &source, irqNames, IM_ARRAYSIZE(irqNames));
		draft.from = draft.to = (uint32_t)source;
	}
	SetNextItemWidth(w * 28);
	InputTextWithHint("Condition", "c == 37 && [hl] != 0", draft.condition, sizeof(draft.condition));
	TextColored(colour::dim, "Hexadecimal numbers, registers, [address],\ndata and addr of the access, operators of C");
	if (!draftError.empty()) {
		TextColored(colour::changed, "%s", draftError.c_str());
	}
	Separator();

	if (Button("OK", ImVec2(w * 12, 0)) || IsKeyPressed(ImGuiKey_Enter, false) ||
			IsKeyPressed(ImGuiKey_KeypadEnter, false)) {
		uint32_t max = isIo(draft.event) ? 0xff : draft.physical ? 0xfffff : 0xffff;
		int32_t result;

		ok = true;
		if (range) {
			ok = debug_parseAddress(d, draftFrom, &draft.from);
			if (ok && draftTo[0] != '\0') {
				ok = debug_parseAddress(d, draftTo, &draft.to);
			}
			else {
				draft.to = draft.from;
			}
			ok = ok && draft.from <= draft.to && draft.to <= max;
			draftError = ok ? "" : "Wrong address";
		}
		if (ok && draft.condition[0] != '\0' && !debug_evaluate(d, draft.condition, &result)) {
			draftError = "Wrong condition";
			ok = false;
		}
		if (ok && draftIndex < 0 && debug_add(d, draft.event, draft.physical, draft.from, draft.to) == nullptr) {
			draftError = "Too many breakpoints";
			ok = false;
		}
	}
	if (ok) {
		struct debug_breakpoint *b = &d->breakpoints[(draftIndex < 0) ? (int)d->count - 1 : draftIndex];

		*b = draft;
		debug_update(d);
		CloseCurrentPopup();
	}
	SameLine();
	if (Button("Cancel", ImVec2(w * 12, 0)) || IsKeyPressed(ImGuiKey_Escape, false)) {
		CloseCurrentPopup();
	}
	EndPopup();
}
