/* ZAKSIM - debugger: breakpoints, stepping and symbols, without any user interface */

#define _POSIX_C_SOURCE 200809L

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "debug.h"

#define DEBUG_CALLERS 16 /* shown in a dump */

/* ---------- Memory and names ---------- */

uint8_t debug_peek(const struct debug *d, uint16_t addr)
{
	return machine_peek(d->m, z180_translate(&d->m->cpu, addr));
}

void debug_poke(struct debug *d, uint16_t addr, uint8_t data)
{
	machine_poke(d->m, z180_translate(&d->m->cpu, addr), data);
}

static uint8_t debug_read(void *ctx, uint16_t addr)
{
	return debug_peek(ctx, addr);
}

void debug_disasm(const struct debug *d, uint16_t addr, struct disasm *out)
{
	disasm(out, addr, debug_read, (void *)d);
}

const char *debug_area(const struct machine *m, uint32_t addr)
{
	if (addr >= m->vramBase) {
		return "VRAM";
	}
	if (m->romOn && addr < MACHINE_ROM_SIZE) {
		return "EPROM";
	}

	return (addr < 0x80000) ? "RAM0" : "RAM1";
}

const char *debug_portName(const struct machine *m, uint8_t port)
{
	static const char *const fdc[8] = {
		"FDC SRA", "FDC SRB", "FDC DOR", "FDC TDR", "FDC MSR", "FDC FIFO", "FDC", "FDC DIR/CCR"
	};
	static const char *const cf[8] = {
		"CF data", "CF error/feature", "CF count", "CF LBA 0-7", "CF LBA 8-15", "CF LBA 16-23", "CF device",
		"CF status/command"
	};
	static const char *const pio[4] = { "PIO A data", "PIO B data", "PIO A control", "PIO B control" };
	const char *name;

	if ((port & 0xc0) == (m->cpu.icr & 0xc0)) {
		name = z180_registerName(port & 0x3f);
		return (name != NULL) ? name : "";
	}

	switch (port & 0xe0) {
		case machine_portVblank:
			return "VBLANK acknowledge";
		case machine_portRom:
			return "ROM disable";
		case machine_portKeyboard:
			return "keyboard";
		case machine_portPio:
			return pio[port & 3];
		case machine_portSound:
			return (port & 1) ? "AY data" : "AY address";
		case machine_portDisk:
			return (m->type == machine_zak180) ? fdc[port & 7] : cf[port & 7];
		default:
			return "";
	}
}

/* ---------- Expressions ---------- */

struct parser {
	const struct debug *d;
	const char *p;
	bool ok;
	unsigned depth;
};

static int32_t parse_level(struct parser *s, unsigned level);

static bool parse_register(const struct debug *d, const char *name, int32_t *value)
{
	const struct z180 *cpu = &d->m->cpu;
	const struct {
		const char *name;
		int32_t value;
	} list[] = {
		{ "a", cpu->r[z180_A] }, { "f", cpu->r[z180_F] }, { "b", cpu->r[z180_B] }, { "c", cpu->r[z180_C] },
		{ "d", cpu->r[z180_D] }, { "e", cpu->r[z180_E] }, { "h", cpu->r[z180_H] }, { "l", cpu->r[z180_L] },
		{ "af", z180_af(cpu) }, { "bc", z180_bc(cpu) }, { "de", z180_de(cpu) }, { "hl", z180_hl(cpu) },
		{ "ix", cpu->ix }, { "iy", cpu->iy }, { "sp", cpu->sp }, { "pc", cpu->pc },
		{ "i", cpu->i }, { "r", cpu->refresh },
		{ "cbr", cpu->cbr }, { "bbr", cpu->bbr }, { "cbar", cpu->cbar },
		{ "data", d->accessData }, { "addr", (int32_t)d->accessAddress }
	};

	for (size_t i = 0; i < sizeof(list) / sizeof(list[0]); ++i) {
		if (strcasecmp(list[i].name, name) == 0) {
			*value = list[i].value;
			return true;
		}
	}

	return false;
}

static bool parse_number(const char *text, int32_t *value)
{
	char *end;
	unsigned long number = strtoul(text, &end, 16);

	if (!isxdigit((unsigned char)*text) || *end != '\0' || number > 0xfffff) {
		return false;
	}
	*value = (int32_t)number;

	return true;
}

