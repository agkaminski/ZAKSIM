/* ZAKSIM - debugger: panels of devices */

#include "panels.h"

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>

using namespace ImGui;

static std::string format(const char *text, ...) IM_FMTARGS(1);

static std::string format(const char *text, ...)
{
	char out[256];
	va_list args;

	va_start(args, text);
	vsnprintf(out, sizeof(out), text, args);
	va_end(args);

	return out;
}

/* Names of bits that are set, from the highest one. Unnamed bits are skipped. */
static std::string bits(uint8_t v, const char *const names[8])
{
	std::string out;

	for (unsigned i = 0; i < 8; ++i) {
		if ((v & (0x80u >> i)) && names[i] != nullptr) {
			out += (out.empty() ? "" : ", ") + std::string(names[i]);
		}
	}

	return out.empty() ? "-" : out;
}

bool Panels::deviceTable(const char *id)
{
	if (!BeginTable(id, 4, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg)) {
		return false;
	}
	TableSetupColumn("Port");
	TableSetupColumn("Register");
	TableSetupColumn("Value");
	TableSetupColumn("Meaning");
	TableHeadersRow();

	return true;
}

/* A row of the table. A click lets write to the port. */
void Panels::port(unsigned addr, const char *name, uint8_t v, const char *text, ...)
{
	va_list args;

	TableNextRow();
	TableNextColumn();
	TextColored(colour::dim, "%02X", addr);
	TableNextColumn();
	TextUnformatted(name);
	TableNextColumn();
	PushID((int)addr);
	PushID(name);
	value("", v, v, 2, 0, [this, addr](uint32_t x) { machine_writePort(m, (uint16_t)addr, (uint8_t)x); });
	PopID();
	PopID();
	TableNextColumn();
	va_start(args, text);
	TextColoredV(colour::dim, text, args);
	va_end(args);
}

/* ---------- Z180 ---------- */

