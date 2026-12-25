/* ZAKSIM - debugger: views of memory, disk images and I/O space */

#include "panels.h"

#include <algorithm>
#include <cstdio>

using namespace ImGui;

uint8_t Panels::peek(const HexView &v, uint32_t addr)
{
	switch (v.space) {
		case Space::logical:
			return debug_peek(d, (uint16_t)addr);
		case Space::physical:
			return machine_peek(m, addr);
		case Space::vram:
			return m->vga.mem[addr];
		case Space::ports:
			return machine_peekPort(m, (uint16_t)addr);
		default:
			return 0;
	}
}

void Panels::poke(const HexView &v, uint32_t addr, uint8_t data)
{
	switch (v.space) {
		case Space::logical:
			debug_poke(d, (uint16_t)addr, data);
			break;
		case Space::physical:
			machine_poke(m, addr, data);
			break;
		case Space::vram:
			m->vga.mem[addr] = data;
			break;
		case Space::ports:
			machine_writePort(m, (uint16_t)addr, data);
			break;
		default:
			break;
	}
}

bool Panels::changed(const HexView &v, uint32_t addr) const
{
	switch (v.space) {
		case Space::logical:
			return s.changed(z180_translate(&m->cpu, (uint16_t)addr));
		case Space::physical:
			return s.changed(addr);
		case Space::vram:
			return s.changed(m->vramBase + addr);
		default:
			return false;
	}
}