static void parse_space(struct parser *s)
{
	while (isspace((unsigned char)*s->p)) {
		++s->p;
	}
}

static int32_t parse_value(struct parser *s)
{
	char name[64];
	size_t length = 0;
	int32_t value = 0;

	parse_space(s);
	if (++s->depth > 32) {
		s->ok = false;
	}
	else if (*s->p == '(' || *s->p == '[') {
		char close = (*s->p == '(') ? ')' : ']';

		++s->p;
		value = parse_level(s, 0);
		parse_space(s);
		if (*s->p != close) {
			s->ok = false;
		}
		else {
			++s->p;
			if (close == ']') {
				value = debug_peek(s->d, (uint16_t)value);
			}
		}
	}
	else if (*s->p == '!' || *s->p == '~' || *s->p == '-') {
		char op = *s->p++;

		value = parse_value(s);
		value = (op == '!') ? !value : (op == '~') ? ~value : -value;
	}
	else {
		while ((isalnum((unsigned char)*s->p) || *s->p == '_' || *s->p == '.') && length < sizeof(name) - 1) {
			name[length++] = *s->p++;
		}
		name[length] = '\0';
		if (!parse_register(s->d, name, &value) && !parse_number(name, &value)) {
			const struct debug_symbol *symbol = debug_findSymbol(s->d, name);

			if (symbol != NULL) {
				value = symbol->address;
			}
			else {
				s->ok = false;
			}
		}
	}
	--s->depth;

	return value;
}

static int32_t parse_level(struct parser *s, unsigned level)
{
	static const struct {
		const char *text;
		unsigned level;
	} operators[] = {
		{ "||", 0 }, { "&&", 1 }, { "==", 3 }, { "!=", 3 }, { "<=", 4 }, { ">=", 4 },
		{ "|", 2 }, { "^", 2 }, { "&", 5 }, { "=", 3 }, { "<", 4 }, { ">", 4 }, { "+", 6 }, { "-", 6 }
	};
	int32_t left, right;

	if (level == 7) {
		return parse_value(s);
	}

	left = parse_level(s, level + 1);
	while (s->ok) {
		size_t i;

		parse_space(s);
		for (i = 0; i < sizeof(operators) / sizeof(operators[0]); ++i) {
			if (strncmp(s->p, operators[i].text, strlen(operators[i].text)) == 0) {
				break;
			}
		}
		if (i == sizeof(operators) / sizeof(operators[0]) || operators[i].level != level) {
			break;
		}
		s->p += strlen(operators[i].text);
		right = parse_level(s, level + 1);
		switch (operators[i].text[0]) {
			case '|':
				left = (operators[i].text[1] == '|') ? (left || right) : (left | right);
				break;
			case '&':
				left = (operators[i].text[1] == '&') ? (left && right) : (left & right);
				break;
			case '^':
				left ^= right;
				break;
			case '=':
				left = left == right;
				break;
			case '!':
				left = left != right;
				break;
			case '<':
				left = (operators[i].text[1] == '=') ? (left <= right) : (left < right);
				break;
			case '>':
				left = (operators[i].text[1] == '=') ? (left >= right) : (left > right);
				break;
			case '+':
				left = (int32_t)((uint32_t)left + (uint32_t)right);
				break;
			default:
				left = (int32_t)((uint32_t)left - (uint32_t)right);
				break;
		}
	}

	return left;
}

bool debug_evaluate(const struct debug *d, const char *text, int32_t *value)
{
	struct parser s = { .d = d, .p = text, .ok = true };

	*value = parse_level(&s, 0);
	parse_space(&s);

	return s.ok && *s.p == '\0';
}

bool debug_parseAddress(const struct debug *d, const char *text, uint32_t *addr)
{
	int32_t value;

	/* "c0" and "de" are more often numbers here, but registers go first like everywhere */
	if (!debug_evaluate(d, text, &value) || value < 0 || value > 0xfffff) {
		return false;
	}
	*addr = (uint32_t)value;

	return true;
}

/* ---------- Breakpoints ---------- */

static bool debug_check(struct debug *d, struct debug_breakpoint *b)
{
	int32_t value;

	if (b->condition[0] != '\0' && (!debug_evaluate(d, b->condition, &value) || value == 0)) {
		return false;
	}
	++b->hits;

	return true;
}