std::string Panels::meaning(unsigned reg) const
{
	static const char *const cntla[8] = { "MPE", "RE", "TE", "RTS0/CKA1D", nullptr, nullptr, nullptr, nullptr };
	static const char *const stat[8] = {
		"receiver full", "overrun", "parity error", "framing error", "RX interrupt", nullptr, "transmitter empty",
		"TX interrupt"
	};
	static const char *const tcr[8] = {
		"TIF1", "TIF0", "TIE1", "TIE0", "TOC1", "TOC0", "TDE1", "TDE0"
	};
	static const char *const dstat[8] = { "DE1", "DE0", nullptr, nullptr, "DIE1", "DIE0", nullptr, "DME" };
	static const char *const itc[8] = { "TRAP", "UFO", nullptr, nullptr, nullptr, "INT2", "INT1", "INT0" };
	static const char *const cntr[8] = { "EF", "EIE", "RE", "TE", nullptr, nullptr, nullptr, nullptr };
	const struct z180 *cpu = &m->cpu;
	uint8_t v = z180_peekRegister(cpu, reg);

	switch (reg) {
		case z180_CNTLA0: case z180_CNTLA1:
			return bits(v, cntla) + format(", %u data bits, %s, %u stop", (v & 4) ? 8 : 7,
				!(v & 2) ? "no parity" : (z180_peekRegister(cpu, reg + 2) & 0x10) ? "odd parity" : "even parity",
				(v & 1) ? 2 : 1);
		case z180_CNTLB0: case z180_CNTLB1: {
			unsigned baud = z180_baud(cpu, reg - z180_CNTLB0, MACHINE_HZ);

			return (baud != 0) ? format("%u baud", baud) : "external clock";
		}
		case z180_STAT0: case z180_STAT1:
			return bits(v, stat);
		case z180_TDR0: case z180_TDR1: case z180_RDR0: case z180_RDR1:
			return (v >= 0x20 && v < 0x7f) ? format("'%c'", v) : "";
		case z180_CNTR:
			return bits(v, cntr);
		case z180_TMDR0L: case z180_TMDR1L:
			return format("counter = %04X", cpu->prt[reg == z180_TMDR1L].tmdr);
		case z180_RLDR0L: case z180_RLDR1L: {
			unsigned reload = cpu->prt[reg == z180_RLDR1L].rldr;

			return format("reload = %04X, %.2f Hz", reload, MACHINE_HZ / 20.0 / ((reload != 0) ? reload : 0x10000));
		}
		case z180_TCR:
			return bits(v, tcr);
		case z180_SAR0L:
			return format("DMA0 source %05X", cpu->sar0 & 0xfffff);
		case z180_DAR0L:
			return format("DMA0 destination %05X", cpu->dar0 & 0xfffff);
		case z180_BCR0L:
			return format("DMA0 count %04X", cpu->bcr[0]);
		case z180_MAR1L:
			return format("DMA1 memory %05X", cpu->mar1 & 0xfffff);
		case z180_IAR1L:
			return format("DMA1 port %04X", cpu->iar1);
		case z180_BCR1L:
			return format("DMA1 count %04X", cpu->bcr[1]);
		case z180_DSTAT:
			return bits(v, dstat);
		case z180_DCNTL:
			return format("memory waits %u, I/O waits %u, DMA1 %s", v >> 6, ((v >> 4) & 3) + 1,
				(v & 2) ? "I/O to memory" : "memory to I/O");
		case z180_IL:
			return format("vectors at %04X", cpu->i << 8 | (v & 0xe0));
		case z180_ITC:
			return bits(v, itc);
		case z180_RCR:
			return !(v & 0x80) ? "refresh disabled" : format("refresh every %u cycles, %u cycles long", 10u << (v & 3),
				(v & 0x40) ? 3 : 2);
		case z180_CBR:
			return format("common 1 begins at %05X", z180_translate(cpu, (uint16_t)((cpu->cbar >> 4) << 12)));
		case z180_BBR:
			return format("bank begins at %05X", z180_translate(cpu, (uint16_t)((cpu->cbar & 0xf) << 12)));
		case z180_CBAR:
			return format("bank from %X000, common 1 from %X000", v & 0xf, v >> 4);
		case z180_OMCR:
			return format("M1E %u, IOC %u", v >> 7, (v >> 5) & 1);
		case z180_ICR:
			return format("registers at %02X%s", v & 0xc0, (v & 0x20) ? ", IOSTOP" : "");
		default:
			return "";
	}
}

void Panels::cpuIo()
{
	if (!BeginTable("registers", 4,
			ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY)) {
		return;
	}
	TableSetupColumn("Port");
	TableSetupColumn("Register");
	TableSetupColumn("Value");
	TableSetupColumn("Meaning");
	TableSetupScrollFreeze(0, 1);
	TableHeadersRow();
	for (unsigned reg = 0; reg < 0x40; ++reg) {
		const char *name = z180_registerName(reg);

		if (name == nullptr) {
			continue;
		}
		PushID((int)reg);
		TableNextRow();
		TableNextColumn();
		TextColored(colour::dim, "%02X", (m->cpu.icr & 0xc0u) | reg);
		TableNextColumn();
		TextUnformatted(name);
		TableNextColumn();
		value("", z180_peekRegister(&m->cpu, reg), z180_peekRegister(&s.before, reg), 2, 0,
			[this, reg](uint32_t v) { z180_writeRegister(&m->cpu, reg, (uint8_t)v); });
		TableNextColumn();
		TextColored(colour::dim, "%s", meaning(reg).c_str());
		PopID();
	}
	EndTable();
}

/* ---------- Disks ---------- */

static const char *sizeText(const struct image *img, char *out, size_t size)
{
	if (img->sectors >= 2 * 1024 * 10) {
		snprintf(out, size, "%u MB", img->sectors / 2048);
	}
	else {
		snprintf(out, size, "%u KB", img->sectors / 2);
	}

	return out;
}

