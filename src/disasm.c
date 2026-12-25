/* ZAKSIM - disassembler of Z180 */

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "disasm.h"

struct state {
	struct disasm *d;
	uint16_t pc;
	uint8_t (*read)(void *ctx, uint16_t addr);
	void *ctx;
	const char *index; /* "ix", "iy" or NULL */
	int8_t offset;
};

static const char *const names8[8] = { "b", "c", "d", "e", "h", "l", "(hl)", "a" };
static const char *const names16[4] = { "bc", "de", "hl", "sp" };
static const char *const conditions[8] = { "nz", "z", "nc", "c", "po", "pe", "p", "m" };
static const char *const operations[8] = { "add a, ", "adc a, ", "sub ", "sbc a, ", "and ", "xor ", "or ", "cp " };

static uint8_t next(struct state *s)
{
	uint8_t data = s->read(s->ctx, (uint16_t)(s->pc + s->d->length));

	s->d->bytes[s->d->length++] = data;

	return data;
}

static uint16_t next16(struct state *s)
{
	uint8_t low = next(s);

	return (uint16_t)(next(s) << 8 | low);
}

static void print(struct state *s, const char *format, ...)
{
	va_list args;

	va_start(args, format);
	vsnprintf(s->d->text, sizeof(s->d->text), format, args);
	va_end(args);
}

static uint16_t address(struct state *s, uint16_t value)
{
	s->d->hasAddress = true;
	s->d->address = value;

	return value;
}

static uint8_t port(struct state *s, uint8_t value)
{
	s->d->hasPort = true;
	s->d->address = value;

	return value;
}

static void invalid(struct state *s)
{
	char text[24] = "";

	for (unsigned i = 0; i < s->d->length; ++i) {
		snprintf(text + strlen(text), sizeof(text) - strlen(text), "%s%02Xh", (i != 0) ? ", " : "", s->d->bytes[i]);
	}
	print(s, "db %s", text);
	s->d->flow = disasm_invalid;
}

/* (HL) or (IX+d), whose offset has already been read */
static const char *memory(const struct state *s, char buffer[16])
{
	if (s->index == NULL) {
		return "(hl)";
	}
	snprintf(buffer, 16, "(%s%c%02Xh)", s->index, (s->offset < 0) ? '-' : '+',
		(s->offset < 0) ? -s->offset : s->offset);

	return buffer;
}

static const char *operand8(const struct state *s, unsigned reg, char buffer[16])
{
	return (reg == 6) ? memory(s, buffer) : names8[reg];
}

static const char *pair(const struct state *s, unsigned ww)
{
	return (ww == 2 && s->index != NULL) ? s->index : names16[ww];
}

static void prefixCb(struct state *s)
{
	static const char *const shifts[8] = { "rlc", "rrc", "rl", "rr", "sla", "sra", NULL, "srl" };
	static const char *const bits[4] = { NULL, "bit", "res", "set" };
	char buffer[16];
	uint8_t op;

	if (s->index != NULL) {
		s->offset = (int8_t)next(s);
	}
	op = next(s);
	if ((s->index != NULL && (op & 7) != 6) || (op & 0xf8) == 0x30) {
		invalid(s);
	}
	else if (op < 0x40) {
		print(s, "%s %s", shifts[op >> 3], operand8(s, op & 7, buffer));
	}
	else {
		print(s, "%s %u, %s", bits[op >> 6], (op >> 3) & 7u, operand8(s, op & 7, buffer));
	}
}