static void debug_watch(void *ctx, enum z180_access type, uint32_t logical, uint32_t physical, uint8_t data)
{
	struct debug *d = (struct debug *)((struct machine *)ctx)->debug;

	for (unsigned i = 0; i < d->count; ++i) {
		static const char *const names[] = { "read", "write", "in", "out" };
		static const uint8_t masks[] = {
			[debug_memoryRead] = 1u << z180_read, [debug_memoryWrite] = 1u << z180_write,
			[debug_memoryAccess] = 1u << z180_read | 1u << z180_write,
			[debug_ioRead] = 1u << z180_in, [debug_ioWrite] = 1u << z180_out,
			[debug_ioAccess] = 1u << z180_in | 1u << z180_out
		};
		struct debug_breakpoint *b = &d->breakpoints[i];
		bool io = type == z180_in || type == z180_out;
		uint32_t addr = b->physical ? physical : logical;

		if (!b->enabled || b->event < debug_memoryRead || b->event > debug_ioAccess ||
				!(masks[b->event] & (1u << type))) {
			continue;
		}
		if (io) {
			addr = physical & 0xff; /* only this part is decoded */
		}
		if (addr < b->from || addr > b->to) {
			continue;
		}
		d->accessAddress = addr;
		d->accessData = data;
		if (debug_check(d, b) && !d->hit) {
			d->hit = true;
			snprintf(d->reason, sizeof(d->reason), io ? "breakpoint %u, %s %02X, data %02X%s" :
				"breakpoint %u, %s %05X, data %02X%s", i + 1, names[type], (unsigned)physical & (io ? 0xffu : 0xfffffu),
				data, (logical == Z180_NO_ADDRESS) ? ", by DMA" : "");
		}
	}
}

void debug_update(struct debug *d)
{
	bool watch = false;

	for (unsigned i = 0; i < d->count; ++i) {
		watch = watch || (d->breakpoints[i].enabled && d->breakpoints[i].event >= debug_memoryRead &&
			d->breakpoints[i].event <= debug_ioAccess);
	}
	d->m->cpu.bus.watch = watch ? debug_watch : NULL;
}

struct debug_breakpoint *debug_add(struct debug *d, enum debug_event event, bool physical, uint32_t from, uint32_t to)
{
	struct debug_breakpoint *b;

	if (d->count == DEBUG_BREAKPOINTS) {
		return NULL;
	}
	b = &d->breakpoints[d->count++];
	*b = (struct debug_breakpoint){ .enabled = true, .event = event, .physical = physical, .from = from, .to = to };
	debug_update(d);

	return b;
}

void debug_remove(struct debug *d, unsigned index)
{
	if (index >= d->count) {
		return;
	}
	--d->count;
	memmove(&d->breakpoints[index], &d->breakpoints[index + 1], (d->count - index) * sizeof(d->breakpoints[0]));
	debug_update(d);
}

struct debug_breakpoint *debug_find(struct debug *d, uint16_t addr)
{
	for (unsigned i = 0; i < d->count; ++i) {
		struct debug_breakpoint *b = &d->breakpoints[i];
		uint32_t place = b->physical ? z180_translate(&d->m->cpu, addr) : addr;

		if (b->event == debug_execute && place >= b->from && place <= b->to) {
			return b;
		}
	}

	return NULL;
}

bool debug_parseBreakpoint(struct debug *d, const char *text)
{
	bool physical = (text[0] == 'p' || text[0] == 'P') && isxdigit((unsigned char)text[1]);
	uint32_t addr;

	if (!debug_parseAddress(d, physical ? text + 1 : text, &addr) || (!physical && addr > 0xffff)) {
		return false;
	}

	return debug_add(d, debug_execute, physical, addr, addr) != NULL;
}

/* Is there a breakpoint at the instruction that is about to be executed */
static bool debug_atBreakpoint(struct debug *d)
{
	const struct z180 *cpu = &d->m->cpu;
	uint32_t physical = z180_translate(cpu, cpu->pc);

	for (unsigned i = 0; i < d->count; ++i) {
		struct debug_breakpoint *b = &d->breakpoints[i];
		uint32_t addr = b->physical ? physical : cpu->pc;

		if (b->enabled && b->event == debug_execute && addr >= b->from && addr <= b->to) {
			d->accessAddress = addr;
			if (debug_check(d, b)) {
				snprintf(d->reason, sizeof(d->reason), "breakpoint %u at %04X", i + 1, cpu->pc);
				return true;
			}
		}
	}

	return false;
}