void Panels::fdc()
{
	static const char *const rates[] = { "500", "300", "250", "1000" };
	static const char *const states[] = {
		"idle", "receives a command", "moves heads", "looks for a sector", "transfers data", "waits for the CPU", "result"
	};
	static const char *const msr[8] = {
		"RQM", "FDC to CPU", "non-DMA", "busy", "drive 3 seeks", "drive 2 seeks", "drive 1 seeks", "drive 0 seeks"
	};
	static const struct {
		uint8_t code;
		const char *name;
	} commands[] = {
		{ 0x02, "READ TRACK" }, { 0x03, "SPECIFY" }, { 0x04, "SENSE DRIVE" }, { 0x05, "WRITE DATA" },
		{ 0x06, "READ DATA" }, { 0x07, "RECALIBRATE" }, { 0x08, "SENSE INTERRUPT" }, { 0x09, "WRITE DELETED DATA" },
		{ 0x0a, "READ ID" }, { 0x0c, "READ DELETED DATA" }, { 0x0d, "FORMAT TRACK" }, { 0x0e, "DUMPREG" },
		{ 0x0f, "SEEK" }, { 0x10, "VERSION" }, { 0x11, "SCAN EQUAL" }, { 0x12, "PERPENDICULAR" },
		{ 0x13, "CONFIGURE" }, { 0x14, "LOCK" }, { 0x16, "VERIFY" },
		{ 0x01, "MODE" }, { 0x18, "NSC" }, { 0x19, "SCAN LOW" }, { 0x1d, "SCAN HIGH" }
	};
	const struct fdc *f = &m->fdc;
	unsigned drive = f->dor & 3;
	std::string text;
	const char *name = "-";

	if (deviceTable("fdc")) {
		port(0xe2, "DOR", fdc_peek(f, 2), "drive %u selected, motors %s%s%s, DMA gate %s%s", drive,
			(f->dor & 0x10) ? "0 " : "", (f->dor & 0x20) ? "1 " : "", (f->dor & 0x30) ? "on" : "off",
			(f->dor & 8) ? "on" : "off", (f->dor & 4) ? "" : ", reset");
		port(0xe4, "MSR", fdc_peek(f, 4), "%s", bits(fdc_peek(f, 4), msr).c_str());
		port(0xe5, "FIFO", fdc_peek(f, 5), "next byte (peek has no side effects)");
		port(0xe7, "DIR", fdc_peek(f, 7), "%s", (fdc_peek(f, 7) & 0x80) ? "disk changed" : "disk not changed");
		port(0xe7, "CCR", f->rate, "%s kbit/s", rates[f->rate & 3]);
		EndTable();
	}
	Separator();

	if (f->commandPos != 0 || f->state != fdc_idle) {
		for (const auto &c : commands) {
			if (c.code == (f->command[0] & 0x1f)) {
				name = c.name;
			}
		}
		for (unsigned i = 0; i < std::min(f->commandPos, 9u); ++i) {
			text += format(" %02X", f->command[i]);
		}
	}
	panels_field("Chip", "%s, %s mode%s", (f->chip == fdc_pc8477b) ? "PC8477B" : "82077AA",
		f->nonDma ? "non-DMA" : "DMA", f->nonBurst ? ", non-burst" : "");
	panels_field("Outputs", "INT %u, DRQ %u", fdc_int(f, 0) ? 1 : 0, fdc_drq(f) ? 1 : 0);
	panels_field("Command", "%s %s", name, text.c_str());
	panels_field("State", "%s%s", states[f->state], f->irq ? ", interrupt" : "");
	if (f->state == fdc_data || f->state == fdc_find || f->state == fdc_drain) {
		panels_field("Position", "cylinder %u, head %u, sector %u, byte %u / 512", f->cylinder, f->head, f->sector,
			f->position);
	}
	else if (f->state == fdc_result) {
		text.clear();
		for (unsigned i = f->resultPos; i < f->resultLength; ++i) {
			text += format("%02X ", f->result[i]);
		}
		panels_field("Result", "%s", text.c_str());
	}
	for (unsigned i = 0; i < FDC_DRIVES; ++i) {
		const struct fdc_drive *dr = &f->drive[i];
		char size[32];

		if (image_isOpen(&dr->image)) {
			panels_field(i ? "Drive 1" : "Drive 0", "%s   %s   track %u   motor %s%s", panels_fileName(dr->image.path),
				sizeText(&dr->image, size, sizeof(size)), dr->track, (f->dor & (0x10u << i)) ? "on" : "off",
				dr->image.readOnly ? "   read only" : "");
		}
		else {
			panels_field(i ? "Drive 1" : "Drive 0", "empty   track %u", dr->track);
		}
	}
	TextColored(colour::dim, "FIFO");
	SameLine(CalcTextSize("0").x * 14);
	text = format("%u / %u", f->fifoCount, f->fifoOff ? 1 : FDC_FIFO);
	ProgressBar((float)f->fifoCount / (f->fifoOff ? 1 : FDC_FIFO), ImVec2(CalcTextSize("0").x * 28, GetTextLineHeight()),
		text.c_str());
	if (f->st1 & 0x10) {
		panels_field("Overrun", "the CPU was too slow");
	}
	else if (f->state == fdc_data && f->at > f->now) {
		panels_field("Overrun", "none, next byte due in %u cycles", (unsigned)((f->at - f->now) / 125));
	}
}