static void prefixEd(struct state *s)
{
	static const char *const block[4][4] = {
		{ "ldi", "cpi", "ini", "outi" }, { "ldd", "cpd", "ind", "outd" },
		{ "ldir", "cpir", "inir", "otir" }, { "lddr", "cpdr", "indr", "otdr" }
	};
	static const struct {
		uint8_t op;
		const char *text;
	} simple[] = {
		{ 0x44, "neg" }, { 0x45, "retn" }, { 0x4d, "reti" }, { 0x46, "im 0" }, { 0x56, "im 1" },
		{ 0x5e, "im 2" }, { 0x47, "ld i, a" }, { 0x4f, "ld r, a" }, { 0x57, "ld a, i" },
		{ 0x5f, "ld a, r" }, { 0x67, "rrd" }, { 0x6f, "rld" }, { 0x76, "slp" }, { 0x83, "otim" },
		{ 0x8b, "otdm" }, { 0x93, "otimr" }, { 0x9b, "otdmr" }
	};
	uint8_t op = next(s);
	unsigned reg = (op >> 3) & 7, ww = (op >> 4) & 3;

	if (op < 0x40) {
		if ((op & 7) == 0) {
			if (reg == 6) {
				print(s, "in0 (%02Xh)", port(s, next(s)));
			}
			else {
				print(s, "in0 %s, (%02Xh)", names8[reg], port(s, next(s)));
			}
		}
		else if ((op & 7) == 1 && reg != 6) {
			print(s, "out0 (%02Xh), %s", port(s, next(s)), names8[reg]);
		}
		else if ((op & 7) == 4) {
			print(s, "tst %s", names8[reg]);
		}
		else {
			invalid(s);
		}
		return;
	}
	if (op >= 0xa0 && op < 0xc0 && (op & 7) < 4) {
		print(s, "%s", block[(op >> 3) & 3][op & 3]);
		s->d->flow = (op & 0x10) ? disasm_repeat : disasm_next;
		return;
	}
	for (unsigned i = 0; i < sizeof(simple) / sizeof(simple[0]); ++i) {
		if (simple[i].op == op) {
			print(s, "%s", simple[i].text);
			if (op == 0x45 || op == 0x4d) {
				s->d->flow = disasm_return;
			}
			else if (op == 0x76 || op == 0x93 || op == 0x9b) {
				s->d->flow = disasm_repeat;
			}
			return;
		}
	}
	if (op == 0x64) {
		print(s, "tst %02Xh", next(s));
		return;
	}
	if (op == 0x74) {
		print(s, "tstio %02Xh", next(s));
		return;
	}
	if (op >= 0x80 || op == 0x71) {
		invalid(s);
		return;
	}

	switch (op & 0xf) {
		case 0x0: case 0x8:
			if (reg == 6) {
				print(s, "in (c)");
			}
			else {
				print(s, "in %s, (c)", names8[reg]);
			}
			break;
		case 0x1: case 0x9:
			print(s, "out (c), %s", names8[reg]);
			break;
		case 0x2:
			print(s, "sbc hl, %s", names16[ww]);
			break;
		case 0xa:
			print(s, "adc hl, %s", names16[ww]);
			break;
		case 0x3:
			print(s, "ld (%04Xh), %s", address(s, next16(s)), names16[ww]);
			break;
		case 0xb:
			print(s, "ld %s, (%04Xh)", names16[ww], address(s, next16(s)));
			break;
		case 0xc:
			print(s, "mlt %s", names16[ww]);
			break;
		default:
			invalid(s);
			break;
	}
}

static void low(struct state *s, uint8_t op)
{
	static const char *const accumulator[8] = { "rlca", "rrca", "rla", "rra", "daa", "cpl", "scf", "ccf" };
	unsigned reg = (op >> 3) & 7, ww = (op >> 4) & 3;
	char buffer[16];

	switch (op & 0xf) {
		case 0x0: case 0x8:
			if (op == 0x00) {
				print(s, "nop");
			}
			else if (op == 0x08) {
				print(s, "ex af, af'");
			}
			else {
				int8_t offset = (int8_t)next(s);
				uint16_t target = address(s, (uint16_t)(s->pc + 2 + offset));

				s->d->flow = disasm_jump;
				if (op == 0x10) {
					print(s, "djnz %04Xh", target);
				}
				else if (op == 0x18) {
					print(s, "jr %04Xh", target);
				}
				else {
					print(s, "jr %s, %04Xh", conditions[reg - 4], target);
				}
			}
			return;
		case 0x1:
			print(s, "ld %s, %04Xh", pair(s, ww), address(s, next16(s)));
			return;
		case 0x9:
			print(s, "add %s, %s", pair(s, 2), pair(s, ww));
			return;
		case 0x3:
			print(s, "inc %s", pair(s, ww));
			return;
		case 0xb:
			print(s, "dec %s", pair(s, ww));
			return;
		default:
			break;
	}

	switch (op) {
		case 0x02: case 0x12:
			print(s, "ld (%s), a", names16[ww]);
			return;
		case 0x0a: case 0x1a:
			print(s, "ld a, (%s)", names16[ww]);
			return;
		case 0x22:
			print(s, "ld (%04Xh), %s", address(s, next16(s)), pair(s, 2));
			return;
		case 0x2a:
			print(s, "ld %s, (%04Xh)", pair(s, 2), address(s, next16(s)));
			return;
		case 0x32:
			print(s, "ld (%04Xh), a", address(s, next16(s)));
			return;
		case 0x3a:
			print(s, "ld a, (%04Xh)", address(s, next16(s)));
			return;
		default:
			break;
	}

	if ((op & 7) == 7) {
		print(s, "%s", accumulator[reg]);
		return;
	}
	if (reg == 6 && s->index != NULL) {
		s->offset = (int8_t)next(s);
	}
	if ((op & 7) == 6) {
		print(s, "ld %s, %02Xh", operand8(s, reg, buffer), next(s));
	}
	else {
		print(s, "%s %s", ((op & 7) == 4) ? "inc" : "dec", operand8(s, reg, buffer));
	}
}