static bool debug_afterStep(struct debug *d, uint32_t traps, bool wasHalted)
{
	static const char *const names[] = {
		"", "NMI", "INT0", "INT1", "INT2", "PRT0", "PRT1", "DMA0", "DMA1", "CSI/O", "ASCI0", "ASCI1"
	};
	const struct z180 *cpu = &d->m->cpu;
	bool dead = cpu->halted && !wasHalted && !cpu->ief1;

	if (cpu->accepted == z180_irqNone && cpu->traps == traps && !dead) {
		return false;
	}
	for (unsigned i = 0; i < d->count; ++i) {
		struct debug_breakpoint *b = &d->breakpoints[i];

		if (!b->enabled) {
			continue;
		}
		if (b->event == debug_interrupt && cpu->accepted != z180_irqNone &&
				(b->from == 0 || b->from == cpu->accepted) && debug_check(d, b)) {
			snprintf(d->reason, sizeof(d->reason), "breakpoint %u, %s accepted", i + 1, names[cpu->accepted]);
			return true;
		}
		if (b->event == debug_trap && cpu->traps != traps && debug_check(d, b)) {
			snprintf(d->reason, sizeof(d->reason), "breakpoint %u, undefined opcode", i + 1);
			return true;
		}
		if (b->event == debug_halt && dead && debug_check(d, b)) {
			snprintf(d->reason, sizeof(d->reason), "breakpoint %u, HALT with interrupts disabled", i + 1);
			return true;
		}
	}

	return false;
}

/* ---------- Running ---------- */

void debug_continue(struct debug *d)
{
	d->mode = debug_free;
	d->resume = true;
}

void debug_runTo(struct debug *d, uint16_t addr)
{
	d->mode = debug_until;
	d->target = addr;
	d->checkSp = false;
	d->resume = true;
}

void debug_stepInto(struct debug *d)
{
	d->mode = debug_free;
	d->hit = false;
	z180_step(&d->m->cpu);
	machine_sync(d->m);
	if (!d->hit) {
		snprintf(d->reason, sizeof(d->reason), "step");
	}
}

bool debug_stepOver(struct debug *d)
{
	const struct z180 *cpu = &d->m->cpu;
	struct disasm code;

	if (cpu->halted || cpu->sleeping) {
		debug_runTo(d, cpu->pc);
		return false;
	}
	debug_disasm(d, cpu->pc, &code);
	if (code.flow != disasm_call && code.flow != disasm_repeat) {
		debug_stepInto(d);
		return true;
	}
	debug_runTo(d, (uint16_t)(cpu->pc + code.length));
	/* Don't stop in a deeper call of the same code */
	d->checkSp = true;
	d->sp = cpu->sp;

	return false;
}

void debug_stepOut(struct debug *d)
{
	d->mode = debug_out;
	d->sp = d->m->cpu.sp;
	d->resume = true;
}

static bool debug_reached(struct debug *d, bool returned)
{
	const struct z180 *cpu = &d->m->cpu;

	if (d->mode == debug_until && cpu->pc == d->target && !cpu->halted && !cpu->sleeping &&
			(!d->checkSp || cpu->sp >= d->sp)) {
		snprintf(d->reason, sizeof(d->reason), d->checkSp ? "step" : "at %04X", cpu->pc);
		return true;
	}
	if (d->mode == debug_out && returned && cpu->sp > d->sp) {
		snprintf(d->reason, sizeof(d->reason), "returned");
		return true;
	}

	return false;
}

bool debug_run(struct debug *d, unsigned cycles)
{
	struct z180 *cpu = &d->m->cpu;
	uint64_t end = cpu->cycles + cycles;
	bool stop = false;

	if (d->mode == debug_free && d->count == 0) {
		machine_run(d->m, cycles);
		return false;
	}

	d->hit = false;
	while (!stop && cpu->cycles < end) {
		uint32_t traps = cpu->traps;
		bool wasHalted = cpu->halted;
		bool idle = cpu->halted || cpu->sleeping, returned = false;

		if (!d->resume && !idle && debug_atBreakpoint(d)) {
			stop = true;
			break;
		}
		d->resume = false;
		if (d->mode == debug_out && !idle) {
			struct disasm code;

			debug_disasm(d, cpu->pc, &code);
			returned = code.flow == disasm_return;
		}
		cpu->accepted = z180_irqNone;
		z180_step(cpu);
		returned = returned && cpu->accepted == z180_irqNone;
		stop = debug_afterStep(d, traps, wasHalted) || d->hit || debug_reached(d, returned);
	}
	machine_run(d->m, 0); /* finish the work of devices */

	if (stop) {
		d->mode = debug_free;
	}

	return stop;
}