/* Rows of 16 bytes. Digits typed when the view has the focus change the byte at the cursor. */
void Panels::hex(HexView &v, uint32_t size, uint32_t base)
{
	const float w = CalcTextSize("0").x, h = GetTextLineHeight() + 1;
	const ImU32 normal = GetColorU32(ImGuiCol_Text), dim = GetColorU32(colour::dim);
	const bool image = v.space == Space::floppy0 || v.space == Space::floppy1 || v.space == Space::cf;
	const float xBytes = w * 7, xText = xBytes + w * 50;
	static uint8_t sector[IMAGE_SECTOR];
	ImGuiListClipper clipper;
	ImDrawList *list;
	ImVec2 origin;
	bool focused, moved = false;

	auto column = [&](unsigned i) { return xBytes + w * 3 * (float)i + ((i >= 8) ? w : 0); };

	if (image) {
		const struct image *img = (v.space == Space::cf) ? &m->cf.image : &m->fdc.drive[v.space == Space::floppy1].image;

		if (!image_read(img, (uint32_t)v.sector, sector)) {
			TextColored(colour::changed, "Can't read the sector");
			return;
		}
	}
	if (v.cursor >= size) {
		v.cursor = size - 1;
	}

	if (!BeginChild("bytes")) {
		EndChild();
		return;
	}
	list = GetWindowDrawList();
	origin = GetCursorScreenPos();
	focused = IsWindowFocused() && !IsAnyItemActive() && !GetIO().KeyCtrl && !GetIO().KeyAlt;

	if (IsWindowHovered() && (IsMouseClicked(ImGuiMouseButton_Left) || IsMouseClicked(ImGuiMouseButton_Right))) {
		ImVec2 mouse = GetMousePos();
		uint32_t row = (uint32_t)((mouse.y - origin.y) / h);

		for (unsigned i = 0; i < 16; ++i) {
			float x = origin.x + column(i), character = origin.x + xText + w * (float)i;

			if (((mouse.x >= x - w / 2 && mouse.x < x + w * 2.5f) || (mouse.x >= character && mouse.x < character + w)) &&
					row * 16 + i < size) {
				v.cursor = row * 16 + i;
				v.nibble = 0;
			}
		}
	}
	if (focused) {
		int step = 0;

		step += IsKeyPressed(ImGuiKey_RightArrow) - IsKeyPressed(ImGuiKey_LeftArrow);
		step += 16 * (IsKeyPressed(ImGuiKey_DownArrow) - IsKeyPressed(ImGuiKey_UpArrow));
		if (step != 0 && (int64_t)v.cursor + step >= 0 && (int64_t)v.cursor + step < size) {
			v.cursor += (uint32_t)step;
			v.nibble = 0;
			moved = true;
		}
		for (int digit = 0; digit < 16 && !image; ++digit) {
			ImGuiKey key = (ImGuiKey)((digit < 10) ? ImGuiKey_0 + digit : ImGuiKey_A + digit - 10);

			if (IsKeyPressed(key, false) || (digit < 10 && IsKeyPressed((ImGuiKey)(ImGuiKey_Keypad0 + digit), false))) {
				uint8_t data = peek(v, v.cursor);

				/* Only whole bytes go to devices */
				if (v.nibble == 0) {
					v.pending = (uint8_t)(digit << 4);
					if (v.space != Space::ports) {
						poke(v, v.cursor, (uint8_t)((data & 0xf) | digit << 4));
					}
					v.nibble = 1;
				}
				else {
					poke(v, v.cursor, (uint8_t)(v.pending | digit));
					v.nibble = 0;
					if (v.cursor + 1 < size && v.space != Space::ports) {
						++v.cursor;
						moved = true;
					}
				}
			}
		}
	}

	if (v.scroll || moved) {
		float y = (float)(v.cursor / 16) * h, height = GetWindowHeight();

		if (y < GetScrollY() || y + h > GetScrollY() + height) {
			SetScrollY(v.scroll ? std::max(0.f, y - height / 4) : (y < GetScrollY()) ? y : y + h - height);
		}
		v.scroll = false;
	}

	PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
	clipper.Begin((int)((size + 15) / 16), h);
	while (clipper.Step()) {
		for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
			uint32_t addr = (uint32_t)row * 16;
			float y = origin.y + (float)row * h;
			char text[24], characters[17];

			snprintf(text, sizeof(text), (v.space == Space::ports) ? "%02X" : (v.space == Space::logical || image) ?
				"%04X" : "%05X", base + addr);
			list->AddText(ImVec2(origin.x, y), dim, text);

			for (unsigned i = 0; i < 16 && addr + i < size; ++i) {
				uint8_t data = image ? sector[addr + i] : peek(v, addr + i);
				ImVec2 p(origin.x + column(i), y);

				if (addr + i == v.cursor) {
					list->AddRectFilled(ImVec2(p.x - w * .3f, p.y), ImVec2(p.x + w * 2.3f, p.y + h),
						focused ? IM_COL32(60, 100, 170, 255) : IM_COL32(60, 80, 110, 160));
				}
				if (addr + i == v.followed) {
					list->AddRect(ImVec2(p.x - w * .3f, p.y), ImVec2(p.x + w * 2.3f, p.y + h), GetColorU32(colour::symbol));
				}
				snprintf(text, sizeof(text), "%02X", data);
				list->AddText(p, changed(v, addr + i) ? GetColorU32(colour::changed) : (data == 0) ? dim : normal, text);
				characters[i] = (data >= 0x20 && data < 0x7f) ? (char)data : '.';
				characters[i + 1] = '\0';
			}
			if (v.space != Space::ports) {
				list->AddText(ImVec2(origin.x + xText, y), dim, characters);
			}
			Dummy(ImVec2(xText + w * 17, h));
		}
	}
	PopStyleVar();

	if (!image && BeginPopupContextWindow("context")) {
		bool io = v.space == Space::ports, isPhysical = v.space != Space::logical;
		uint32_t addr = v.cursor + ((v.space == Space::vram) ? m->vramBase : 0);

		TextColored(colour::dim, "%s %X", io ? "Port" : isPhysical ? "Physical address" : "Address", addr);
		if (MenuItem("Break on write...")) {
			newBreakpoint(io ? debug_ioWrite : debug_memoryWrite, isPhysical && !io, addr, addr);
		}
		if (MenuItem("Break on read...")) {
			newBreakpoint(io ? debug_ioRead : debug_memoryRead, isPhysical && !io, addr, addr);
		}
		if (MenuItem("Break on access...")) {
			newBreakpoint(io ? debug_ioAccess : debug_memoryAccess, isPhysical && !io, addr, addr);
		}
		if (v.space == Space::logical) {
			Separator();
			if (MenuItem("Go to the code here")) {
				goTo((uint16_t)addr);
			}
			if (MenuItem("Show in physical memory")) {
				showPhysical(z180_translate(&m->cpu, (uint16_t)addr));
			}
		}
		EndPopup();
	}
	EndChild();
}