void Panels::cf()
{
	static const char *const status[8] = { "BSY", "RDY", "DWF", "DSC", "DRQ", "CORR", nullptr, "ERR" };
	static const char *const error[8] = { "BBK", "UNC", nullptr, "IDNF", nullptr, "ABRT", nullptr, "AMNF" };
	const struct cf *c = &m->cf;
	char size[32];

	if (deviceTable("cf")) {
		port(0xe0, "Data", cf_peek(c, 0), "next byte (peek has no side effects)");
		port(0xe1, "Error", cf_peek(c, 1), "%s", bits(cf_peek(c, 1), error).c_str());
		port(0xe1, "Feature", c->feature, "write only");
		port(0xe2, "Sector count", cf_peek(c, 2), " ");
		port(0xe3, "LBA 0-7", cf_peek(c, 3), "or sector number");
		port(0xe4, "LBA 8-15", cf_peek(c, 4), "or cylinder, low");
		port(0xe5, "LBA 16-23", cf_peek(c, 5), "or cylinder, high");
		port(0xe6, "Device", cf_peek(c, 6), "%s, %s %u", (c->device & 0x10) ? "slave" : "master",
			(c->device & 0x40) ? "LBA 24-27 =" : "CHS, head", c->device & 0xfu);
		port(0xe7, "Status", cf_peek(c, 7), "%s", bits(cf_peek(c, 7), status).c_str());
		EndTable();
	}
	Separator();
	if (!image_isOpen(&c->image)) {
		panels_field("Card", "not inserted");
		return;
	}
	panels_field("Card", "%s   %s%s", panels_fileName(c->image.path), sizeText(&c->image, size, sizeof(size)),
		c->image.readOnly ? "   read only" : "");
	panels_field("Geometry", "%u cylinders, %u heads, %u sectors", c->cylinders, c->heads, c->spt);
	panels_field("Bus", "%s bits%s", c->bits8 ? "8" : "16", c->irq ? ", interrupt" : "");
	panels_field("Command", "%02X", c->command);
	if (c->busy != 0) {
		panels_field("Busy", "for %u cycles", c->busy);
	}
	else if (c->status & 0x08) {
		panels_field("Transfer", "%s, LBA %X, byte %u / %u, %u sectors left", c->write ? "write" : "read", c->address,
			c->position, c->length, c->left);
	}
}

/* ---------- The rest ---------- */