static void decode(struct state *s, uint8_t op);

static void high(struct state *s, uint8_t op)
{
	static const char *const stack[4] = { "bc", "de", "hl", "af" };
	unsigned cc = (op >> 3) & 7, ww = (op >> 4) & 3;
	const char *reg = (ww == 2) ? pair(s, 2) : stack[ww];

	switch (op & 7) {
		case 0:
			print(s, "ret %s", conditions[cc]);
			s->d->flow = disasm_return;
			return;
		case 2:
			print(s, "jp %s, %04Xh", conditions[cc], address(s, next16(s)));
			s->d->flow = disasm_jump;
			return;
		case 4:
			print(s, "call %s, %04Xh", conditions[cc], address(s, next16(s)));
			s->d->flow = disasm_call;
			return;
		case 6:
			if (operations[cc][3] == ' ') {
				print(s, "%.3s %s%02Xh", operations[cc], operations[cc] + 4, next(s));
			}
			else {
				print(s, "%.2s %02Xh", operations[cc], next(s));
			}
			return;
		case 7:
			print(s, "rst %02Xh", address(s, op & 0x38));
			s->d->flow = disasm_call;
			return;
		default:
			break;
	}

	switch (op) {
		case 0xc1: case 0xd1: case 0xe1: case 0xf1:
			print(s, "pop %s", reg);
			break;
		case 0xc5: case 0xd5: case 0xe5: case 0xf5:
			print(s, "push %s", reg);
			break;
		case 0xc9:
			print(s, "ret");
			s->d->flow = disasm_return;
			break;
		case 0xd9:
			print(s, "exx");
			break;
		case 0xe9:
			print(s, "jp (%s)", pair(s, 2));
			s->d->flow = disasm_jump;
			break;
		case 0xf9:
			print(s, "ld sp, %s", pair(s, 2));
			break;
		case 0xc3:
			print(s, "jp %04Xh", address(s, next16(s)));
			s->d->flow = disasm_jump;
			break;
		case 0xcd:
			print(s, "call %04Xh", address(s, next16(s)));
			s->d->flow = disasm_call;
			break;
		case 0xd3:
			print(s, "out (%02Xh), a", port(s, next(s)));
			break;
		case 0xdb:
			print(s, "in a, (%02Xh)", port(s, next(s)));
			break;
		case 0xe3:
			print(s, "ex (sp), %s", pair(s, 2));
			break;
		case 0xeb:
			print(s, "ex de, hl");
			break;
		case 0xf3:
			print(s, "di");
			break;
		case 0xfb:
			print(s, "ei");
			break;
		case 0xcb:
			prefixCb(s);
			break;
		case 0xed:
			prefixEd(s);
			break;
		default: { /* 0xdd, 0xfd */
			s->index = (op == 0xdd) ? "ix" : "iy";
			op = next(s);
			switch (op) {
				case 0x09: case 0x19: case 0x29: case 0x39: case 0x21: case 0x22: case 0x23: case 0x2a: case 0x2b:
				case 0x34: case 0x35: case 0x36: case 0xcb: case 0xe1: case 0xe3: case 0xe5: case 0xe9: case 0xf9:
					decode(s, op);
					break;
				default:
					if (op >= 0x40 && op < 0xc0 && op != 0x76 && ((op & 7) == 6 || (op & 0xf8) == 0x70)) {
						decode(s, op);
					}
					else {
						invalid(s);
					}
					break;
			}
			break;
		}
	}
}

static void decode(struct state *s, uint8_t op)
{
	char buffer[16];
	unsigned dst = (op >> 3) & 7, src = op & 7;

	if (op < 0x40) {
		low(s, op);
		return;
	}
	if (op >= 0xc0) {
		high(s, op);
		return;
	}
	if (op == 0x76) {
		print(s, "halt");
		s->d->flow = disasm_repeat;
		return;
	}
	if (s->index != NULL && (src == 6 || (op < 0x80 && dst == 6))) {
		s->offset = (int8_t)next(s);
	}
	if (op < 0x80) {
		if (dst == 6) {
			print(s, "ld %s, %s", memory(s, buffer), names8[src]);
		}
		else {
			print(s, "ld %s, %s", names8[dst], operand8(s, src, buffer));
		}
	}
	else if (operations[dst][3] == ' ') {
		print(s, "%.3s %s%s", operations[dst], operations[dst] + 4, operand8(s, src, buffer));
	}
	else {
		print(s, "%.2s %s", operations[dst], operand8(s, src, buffer));
	}
}

void disasm(struct disasm *d, uint16_t pc, uint8_t (*read)(void *ctx, uint16_t addr), void *ctx)
{
	struct state s = { .d = d, .pc = pc, .read = read, .ctx = ctx };

	memset(d, 0, sizeof(*d));
	decode(&s, next(&s));
}