void Panels::memory(HexView &v)
{
	static const char *const registers[] = { "none", "HL", "DE", "BC", "SP", "IX", "IY" };
	const struct z180 *cpu = &m->cpu;
	const uint16_t values[] = { 0, z180_hl(cpu), z180_de(cpu), z180_bc(cpu), cpu->sp, cpu->ix, cpu->iy };
	const float w = CalcTextSize("0").x;
	uint32_t size = 0x10000, target;

	switch (v.space) {
		case Space::physical:
			size = MACHINE_RAM_SIZE;
			break;
		case Space::vram:
			size = MACHINE_RAM_SIZE - m->vramBase;
			break;
		case Space::ports:
			size = 0x100;
			break;
		default:
			break;
	}

	if (v.space == Space::ports) {
		const char *name = debug_portName(m, (uint8_t)v.cursor);

		AlignTextToFramePadding();
		TextColored(colour::dim, "%02X", v.cursor);
		SameLine();
		TextUnformatted((name[0] != '\0') ? name : "nothing here, the bus floats");
		SameLine(0, w * 2);
		TextColored(colour::dim, "reading has no side effects, writing has");
	}
	else {
		AlignTextToFramePadding();
		TextColored(colour::dim, "Go to:");
		SameLine();
		SetNextItemWidth(w * 14);
		if (InputTextWithHint("##go", "address", v.go, sizeof(v.go),
				ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll) &&
				debug_parseAddress(d, v.go, &target)) {
			if (v.space == Space::vram && target >= m->vramBase) {
				target -= m->vramBase;
			}
			if (target < size) {
				v.cursor = target;
				v.nibble = 0;
				v.follow = 0;
				v.scroll = true;
			}
		}
		SameLine(0, w * 2);
	}

	v.followed = 0xffffffff;
	if (v.space == Space::logical || v.space == Space::physical) {
		TextColored(colour::dim, "Follow");
		SameLine();
		SetNextItemWidth(w * 9);
		Combo("##follow", &v.follow, registers, IM_ARRAYSIZE(registers));
		SameLine(0, w * 2);
		if (v.follow != 0) {
			uint32_t now = values[v.follow];

			if (v.space == Space::physical) {
				now = z180_translate(cpu, (uint16_t)now);
			}
			v.followed = now;
			if (now != v.lastFollowed) {
				v.lastFollowed = now;
				v.cursor = now;
				v.nibble = 0;
				v.scroll = true;
			}
		}
		else {
			v.lastFollowed = 0xffffffff;
		}
	}

	if (v.space == Space::logical) {
		uint32_t translated = z180_translate(cpu, (uint16_t)v.cursor);

		TextColored(colour::dim, "%04X = physical %05X  (%s)", v.cursor, translated, debug_area(m, translated));
	}
	else if (v.space == Space::physical) {
		TextColored(colour::dim, "%05X  %s", v.cursor, debug_area(m, v.cursor));
	}
	else if (v.space == Space::vram) {
		uint32_t offset = v.cursor % VGA_PLANE;
		unsigned row = (offset / VGA_STRIDE + 64 - (m->vga.port & 0x3f)) % 64, col = offset % VGA_STRIDE;

		if (row < VGA_ROWS && col < VGA_COLS) {
			TextColored(colour::dim, "%s, column %u, line %u of the screen", (v.cursor < VGA_PLANE) ? "Character" :
				"Colours", col, row);
		}
		else {
			TextColored(colour::dim, "Not visible");
		}
	}

	hex(v, size, (v.space == Space::vram) ? m->vramBase : 0);
}

void Panels::diskImage()
{
	const float w = CalcTextSize("0").x;
	const struct image *img = &m->cf.image;
	int last;

	if (m->type == machine_zak180) {
		int drive = (disk.space == Space::floppy1) ? 1 : 0;

		RadioButton("Drive 0", &drive, 0);
		SameLine();
		RadioButton("Drive 1", &drive, 1);
		SameLine(0, w * 2);
		disk.space = (drive == 1) ? Space::floppy1 : Space::floppy0;
		img = &m->fdc.drive[drive].image;
	}
	if (!image_isOpen(img)) {
		AlignTextToFramePadding();
		TextColored(colour::dim, "No image");
		return;
	}

	last = (int)img->sectors - 1;
	AlignTextToFramePadding();
	TextColored(colour::dim, "Sector");
	SameLine();
	SetNextItemWidth(w * 20);
	InputInt("##sector", &disk.sector, 1, 16);
	disk.sector = std::clamp(disk.sector, 0, last);
	SameLine();
	if (m->type == machine_zak180) {
		int spt = (int)m->fdc.drive[disk.space == Space::floppy1].spt;

		TextColored(colour::dim, "of %d   cylinder %d, head %d, sector %d", last + 1, disk.sector / (2 * spt),
			disk.sector / spt % 2, disk.sector % spt + 1);
	}
	else {
		TextColored(colour::dim, "of %d   LBA %Xh", last + 1, disk.sector);
	}
	hex(disk, IMAGE_SECTOR, 0);
}