unsigned debug_callers(const struct debug *d, struct debug_caller *out, unsigned max)
{
	unsigned count = 0;
	uint16_t sp = d->m->cpu.sp;

	for (unsigned i = 0; i < 256 && count < max; ++i, sp += 2) {
		uint16_t ret = (uint16_t)(debug_peek(d, sp) | debug_peek(d, (uint16_t)(sp + 1)) << 8);
		uint8_t call = debug_peek(d, (uint16_t)(ret - 3)), rst = debug_peek(d, (uint16_t)(ret - 1));

		if (sp >= 0xfffe) {
			break;
		}
		if (call == 0xcd || (call & 0xc7) == 0xc4) {
			out[count++] = (struct debug_caller){ sp, ret,
				(uint16_t)(debug_peek(d, (uint16_t)(ret - 2)) | rst << 8) };
		}
		else if ((rst & 0xc7) == 0xc7 && rst != 0xff && ret != 0) {
			out[count++] = (struct debug_caller){ sp, ret, rst & 0x38 };
		}
	}

	return count;
}

void debug_dump(const struct debug *d, FILE *out)
{
	const struct machine *m = d->m;
	const struct z180 *cpu = &m->cpu;
	const uint8_t f = cpu->r[z180_F];
	const unsigned areas[4] = { 0, (cpu->cbar & 0xfu) << 12, (cpu->cbar >> 4) << 12, 0x10000 };
	static const char *const areaNames[3] = { "Common 0", "Bank", "Common 1" };
	struct debug_caller callers[DEBUG_CALLERS];
	unsigned count = debug_callers(d, callers, DEBUG_CALLERS);
	unsigned addr;
	char name[128];

	debug_format(d, cpu->pc, name, sizeof(name));
	fprintf(out, "PC   %04X  physical %05X%s%s\n", cpu->pc, z180_translate(cpu, cpu->pc),
		(name[0] != '\0') ? "  " : "", name);
	fprintf(out, "SP   %04X  physical %05X\n", cpu->sp, z180_translate(cpu, cpu->sp));
	fprintf(out, "AF   %04X  BC   %04X  DE   %04X  HL   %04X  IX   %04X  IY   %04X\n", z180_af(cpu), z180_bc(cpu),
		z180_de(cpu), z180_hl(cpu), cpu->ix, cpu->iy);
	fprintf(out, "AF'  %02X%02X  BC'  %02X%02X  DE'  %02X%02X  HL'  %02X%02X  I    %02X    R    %02X\n",
		cpu->alt[z180_A], cpu->alt[z180_F], cpu->alt[z180_B], cpu->alt[z180_C], cpu->alt[z180_D], cpu->alt[z180_E],
		cpu->alt[z180_H], cpu->alt[z180_L], cpu->i, cpu->refresh);
	fprintf(out, "Flags %c%c%c%c%c%c  IM %u  IFF1 %d  IFF2 %d  %s\n", (f & Z180_SF) ? 'S' : '-', (f & Z180_ZF) ? 'Z' : '-',
		(f & Z180_HF) ? 'H' : '-', (f & Z180_PF) ? 'P' : '-', (f & Z180_NF) ? 'N' : '-', (f & Z180_CF) ? 'C' : '-',
		cpu->im, cpu->ief1, cpu->ief2, cpu->sleeping ? "SLP" : cpu->halted ? "HALT" : "running");
	fprintf(out, "Cycle %llu, %.6f s\n", (unsigned long long)cpu->cycles, (double)cpu->cycles / MACHINE_HZ);

	fprintf(out, "\nMMU  CBAR %02X  BBR %02X  CBR %02X  ROM %s\n", cpu->cbar, cpu->bbr, cpu->cbr, m->romOn ? "on" : "off");
	for (unsigned i = 0; i < 3; ++i) {
		if (areas[i] < areas[i + 1]) {
			fprintf(out, "  %-8s  %04X-%04X  %05X-%05X\n", areaNames[i], areas[i], areas[i + 1] - 1,
				z180_translate(cpu, (uint16_t)areas[i]), z180_translate(cpu, (uint16_t)(areas[i + 1] - 1)));
		}
	}

	fputs("\nCode\n", out);
	addr = cpu->pc;
	if (cpu->halted && addr != 0) {
		--addr; /* PC is already after HALT */
	}
	for (unsigned i = 0; i < 8 && addr <= 0xffff; ++i) {
		struct disasm code;
		char bytes[16] = "";

		debug_disasm(d, (uint16_t)addr, &code);
		for (unsigned j = 0; j < code.length; ++j) {
			snprintf(bytes + 3 * j, sizeof(bytes) - 3 * j, "%02X ", code.bytes[j]);
		}
		name[0] = '\0';
		if (code.hasPort) {
			snprintf(name, sizeof(name), "%s", debug_portName(m, (uint8_t)code.address));
		}
		else if (code.hasAddress) {
			debug_format(d, code.address, name, sizeof(name));
		}
		fprintf(out, "%c %04X  %-12s %-*s%s%s\n", (addr == cpu->pc) ? '>' : ' ', addr, bytes,
			(name[0] != '\0') ? 24 : 0, code.text, (name[0] != '\0') ? "; " : "", name);
		addr += code.length;
	}

	fputs("\nStack\n", out);
	addr = cpu->sp;
	for (unsigned i = 0; i < 16 && addr < 0xffff; ++i, addr += 2) {
		uint16_t data = (uint16_t)(debug_peek(d, (uint16_t)addr) | debug_peek(d, (uint16_t)(addr + 1)) << 8);

		name[0] = '\0';
		for (unsigned j = 0; j < count; ++j) {
			if (callers[j].sp == addr) {
				debug_format(d, data, name, sizeof(name));
			}
		}
		fprintf(out, "  %04X  %04X%s%s\n", addr, data, (name[0] != '\0') ? "  " : "", name);
	}

	fputs("\nCalls, found by looking for return addresses on the stack\n", out);
	for (unsigned i = 0; i < count; ++i) {
		char target[128];

		debug_format(d, callers[i].ret, name, sizeof(name));
		debug_format(d, callers[i].target, target, sizeof(target));
		fprintf(out, "  %04X  %-32s called %04X  %s\n", callers[i].ret, name, callers[i].target, target);
	}
}