void Panels::pio()
{
	static const char *const modes[] = { "0, output", "1, input", "2, bidirectional", "3, control" };
	const struct pio *p = &m->pio;

	if (deviceTable("pio")) {
		port(0xa0, "A data", pio_read(p, 0), " ");
		port(0xa1, "B data", pio_read(p, 1), " ");
		EndTable();
	}
	Separator();
	if (!BeginTable("ports", 3, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg)) {
		return;
	}
	TableSetupColumn("");
	TableSetupColumn("Port A");
	TableSetupColumn("Port B");
	TableHeadersRow();
	auto row = [&](const char *name, const std::function<std::string(const struct pio_port *)> &text) {
		TableNextRow();
		TableNextColumn();
		TextColored(colour::dim, "%s", name);
		for (const struct pio_port &q : p->port) {
			TableNextColumn();
			TextUnformatted(text(&q).c_str());
		}
	};
	row("Mode", [](const struct pio_port *q) { return std::string(modes[q->mode & 3]); });
	row("Pins", [p](const struct pio_port *q) {
		uint8_t pins = pio_pins(p, (unsigned)(q - p->port));
		std::string out;

		for (unsigned i = 0; i < 8; ++i) {
			out += (pins & (0x80u >> i)) ? "1" : "0";
		}

		return out;
	});
	row("Output register", [](const struct pio_port *q) { return format("%02X", q->output); });
	row("Inputs (mode 3)", [](const struct pio_port *q) { return format("%02X", q->direction); });
	row("Vector", [](const struct pio_port *q) { return format("%02X", q->vector); });
	row("Interrupt", [](const struct pio_port *q) {
		return format("%s%s%s", (q->control & 0x80) ? "enabled" : "disabled", q->pending ? ", pending" : "",
			q->inService ? ", in service" : "");
	});
	row("Condition", [](const struct pio_port *q) {
		return format("%s of %02X %s", (q->control & 0x40) ? "all" : "any", (uint8_t)~q->mask,
			(q->control & 0x20) ? "high" : "low");
	});
	EndTable();

	Spacing();
	TextColored(colour::dim, "External signals (click to change)");
	for (unsigned i = 0; i < 2; ++i) {
		TextUnformatted(i ? "B" : "A");
		for (int bit = 7; bit >= 0; --bit) {
			bool high = p->port[i].external & (1u << bit);

			SameLine();
			PushID((int)(i * 8) + bit);
			PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0, 0));
			if (Checkbox("##signal", &high)) {
				pio_setExternal(&m->pio, i, (uint8_t)(p->port[i].external ^ (1u << bit)));
			}
			PopStyleVar();
			PopID();
		}
	}
}

void Panels::sound()
{
	static const double clock = 25175000.0 / 16;
	const struct ay *a = &m->ay;
	const float w = CalcTextSize("0").x;
	unsigned noise = a->reg[6] & 0x1f, envelope = (unsigned)(a->reg[12] << 8 | a->reg[11]);

	if (BeginTable("channels", 6, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg)) {
		for (const char *name : { "Channel", "Period", "Frequency", "Mixer", "Volume", "Amplitude" }) {
			TableSetupColumn(name);
		}
		TableHeadersRow();
		for (unsigned i = 0; i < 3; ++i) {
			unsigned period = (a->reg[2 * i + 1] & 0xfu) << 8 | a->reg[2 * i];
			bool tone = !(a->reg[7] & (1u << i)), withNoise = !(a->reg[7] & (8u << i));

			TableNextRow();
			TableNextColumn();
			Text("%c", 'A' + i);
			TableNextColumn();
			Text("%03X", period);
			TableNextColumn();
			Text("%.1f Hz", clock / 16 / ((period != 0) ? period : 1));
			TableNextColumn();
			TextUnformatted(tone ? (withNoise ? "tone, noise" : "tone") : (withNoise ? "noise" : "off"));
			TableNextColumn();
			if (a->reg[8 + i] & 0x10) {
				TextUnformatted("envelope");
			}
			else {
				Text("%u", a->reg[8 + i] & 0xfu);
			}
			TableNextColumn();
			ProgressBar((float)ay_amplitude(a, i) / 15, ImVec2(w * 14, GetTextLineHeight()), "");
		}
		EndTable();
	}
	Spacing();
	panels_field("Noise", "period %02X, %.0f Hz", noise, clock / 16 / ((noise != 0) ? noise : 1));
	panels_field("Envelope", "period %04X, %.2f Hz, shape %X", envelope, clock / 256 / ((envelope != 0) ? envelope : 1),
		a->reg[13] & 0xfu);
	panels_field("Port A", "%02X, %s", ay_portA(a), (a->reg[7] & 0x40) ? "output" : "input");
	Separator();
	TextColored(colour::dim, "Registers (port C0 - address, C1 - data)");
	for (unsigned i = 0; i < 16; ++i) {
		if (i % 8 != 0) {
			SameLine(0, w * 2);
		}
		TextColored((i == a->selected) ? colour::accent : colour::dim, "%X", i);
		SameLine(0, w * .5f);
		Text("%02X", a->reg[i]);
	}
}