/* ---------- Symbols ---------- */

static int symbol_compare(const void *a, const void *b)
{
	const struct debug_symbol *x = a, *y = b;

	return (x->address != y->address) ? (int)x->address - (int)y->address : strcmp(x->name, y->name);
}

static bool symbol_add(struct debug *d, uint8_t set, unsigned long address, const char *name)
{
	/* Areas made by the linker aren't interesting */
	if (address > 0xffff || strncmp(name, "l__", 3) == 0 || strncmp(name, "s__", 3) == 0 || name[0] == '.') {
		return true;
	}
	if (d->symbolsCount == d->symbolsMax) {
		size_t max = (d->symbolsMax != 0) ? 2 * d->symbolsMax : 1024;
		struct debug_symbol *symbols = realloc(d->symbols, max * sizeof(*symbols));

		if (symbols == NULL) {
			return false;
		}
		d->symbols = symbols;
		d->symbolsMax = max;
	}
	d->symbols[d->symbolsCount].address = (uint16_t)address;
	d->symbols[d->symbolsCount].set = set;
	d->symbols[d->symbolsCount].name = strdup(name);
	if (d->symbols[d->symbolsCount].name == NULL) {
		return false;
	}
	++d->symbolsCount;

	return true;
}

bool debug_loadSymbols(struct debug *d, const char *path, char *error, unsigned errorSize)
{
	FILE *file;
	char line[512];
	size_t before = d->symbolsCount;
	uint8_t set = (uint8_t)d->setsCount;

	if (d->setsCount == DEBUG_SETS) {
		snprintf(error, errorSize, "Too many files with symbols");
		return false;
	}
	file = fopen(path, "r");
	if (file == NULL) {
		snprintf(error, errorSize, "%s: %s", path, strerror(errno));
		return false;
	}

	while (fgets(line, sizeof(line), file) != NULL) {
		char first[128], second[128], third[128];
		int count = sscanf(line, "%127s %127s %127s", first, second, third);
		size_t length;
		char *end;
		unsigned long address;

		if (count < 2) {
			continue;
		}
		if (strcmp(first, "DEF") == 0 && count == 3) { /* NoICE */
			address = strtoul(third, &end, 0);
			if (*end == '\0') {
				symbol_add(d, set, address, second);
			}
			continue;
		}
		if (count == 3 && (strcasecmp(second, "equ") == 0 || strcmp(second, "=") == 0)) {
			length = strlen(first);
			if (length > 1 && first[length - 1] == ':') {
				first[length - 1] = '\0';
			}
			address = strtoul((third[0] == '$') ? third + 1 : third, &end, 16);
			/* _CODE = 0x8000 in a map is the place of an area, not a function */
			if ((*end == '\0' || strcasecmp(end, "h") == 0) && !(second[0] == '=' && first[0] == '_' &&
					strspn(first, "_ABCDEFGHIJKLMNOPQRSTUVWXYZ") == strlen(first))) {
				symbol_add(d, set, address, first);
			}
			continue;
		}
		/* sdld map or a list: address, name. Names of areas have more columns in numbers. */
		length = strlen(first);
		address = strtoul(first, &end, 16);
		if (*end == '\0' && length >= 4 && (isalpha((unsigned char)second[0]) || second[0] == '_')) {
			symbol_add(d, set, address, second);
		}
	}
	fclose(file);

	if (d->symbolsCount == before) {
		snprintf(error, errorSize, "%s: no symbols found", path);
		return false;
	}
	d->sets[set] = (struct debug_set){ strdup(path), true, (unsigned)(d->symbolsCount - before) };
	++d->setsCount;
	qsort(d->symbols, d->symbolsCount, sizeof(d->symbols[0]), symbol_compare);

	return true;
}