void Panels::video()
{
	const struct vga *v = &m->vga;
	const float w = CalcTextSize("0").x;

	panels_field("Mode", "80x60 characters, %s", v->colour ? "16 colours" : "monochrome");
	panels_field("Memory", "%05X-%05X", m->vramBase, MACHINE_RAM_SIZE - 1);
	panels_field("Raster line", "%u%s", v->line, (v->line >= VGA_HEIGHT) ? ", VBLANK" : "");
	panels_field("Frame", "%llu", (unsigned long long)v->frames);
	panels_field("INT2", "%s (port 40 clears it)", v->irq ? "active" : "off");
	panels_field("Port A of AY", "%02X", v->port);
	panels_field("Scroll", "%u lines", v->port & 0x3fu);
	panels_field("Font bank", "%u", v->port >> 6);
	if (v->colour) {
		TextColored(colour::dim, "Colours");
		for (int i = 0; i < 16; ++i) {
			uint32_t rgb = vga_rgb((unsigned)i);
			ImVec2 p;

			SameLine((i == 0) ? w * 14 : 0, 2);
			p = GetCursorScreenPos();
			GetWindowDrawList()->AddRectFilled(p, ImVec2(p.x + w * 2.5f, p.y + GetTextLineHeight()),
				IM_COL32(rgb >> 16, rgb >> 8 & 0xff, rgb & 0xff, 255));
			Dummy(ImVec2(w * 2.5f, GetTextLineHeight()));
			SetItemTooltip("%X", i);
		}
	}
}

void Panels::keyboard()
{
	const struct keyboard *k = &m->keyboard;

	TextColored(colour::dim, "Matrix, A0-A3 of the port 80 choose a column");
	if (!BeginTable("matrix", 17, ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_BordersInner)) {
		return;
	}
	TableNextRow();
	TableNextColumn();
	for (unsigned col = 0; col < KEYBOARD_COLS; ++col) {
		TableNextColumn();
		TextColored(colour::dim, "%X", col);
	}
	for (unsigned row = 0; row < KEYBOARD_ROWS; ++row) {
		TableNextRow();
		TableNextColumn();
		TextColored(colour::dim, "D%u", row);
		for (unsigned col = 0; col < KEYBOARD_COLS; ++col) {
			TableNextColumn();
			if (k->matrix[col][row] != 0) {
				TextColored(colour::good, "\xe2\x97\x8f");
			}
			else {
				TextColored(colour::dim, "\xc2\xb7");
			}
		}
	}
	TableNextRow();
	TableNextColumn();
	TextColored(colour::dim, "Read");
	for (unsigned col = 0; col < KEYBOARD_COLS; ++col) {
		TableNextColumn();
		Text("%02X", keyboard_read(k, col));
	}
	EndTable();
}