void debug_removeSymbols(struct debug *d, unsigned set)
{
	size_t count = 0;

	if (set >= d->setsCount) {
		return;
	}
	for (size_t i = 0; i < d->symbolsCount; ++i) {
		if (d->symbols[i].set == set) {
			free(d->symbols[i].name);
			continue;
		}
		d->symbols[count] = d->symbols[i];
		if (d->symbols[count].set > set) {
			--d->symbols[count].set;
		}
		++count;
	}
	d->symbolsCount = count;
	free(d->sets[set].path);
	--d->setsCount;
	memmove(&d->sets[set], &d->sets[set + 1], (d->setsCount - set) * sizeof(d->sets[0]));
}

const struct debug_symbol *debug_symbol(const struct debug *d, uint16_t addr)
{
	size_t low = 0, high = d->symbolsCount;

	while (low < high) {
		size_t middle = (low + high) / 2;

		if (d->symbols[middle].address <= addr) {
			low = middle + 1;
		}
		else {
			high = middle;
		}
	}
	while (low > 0) {
		--low;
		if (d->sets[d->symbols[low].set].enabled) {
			return &d->symbols[low];
		}
	}

	return NULL;
}

const struct debug_symbol *debug_findSymbol(const struct debug *d, const char *name)
{
	for (size_t i = 0; i < d->symbolsCount; ++i) {
		const char *symbol = d->symbols[i].name;

		/* C names have an underscore at the beginning */
		if (d->sets[d->symbols[i].set].enabled &&
				(strcmp(symbol, name) == 0 || (symbol[0] == '_' && strcmp(symbol + 1, name) == 0))) {
			return &d->symbols[i];
		}
	}

	return NULL;
}

void debug_format(const struct debug *d, uint16_t addr, char *out, size_t size)
{
	const struct debug_symbol *symbol = debug_symbol(d, addr);

	if (size != 0) {
		out[0] = '\0';
	}
	if (symbol == NULL || addr - symbol->address > 0xfff) {
		return;
	}
	if (symbol->address == addr) {
		snprintf(out, size, "%s", symbol->name);
	}
	else {
		snprintf(out, size, "%s+%X", symbol->name, addr - symbol->address);
	}
}

/* ---------- Life cycle ---------- */

void debug_init(struct debug *d, struct machine *m)
{
	memset(d, 0, sizeof(*d));
	d->m = m;
	m->debug = d;
}

void debug_destroy(struct debug *d)
{
	while (d->setsCount != 0) {
		debug_removeSymbols(d, 0);
	}
	free(d->symbols);
	d->m->cpu.bus.watch = NULL;
	d->m->debug = NULL;
}
