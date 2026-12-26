/* ZAKSIM - Z80180 CPU core
 *
 * Every instruction is made of the same machine cycles as on the real chip, see
 * "Bus and Control Signal Condition in Each Machine Cycle" in the user manual. */

#include <stddef.h>
#include <string.h>

#include "z180_internal.h"

#define CF Z180_CF
#define NF Z180_NF
#define PF Z180_PF
#define HF Z180_HF
#define ZF Z180_ZF
#define SF Z180_SF
#define UF 0x28 /* unused bits */

#define A  cpu->r[z180_A]
#define F  cpu->r[z180_F]
#define B  cpu->r[z180_B]
#define C  cpu->r[z180_C]
#define BC z180_bc(cpu)
#define DE z180_de(cpu)
#define HL z180_hl(cpu)

#define OMCR_M1E 0x80

static uint8_t flagsSz[256];  /* S, Z and unused bits */
static uint8_t flagsSzp[256]; /* and parity */

static void z180_initTables(void)
{
	for (unsigned i = 0; i < 256; ++i) {
		unsigned parity = i ^ (i >> 4);

		parity ^= parity >> 2;
		parity ^= parity >> 1;
		flagsSz[i] = (uint8_t)((i & (SF | UF)) | ((i == 0) ? ZF : 0));
		flagsSzp[i] = flagsSz[i] | ((parity & 1) ? 0 : PF);
	}
}

void z180_init(struct z180 *cpu, const struct z180_bus *bus)
{
	z180_initTables();
	memset(cpu, 0, sizeof(*cpu));
	cpu->bus = *bus;
	cpu->dcd0 = true;
	cpu->asci[0].cts = true;
	cpu->asci[1].cts = false;
	z180_reset(cpu);
}

void z180_reset(struct z180 *cpu)
{
	cpu->pc = 0;
	cpu->sp = 0;
	cpu->i = 0;
	cpu->refresh = 0;
	cpu->im = 0;
	cpu->ief1 = false;
	cpu->ief2 = false;
	cpu->halted = false;
	cpu->sleeping = false;
	cpu->inhibit = false;
	cpu->refreshTimer = 0;
	cpu->refreshRequest = false;
	cpu->m1Temporary = false;
	z180_ioReset(cpu);
}

/* ---------- Bus ---------- */

static void z180_pass(struct z180 *cpu, unsigned cycles)
{
	cpu->cycles += cycles;
	if (cpu->bus.tick != NULL) {
		cpu->bus.tick(cpu->bus.ctx, cycles);
	}
	z180_ioTick(cpu, cycles);

	if (cpu->rcr & 0x80) {
		cpu->refreshTimer += cycles;
		if (cpu->refreshTimer >= (10u << (cpu->rcr & 3))) {
			cpu->refreshTimer %= 10u << (cpu->rcr & 3);
			cpu->refreshRequest = true;
		}
	}
}

void z180_tick(struct z180 *cpu, unsigned cycles)
{
	if (cpu->dmaOn) {
		/* One by one, because a request may be withdrawn for only two clocks */
		for (; cycles > 1; --cycles) {
			z180_pass(cpu, 1);
		}
	}
	z180_pass(cpu, cycles);
}

/* DREQ is sampled at the rising edge of the clock before T3, so when T2 or the last wait
 * state begins. RD and WR are still active then: the device can't take back its request
 * in reply to the access made in this very cycle. */
void z180_busTick(struct z180 *cpu, unsigned cycles)
{
	if (cpu->dmaOn) {
		z180_tick(cpu, cycles - 2);
		z180_sampleDreq(cpu);
		cycles = 2;
	}
	z180_tick(cpu, cycles);
}

static void z180_endCycle(struct z180 *cpu)
{
	if (cpu->refreshRequest) {
		cpu->refreshRequest = false;
		z180_tick(cpu, (cpu->rcr & 0x40) ? 3 : 2);
	}
	if (cpu->dmaOn) {
		z180_dma(cpu);
	}
}

uint32_t z180_translate(const struct z180 *cpu, uint16_t addr)
{
	unsigned page = addr >> 12;

	if (page >= (cpu->cbar >> 4)) {
		page += cpu->cbr;
	}
	else if (page >= (cpu->cbar & 0xfu)) {
		page += cpu->bbr;
	}

	return (uint32_t)(page & 0xff) << 12 | (addr & 0xfff);
}

static void z180_watch(struct z180 *cpu, enum z180_access type, uint32_t logical, uint32_t addr, uint8_t data)
{
	if (cpu->bus.watch != NULL) {
		cpu->bus.watch(cpu->bus.ctx, type, logical, addr, data);
	}
}

uint8_t z180_busRead(struct z180 *cpu, uint32_t logical, uint32_t addr)
{
	uint8_t data;

	z180_busTick(cpu, cpu->memCycles);
	data = cpu->bus.read(cpu->bus.ctx, addr);
	z180_watch(cpu, z180_read, logical, addr, data);

	return data;
}

void z180_busWrite(struct z180 *cpu, uint32_t logical, uint32_t addr, uint8_t data)
{
	z180_busTick(cpu, cpu->memCycles);
	cpu->bus.write(cpu->bus.ctx, addr, data);
	z180_watch(cpu, z180_write, logical, addr, data);
}

/* On-chip registers are accessed without wait states */
static bool z180_isInternal(const struct z180 *cpu, uint16_t port)
{
	return (port & 0xffc0) == (cpu->icr & 0xc0);
}

uint8_t z180_busIn(struct z180 *cpu, uint16_t port)
{
	uint8_t data;

	if (z180_isInternal(cpu, port)) {
		z180_busTick(cpu, 3);
		if (cpu->icr & 0xc0) {
			cpu->bus.in(cpu->bus.ctx, port); /* appears on the bus, the data is ignored */
		}
		data = z180_ioRead(cpu, port & 0x3f);
	}
	else {
		z180_busTick(cpu, 4u + ((cpu->dcntl >> 4) & 3));
		data = cpu->bus.in(cpu->bus.ctx, port);
	}
	z180_watch(cpu, z180_in, port, port, data);

	return data;
}

void z180_busOut(struct z180 *cpu, uint16_t port, uint8_t data)
{
	if (z180_isInternal(cpu, port)) {
		z180_busTick(cpu, 3);
		if (cpu->icr & 0xc0) {
			cpu->bus.out(cpu->bus.ctx, port, data); /* appears also on the bus */
		}
		z180_writeRegister(cpu, port & 0x3f, data);
	}
	else {
		z180_busTick(cpu, 4u + ((cpu->dcntl >> 4) & 3));
		cpu->bus.out(cpu->bus.ctx, port, data);
	}
	z180_watch(cpu, z180_out, port, port, data);
}

/* ---------- Machine cycles of the CPU ---------- */

static uint8_t fetch(struct z180 *cpu)
{
	uint32_t addr = z180_translate(cpu, cpu->pc);
	uint8_t data;

	z180_busTick(cpu, cpu->memCycles);
	data = cpu->bus.read(cpu->bus.ctx, addr);
	++cpu->pc;
	cpu->refresh = (cpu->refresh & 0x80) | ((cpu->refresh + 1) & 0x7f);
	if ((cpu->omcr & OMCR_M1E) || cpu->m1Temporary) {
		cpu->m1 = true;
		cpu->m1Temporary = false;
	}
	z180_endCycle(cpu);

	return data;
}

/* Part of the instruction other than the opcode */
static uint8_t operand(struct z180 *cpu)
{
	uint32_t addr = z180_translate(cpu, cpu->pc);
	uint8_t data;

	z180_busTick(cpu, cpu->memCycles);
	data = cpu->bus.read(cpu->bus.ctx, addr);
	++cpu->pc;
	z180_endCycle(cpu);

	return data;
}

static uint16_t operand16(struct z180 *cpu)
{
	uint8_t low = operand(cpu);

	return (uint16_t)(operand(cpu) << 8 | low);
}

static uint8_t load(struct z180 *cpu, uint16_t addr)
{
	uint8_t data = z180_busRead(cpu, addr, z180_translate(cpu, addr));

	z180_endCycle(cpu);

	return data;
}

static void store(struct z180 *cpu, uint16_t addr, uint8_t data)
{
	z180_busWrite(cpu, addr, z180_translate(cpu, addr), data);
	z180_endCycle(cpu);
}

static uint8_t input(struct z180 *cpu, uint16_t port)
{
	uint8_t data = z180_busIn(cpu, port);

	z180_endCycle(cpu);

	return data;
}

static void output(struct z180 *cpu, uint16_t port, uint8_t data)
{
	z180_busOut(cpu, port, data);
	z180_endCycle(cpu);
}

/* Internal operation, the bus is free */
static void idle(struct z180 *cpu, unsigned cycles)
{
	z180_tick(cpu, cycles);
}

static uint16_t load16(struct z180 *cpu, uint16_t addr)
{
	uint8_t low = load(cpu, addr);

	return (uint16_t)(load(cpu, (uint16_t)(addr + 1)) << 8 | low);
}

static void store16(struct z180 *cpu, uint16_t addr, uint16_t data)
{
	store(cpu, addr, (uint8_t)data);
	store(cpu, (uint16_t)(addr + 1), (uint8_t)(data >> 8));
}

static void push(struct z180 *cpu, uint16_t data)
{
	store(cpu, --cpu->sp, (uint8_t)(data >> 8));
	store(cpu, --cpu->sp, (uint8_t)data);
}

static uint16_t pop(struct z180 *cpu)
{
	uint16_t data = load(cpu, cpu->sp++);

	return (uint16_t)(data | load(cpu, cpu->sp++) << 8);
}

/* ---------- Registers ---------- */

static void setPair(struct z180 *cpu, unsigned high, uint16_t data)
{
	cpu->r[high] = (uint8_t)(data >> 8);
	cpu->r[high + 1] = (uint8_t)data;
}

static void setAf(struct z180 *cpu, uint16_t data)
{
	A = (uint8_t)(data >> 8);
	F = (uint8_t)data;
}

/* BC, DE, HL or IX or IY, SP. Prefix is NULL without DD or FD. */
static uint16_t getWw(struct z180 *cpu, unsigned ww, const uint16_t *index)
{
	if (ww == 3) {
		return cpu->sp;
	}
	if (ww == 2 && index != NULL) {
		return *index;
	}

	return (uint16_t)(cpu->r[2 * ww] << 8 | cpu->r[2 * ww + 1]);
}

static void setWw(struct z180 *cpu, unsigned ww, uint16_t *index, uint16_t data)
{
	if (ww == 3) {
		cpu->sp = data;
	}
	else if (ww == 2 && index != NULL) {
		*index = data;
	}
	else {
		setPair(cpu, 2 * ww, data);
	}
}

/* Address of the operand (HL) or (IX+d) */
static uint16_t address(struct z180 *cpu, const uint16_t *index)
{
	if (index == NULL) {
		return HL;
	}

	return (uint16_t)(*index + (int8_t)operand(cpu));
}

/* ---------- Arithmetic ---------- */

static uint8_t inc8(struct z180 *cpu, uint8_t value)
{
	uint8_t result = value + 1;

	F = (uint8_t)((F & CF) | flagsSz[result] | ((result == 0x80) ? PF : 0) | (((result & 0xf) == 0) ? HF : 0));

	return result;
}

static uint8_t dec8(struct z180 *cpu, uint8_t value)
{
	uint8_t result = value - 1;

	F = (uint8_t)((F & CF) | NF | flagsSz[result] | ((result == 0x7f) ? PF : 0) |
		(((result & 0xf) == 0xf) ? HF : 0));

	return result;
}

static void add8(struct z180 *cpu, uint8_t value, unsigned carry)
{
	unsigned result = A + value + carry;

	F = (uint8_t)(flagsSz[result & 0xff] | ((result >> 8) & CF) | ((A ^ value ^ result) & HF) |
		((((A ^ result) & (value ^ result)) >> 5) & PF));
	A = (uint8_t)result;
}

static uint8_t sub8(struct z180 *cpu, uint8_t value, unsigned carry)
{
	unsigned result = A - value - carry;

	F = (uint8_t)(NF | flagsSz[result & 0xff] | ((result >> 8) & CF) | ((A ^ value ^ result) & HF) |
		((((A ^ value) & (A ^ result)) >> 5) & PF));

	return (uint8_t)result;
}

static void alu(struct z180 *cpu, unsigned op, uint8_t value)
{
	switch (op) {
		case 0:
			add8(cpu, value, 0);
			break;
		case 1:
			add8(cpu, value, F & CF);
			break;
		case 2:
			A = sub8(cpu, value, 0);
			break;
		case 3:
			A = sub8(cpu, value, F & CF);
			break;
		case 4:
			A &= value;
			F = flagsSzp[A] | HF;
			break;
		case 5:
			A ^= value;
			F = flagsSzp[A];
			break;
		case 6:
			A |= value;
			F = flagsSzp[A];
			break;
		default:
			sub8(cpu, value, 0);
			F = (uint8_t)((F & ~UF) | (value & UF));
			break;
	}
}

static uint16_t add16(struct z180 *cpu, uint16_t a, uint16_t b)
{
	uint32_t result = (uint32_t)a + b;

	F = (uint8_t)((F & (SF | ZF | PF)) | ((result >> 8) & UF) | (((a ^ b ^ result) >> 8) & HF) |
		((result >> 16) & CF));

	return (uint16_t)result;
}

static void adc16(struct z180 *cpu, uint16_t value)
{
	uint16_t hl = HL;
	uint32_t result = (uint32_t)hl + value + (F & CF);

	F = (uint8_t)(((result >> 8) & (SF | UF)) | (((result & 0xffff) == 0) ? ZF : 0) |
		(((hl ^ value ^ result) >> 8) & HF) | ((result >> 16) & CF) |
		((((hl ^ result) & (value ^ result)) >> 13) & PF));
	setPair(cpu, z180_H, (uint16_t)result);
}

static void sbc16(struct z180 *cpu, uint16_t value)
{
	uint16_t hl = HL;
	uint32_t result = (uint32_t)hl - value - (F & CF);

	F = (uint8_t)(NF | ((result >> 8) & (SF | UF)) | (((result & 0xffff) == 0) ? ZF : 0) |
		(((hl ^ value ^ result) >> 8) & HF) | ((result >> 16) & CF) |
		((((hl ^ value) & (hl ^ result)) >> 13) & PF));
	setPair(cpu, z180_H, (uint16_t)result);
}

static void daa(struct z180 *cpu)
{
	uint8_t correction = 0, carry = F & CF, old = A;

	if ((F & HF) || (A & 0xf) > 9) {
		correction |= 0x06;
	}
	if (carry || A > 0x99) {
		correction |= 0x60;
		carry = CF;
	}
	A = (F & NF) ? A - correction : A + correction;
	F = (uint8_t)((F & NF) | carry | flagsSzp[A] | ((A ^ old) & HF));
}

/* RLC, RRC, RL, RR, SLA, SRA, SRL */
static uint8_t shift(struct z180 *cpu, unsigned op, uint8_t value)
{
	uint8_t result, carry;

	switch (op) {
		case 0:
			result = (uint8_t)(value << 1 | value >> 7);
			carry = value >> 7;
			break;
		case 1:
			result = (uint8_t)(value >> 1 | value << 7);
			carry = value & 1;
			break;
		case 2:
			result = (uint8_t)(value << 1 | (F & CF));
			carry = value >> 7;
			break;
		case 3:
			result = (uint8_t)(value >> 1 | (F & CF) << 7);
			carry = value & 1;
			break;
		case 4:
			result = (uint8_t)(value << 1);
			carry = value >> 7;
			break;
		case 5:
			result = (uint8_t)(value >> 1 | (value & 0x80));
			carry = value & 1;
			break;
		default:
			result = value >> 1;
			carry = value & 1;
			break;
	}
	F = flagsSzp[result] | carry;

	return result;
}

static void bit(struct z180 *cpu, unsigned n, uint8_t value)
{
	uint8_t result = (uint8_t)(value & (1u << n));

	F = (uint8_t)((F & CF) | HF | (value & UF) | (result & SF) | ((result == 0) ? (ZF | PF) : 0));
}

static void test(struct z180 *cpu, uint8_t value)
{
	F = flagsSzp[value] | HF;
}

static bool condition(const struct z180 *cpu, unsigned cc)
{
	static const uint8_t flags[4] = { ZF, CF, PF, SF };

	return ((F & flags[cc >> 1]) != 0) == ((cc & 1) != 0);
}

/* ---------- Instructions ---------- */

/* Undefined opcode, pc points after its last byte */
static void trap(struct z180 *cpu, bool third)
{
	cpu->itc = (uint8_t)((cpu->itc & 0x07) | 0x80 | (third ? 0x40 : 0));
	++cpu->traps;
	idle(cpu, 5);
	push(cpu, (uint16_t)(cpu->pc - (third ? 2 : 1)));
	cpu->pc = 0;
}

static void executeCb(struct z180 *cpu, const uint16_t *index)
{
	uint16_t addr = 0;
	uint8_t op, value;
	unsigned reg, n;
	bool memory;

	if (index != NULL) {
		addr = address(cpu, index);
	}
	op = fetch(cpu);
	reg = op & 7;
	n = (op >> 3) & 7;
	memory = reg == 6;

	if ((index != NULL && !memory) || (op >= 0x30 && op < 0x38)) {
		trap(cpu, index != NULL);
		return;
	}

	if (memory) {
		if (index == NULL) {
			addr = HL;
		}
		value = load(cpu, addr);
	}
	else {
		value = cpu->r[reg];
	}

	switch (op >> 6) {
		case 0:
			value = shift(cpu, (n == 7) ? 6 : n, value);
			break;
		case 1:
			bit(cpu, n, value);
			return;
		case 2:
			value &= (uint8_t)~(1u << n);
			break;
		default:
			value |= (uint8_t)(1u << n);
			break;
	}

	idle(cpu, 1);
	if (memory) {
		store(cpu, addr, value);
	}
	else {
		cpu->r[reg] = value;
	}
}

/* LDI, CPI, INI, OUTI and their variants */
static void executeBlock(struct z180 *cpu, uint8_t op)
{
	int step = (op & 0x08) ? -1 : 1;
	bool repeat = (op & 0x10) != 0;
	uint16_t hl = HL;
	uint8_t data;

	switch (op & 3) {
		case 0:
			data = load(cpu, hl);
			store(cpu, DE, data);
			setPair(cpu, z180_D, (uint16_t)(DE + step));
			setPair(cpu, z180_B, (uint16_t)(BC - 1));
			F = (uint8_t)((F & (SF | ZF | CF)) | ((BC != 0) ? PF : 0));
			repeat = repeat && BC != 0;
			break;

		case 1: {
			uint8_t carry = F & CF;

			data = load(cpu, hl);
			idle(cpu, 3);
			setPair(cpu, z180_B, (uint16_t)(BC - 1));
			sub8(cpu, data, 0);
			F = (uint8_t)((F & ~(CF | PF)) | carry | ((BC != 0) ? PF : 0));
			repeat = repeat && BC != 0 && !(F & ZF);
			break;
		}

		case 2:
			data = input(cpu, BC);
			store(cpu, hl, data);
			--B;
			F = (uint8_t)((F & CF) | flagsSz[B] | ((data & 0x80) ? NF : 0));
			repeat = repeat && B != 0;
			break;

		default:
			data = load(cpu, hl);
			--B;
			output(cpu, BC, data);
			F = (uint8_t)((F & CF) | flagsSz[B] | ((data & 0x80) ? NF : 0));
			repeat = repeat && B != 0;
			break;
	}

	setPair(cpu, z180_H, (uint16_t)(hl + step));
	if (repeat) {
		idle(cpu, 2);
		cpu->pc -= 2;
	}
}

/* OTIM, OTDM, OTIMR, OTDMR */
static void executeOtim(struct z180 *cpu, uint8_t op)
{
	int step = (op & 0x08) ? -1 : 1;
	uint8_t data, old = B;

	idle(cpu, 1);
	data = load(cpu, HL);
	output(cpu, C, data);
	idle(cpu, 1);
	setPair(cpu, z180_H, (uint16_t)(HL + step));
	C = (uint8_t)(C + step);
	--B;

	if (op & 0x10) {
		F = (uint8_t)((data & 0x80) ? NF : 0);
		if (B != 0) {
			/* Documented flags are for the end, which is the only moment they can be seen */
			idle(cpu, 2);
			cpu->pc -= 2;
			return;
		}
		F |= ZF | PF;
	}
	else {
		F = (uint8_t)(flagsSzp[B] | ((data & 0x80) ? NF : 0) | ((old == 0) ? CF : 0) |
			(((old & 0xf) == 0) ? HF : 0));
	}
}

static void executeEd(struct z180 *cpu)
{
	uint8_t op = fetch(cpu);
	unsigned reg = (op >> 3) & 7, ww = (op >> 4) & 3;
	uint8_t data;

	if (op < 0x40) {
		switch (op & 7) {
			case 0: /* IN0 g,(m), with g = 6 only flags */
				data = input(cpu, operand(cpu));
				F = (uint8_t)((F & CF) | flagsSzp[data]);
				if (reg != 6) {
					cpu->r[reg] = data;
				}
				return;
			case 1: /* OUT0 (m),g */
				if (reg == 6) {
					break;
				}
				data = operand(cpu);
				idle(cpu, 1);
				output(cpu, data, cpu->r[reg]);
				return;
			case 4: /* TST g */
				data = (reg == 6) ? load(cpu, HL) : cpu->r[reg];
				idle(cpu, 1);
				test(cpu, A & data);
				return;
			default:
				break;
		}
		trap(cpu, false);
		return;
	}

	if (op >= 0xa0 && op < 0xc0 && (op & 7) < 4) {
		executeBlock(cpu, op);
		return;
	}

	switch (op) {
		case 0x40: case 0x48: case 0x50: case 0x58: case 0x60: case 0x68: case 0x70: case 0x78:
			data = input(cpu, BC);
			F = (uint8_t)((F & CF) | flagsSzp[data]);
			if (reg != 6) {
				cpu->r[reg] = data;
			}
			break;
		case 0x41: case 0x49: case 0x51: case 0x59: case 0x61: case 0x69: case 0x79:
			idle(cpu, 1);
			output(cpu, BC, cpu->r[reg]);
			break;
		case 0x42: case 0x52: case 0x62: case 0x72:
			idle(cpu, 4);
			sbc16(cpu, getWw(cpu, ww, NULL));
			break;
		case 0x4a: case 0x5a: case 0x6a: case 0x7a:
			idle(cpu, 4);
			adc16(cpu, getWw(cpu, ww, NULL));
			break;
		case 0x43: case 0x53: case 0x63: case 0x73: {
			uint16_t addr = operand16(cpu);

			idle(cpu, 1);
			store16(cpu, addr, getWw(cpu, ww, NULL));
			break;
		}
		case 0x4b: case 0x5b: case 0x6b: case 0x7b:
			setWw(cpu, ww, NULL, load16(cpu, operand16(cpu)));
			break;
		case 0x44: /* NEG */
			data = A;
			A = 0;
			A = sub8(cpu, data, 0);
			break;
		case 0x45: /* RETN */
			cpu->pc = pop(cpu);
			cpu->ief1 = cpu->ief2;
			break;
		case 0x4d: /* RETI. Its opcode is fetched twice, for peripherals of Z80. */
			idle(cpu, 3);
			z180_busTick(cpu, cpu->memCycles);
			z180_endCycle(cpu);
			z180_busTick(cpu, cpu->memCycles);
			z180_endCycle(cpu);
			cpu->m1 = true;
			if (cpu->bus.reti != NULL) {
				cpu->bus.reti(cpu->bus.ctx);
			}
			idle(cpu, 1);
			cpu->pc = pop(cpu);
			break;
		case 0x46:
			cpu->im = 0;
			break;
		case 0x56:
			cpu->im = 1;
			break;
		case 0x5e:
			cpu->im = 2;
			break;
		case 0x47:
			cpu->i = A;
			break;
		case 0x4f:
			cpu->refresh = A;
			break;
		case 0x57:
		case 0x5f:
			A = (op == 0x57) ? cpu->i : cpu->refresh;
			F = (uint8_t)((F & CF) | flagsSz[A] | (cpu->ief2 ? PF : 0));
			break;
		case 0x4c: case 0x5c: case 0x6c: case 0x7c: { /* MLT ww */
			uint16_t value = getWw(cpu, ww, NULL);

			idle(cpu, 11);
			setWw(cpu, ww, NULL, (uint16_t)((value >> 8) * (value & 0xff)));
			break;
		}
		case 0x64: /* TST m */
			test(cpu, A & operand(cpu));
			break;
		case 0x74: /* TSTIO m */
			data = operand(cpu);
			test(cpu, data & input(cpu, C));
			break;
		case 0x67: /* RRD */
			data = load(cpu, HL);
			idle(cpu, 4);
			store(cpu, HL, (uint8_t)(A << 4 | data >> 4));
			A = (A & 0xf0) | (data & 0x0f);
			F = (F & CF) | flagsSzp[A];
			break;
		case 0x6f: /* RLD */
			data = load(cpu, HL);
			idle(cpu, 4);
			store(cpu, HL, (uint8_t)(data << 4 | (A & 0x0f)));
			A = (A & 0xf0) | data >> 4;
			F = (F & CF) | flagsSzp[A];
			break;
		case 0x76: /* SLP */
			idle(cpu, 2);
			cpu->sleeping = true;
			break;
		case 0x83: case 0x8b: case 0x93: case 0x9b:
			executeOtim(cpu, op);
			break;
		default:
			trap(cpu, false);
			break;
	}
}

/* Is it an instruction with IX or IY */
static bool isIndexed(uint8_t op)
{
	switch (op) {
		case 0x09: case 0x19: case 0x29: case 0x39:
		case 0x21: case 0x22: case 0x23: case 0x2a: case 0x2b:
		case 0x34: case 0x35: case 0x36: case 0x76:
		case 0xcb: case 0xe1: case 0xe3: case 0xe5: case 0xe9: case 0xf9:
			return op != 0x76;
		default:
			/* LD g,(IX+d), LD (IX+d),g and operations on A and (IX+d) */
			return (op >= 0x40 && op < 0xc0) &&
				((op & 7) == 6 || (op >= 0x70 && op < 0x78));
	}
}

static void executeLd(struct z180 *cpu, uint8_t op, const uint16_t *index)
{
	unsigned dst = (op >> 3) & 7, src = op & 7;
	uint16_t addr;

	if (src == 6) {
		addr = address(cpu, index);
		if (index != NULL) {
			idle(cpu, 2);
		}
		cpu->r[dst] = load(cpu, addr);
	}
	else if (dst == 6) {
		addr = address(cpu, index);
		idle(cpu, (index != NULL) ? 3 : 1);
		store(cpu, addr, cpu->r[src]);
	}
	else {
		idle(cpu, 1);
		cpu->r[dst] = cpu->r[src];
	}
}

static void executeAlu(struct z180 *cpu, uint8_t op, const uint16_t *index)
{
	unsigned src = op & 7;
	uint8_t value;

	if (src == 6) {
		uint16_t addr = address(cpu, index);

		if (index != NULL) {
			idle(cpu, 2);
		}
		value = load(cpu, addr);
	}
	else {
		idle(cpu, 1);
		value = cpu->r[src];
	}
	alu(cpu, (op >> 3) & 7, value);
}

/* 0x00 - 0x3f */
static void executeLow(struct z180 *cpu, uint8_t op, uint16_t *index)
{
	unsigned reg = (op >> 3) & 7, ww = (op >> 4) & 3;
	uint16_t addr;
	uint8_t data;

	switch (op) {
		case 0x00: /* NOP */
			break;
		case 0x08: { /* EX AF,AF' */
			uint8_t a = A, f = F;

			idle(cpu, 1);
			A = cpu->alt[z180_A];
			F = cpu->alt[z180_F];
			cpu->alt[z180_A] = a;
			cpu->alt[z180_F] = f;
			break;
		}
		case 0x10: /* DJNZ */
			idle(cpu, 1);
			data = operand(cpu);
			if (--B != 0) {
				idle(cpu, 2);
				cpu->pc = (uint16_t)(cpu->pc + (int8_t)data);
			}
			break;
		case 0x18: case 0x20: case 0x28: case 0x30: case 0x38: /* JR */
			data = operand(cpu);
			if (op == 0x18 || condition(cpu, reg - 4)) {
				idle(cpu, 2);
				cpu->pc = (uint16_t)(cpu->pc + (int8_t)data);
			}
			break;

		case 0x01: case 0x11: case 0x21: case 0x31: /* LD ww,mn */
			setWw(cpu, ww, index, operand16(cpu));
			break;
		case 0x09: case 0x19: case 0x29: case 0x39: /* ADD HL,ww */
			idle(cpu, 4);
			setWw(cpu, 2, index, add16(cpu, getWw(cpu, 2, index), getWw(cpu, ww, index)));
			break;

		case 0x02: case 0x12: /* LD (BC),A */
			idle(cpu, 1);
			store(cpu, getWw(cpu, ww, NULL), A);
			break;
		case 0x0a: case 0x1a: /* LD A,(BC) */
			A = load(cpu, getWw(cpu, ww, NULL));
			break;
		case 0x22: /* LD (mn),HL */
			addr = operand16(cpu);
			idle(cpu, 1);
			store16(cpu, addr, getWw(cpu, 2, index));
			break;
		case 0x2a: /* LD HL,(mn) */
			setWw(cpu, 2, index, load16(cpu, operand16(cpu)));
			break;
		case 0x32: /* LD (mn),A */
			addr = operand16(cpu);
			idle(cpu, 1);
			store(cpu, addr, A);
			break;
		case 0x3a: /* LD A,(mn) */
			A = load(cpu, operand16(cpu));
			break;

		case 0x03: case 0x13: case 0x23: case 0x33: /* INC ww */
			idle(cpu, 1);
			setWw(cpu, ww, index, (uint16_t)(getWw(cpu, ww, index) + 1));
			break;
		case 0x0b: case 0x1b: case 0x2b: case 0x3b: /* DEC ww */
			idle(cpu, 1);
			setWw(cpu, ww, index, (uint16_t)(getWw(cpu, ww, index) - 1));
			break;

		case 0x34: case 0x35: /* INC (HL), DEC (HL) */
			addr = address(cpu, index);
			if (index != NULL) {
				idle(cpu, 2);
			}
			data = load(cpu, addr);
			idle(cpu, 1);
			store(cpu, addr, (op == 0x34) ? inc8(cpu, data) : dec8(cpu, data));
			break;
		case 0x36: /* LD (HL),m */
			addr = address(cpu, index);
			store(cpu, addr, operand(cpu));
			break;

		case 0x07: case 0x0f: case 0x17: case 0x1f: { /* RLCA, RRCA, RLA, RRA */
			uint8_t flags = F & (SF | ZF | PF);

			A = shift(cpu, reg, A);
			F = (uint8_t)(flags | (A & UF) | (F & CF));
			break;
		}
		case 0x27:
			idle(cpu, 1);
			daa(cpu);
			break;
		case 0x2f: /* CPL */
			A = (uint8_t)~A;
			F = (uint8_t)((F & ~UF) | (A & UF) | HF | NF);
			break;
		case 0x37: /* SCF */
			F = (uint8_t)((F & (SF | ZF | PF)) | (A & UF) | CF);
			break;
		case 0x3f: /* CCF */
			F = (uint8_t)((F & (SF | ZF | PF)) | (A & UF) | ((F & CF) ? HF : CF));
			break;

		default:
			if ((op & 7) == 4) {
				idle(cpu, 1);
				cpu->r[reg] = inc8(cpu, cpu->r[reg]);
			}
			else if ((op & 7) == 5) {
				idle(cpu, 1);
				cpu->r[reg] = dec8(cpu, cpu->r[reg]);
			}
			else { /* LD g,m */
				cpu->r[reg] = operand(cpu);
			}
			break;
	}
}

static void execute(struct z180 *cpu, uint8_t op, uint16_t *index);

/* 0xc0 - 0xff */
static void executeHigh(struct z180 *cpu, uint8_t op, uint16_t *index)
{
	unsigned cc = (op >> 3) & 7, ww = (op >> 4) & 3;
	uint16_t data;

	switch (op) {
		case 0xc0: case 0xc8: case 0xd0: case 0xd8: case 0xe0: case 0xe8: case 0xf0: case 0xf8:
			if (condition(cpu, cc)) {
				idle(cpu, 1);
				cpu->pc = pop(cpu);
			}
			else {
				idle(cpu, 2);
			}
			break;
		case 0xc9:
			cpu->pc = pop(cpu);
			break;

		case 0xc1: case 0xd1: case 0xe1:
			setWw(cpu, ww, index, pop(cpu));
			break;
		case 0xf1:
			setAf(cpu, pop(cpu));
			break;
		case 0xc5: case 0xd5: case 0xe5:
			idle(cpu, 2);
			push(cpu, getWw(cpu, ww, index));
			break;
		case 0xf5:
			idle(cpu, 2);
			push(cpu, z180_af(cpu));
			break;

		case 0xc2: case 0xca: case 0xd2: case 0xda: case 0xe2: case 0xea: case 0xf2: case 0xfa:
			if (condition(cpu, cc)) {
				cpu->pc = operand16(cpu);
			}
			else {
				operand(cpu); /* the second byte is skipped without reading */
				++cpu->pc;
			}
			break;
		case 0xc3:
			cpu->pc = operand16(cpu);
			break;
		case 0xc4: case 0xcc: case 0xd4: case 0xdc: case 0xe4: case 0xec: case 0xf4: case 0xfc:
			if (!condition(cpu, cc)) {
				operand(cpu);
				++cpu->pc;
				break;
			}
			/* Fall through */
		case 0xcd:
			data = operand16(cpu);
			idle(cpu, 1);
			push(cpu, cpu->pc);
			cpu->pc = data;
			break;
		case 0xc7: case 0xcf: case 0xd7: case 0xdf: case 0xe7: case 0xef: case 0xf7: case 0xff:
			idle(cpu, 2);
			push(cpu, cpu->pc);
			cpu->pc = op & 0x38;
			break;

		case 0xc6: case 0xce: case 0xd6: case 0xde: case 0xe6: case 0xee: case 0xf6: case 0xfe:
			alu(cpu, cc, operand(cpu));
			break;

		case 0xd3: /* OUT (m),A */
			data = operand(cpu);
			idle(cpu, 1);
			output(cpu, (uint16_t)(A << 8 | data), A);
			break;
		case 0xdb: /* IN A,(m) */
			data = operand(cpu);
			A = input(cpu, (uint16_t)(A << 8 | data));
			break;

		case 0xd9: /* EXX */
			for (unsigned i = z180_B; i <= z180_L; ++i) {
				uint8_t tmp = cpu->r[i];

				cpu->r[i] = cpu->alt[i];
				cpu->alt[i] = tmp;
			}
			break;
		case 0xeb: /* EX DE,HL */
			data = DE;
			setPair(cpu, z180_D, HL);
			setPair(cpu, z180_H, data);
			break;
		case 0xe3: /* EX (SP),HL */
			data = load16(cpu, cpu->sp);
			idle(cpu, 1);
			store(cpu, (uint16_t)(cpu->sp + 1), (uint8_t)(getWw(cpu, 2, index) >> 8));
			store(cpu, cpu->sp, (uint8_t)getWw(cpu, 2, index));
			setWw(cpu, 2, index, data);
			break;
		case 0xe9: /* JP (HL) */
			cpu->pc = getWw(cpu, 2, index);
			break;
		case 0xf9: /* LD SP,HL */
			idle(cpu, 1);
			cpu->sp = getWw(cpu, 2, index);
			break;

		case 0xf3:
			cpu->ief1 = false;
			cpu->ief2 = false;
			cpu->inhibit = true;
			break;
		case 0xfb:
			cpu->ief1 = true;
			cpu->ief2 = true;
			cpu->inhibit = true;
			break;

		case 0xcb:
			executeCb(cpu, index);
			break;
		case 0xed:
			executeEd(cpu);
			break;
		default: /* 0xdd, 0xfd */
			index = (op == 0xdd) ? &cpu->ix : &cpu->iy;
			op = fetch(cpu);
			if (isIndexed(op)) {
				execute(cpu, op, index);
			}
			else {
				trap(cpu, false);
			}
			break;
	}
}

static void execute(struct z180 *cpu, uint8_t op, uint16_t *index)
{
	if (op < 0x40) {
		executeLow(cpu, op, index);
	}
	else if (op >= 0xc0) {
		executeHigh(cpu, op, index);
	}
	else if (op == 0x76) {
		cpu->halted = true;
	}
	else if (op < 0x80) {
		executeLd(cpu, op, index);
	}
	else {
		executeAlu(cpu, op, index);
	}
}

/* ---------- Interrupts ---------- */

static void z180_vector(struct z180 *cpu, uint8_t low)
{
	uint16_t addr = (uint16_t)(cpu->i << 8 | low);

	idle(cpu, 1);
	push(cpu, cpu->pc);
	cpu->pc = load16(cpu, addr);
}

static void z180_interrupt(struct z180 *cpu, enum z180_irq irq)
{
	static const uint8_t int0Waits[4] = { 2, 4, 5, 6 };
	uint8_t data;

	cpu->accepted = irq;
	cpu->halted = false;
	cpu->sleeping = false;

	if (irq == z180_irqNmi) {
		cpu->nmi = false; /* it's edge triggered */
		cpu->ief2 = cpu->ief1;
		cpu->ief1 = false;
		cpu->dstat &= (uint8_t)~0x01;
		cpu->dmaOn = false;
		idle(cpu, 5);
		push(cpu, cpu->pc);
		cpu->pc = 0x0066;
		return;
	}

	cpu->ief1 = false;
	cpu->ief2 = false;

	if (irq != z180_irqInt0) {
		idle(cpu, 5);
		z180_vector(cpu, (uint8_t)(cpu->il | (irq - z180_irqInt1) * 2));
		return;
	}

	idle(cpu, 3u + int0Waits[(cpu->dcntl >> 4) & 3]);
	cpu->m1 = true;
	data = (cpu->bus.intAck != NULL) ? cpu->bus.intAck(cpu->bus.ctx) : 0xff;
	z180_endCycle(cpu);
	switch (cpu->im) {
		case 0:
			execute(cpu, data, NULL);
			break;
		case 1:
			push(cpu, cpu->pc);
			cpu->pc = 0x0038;
			break;
		default:
			z180_vector(cpu, data);
			break;
	}
}

void z180_step(struct z180 *cpu)
{
	if (cpu->inhibit) {
		cpu->inhibit = false;
	}
	else {
		enum z180_irq irq = z180_pending(cpu);

		if (irq != z180_irqNone) {
			if (irq == z180_irqNmi || cpu->ief1) {
				z180_interrupt(cpu, irq);
				return;
			}
			cpu->sleeping = false;
		}
	}

	if (cpu->sleeping) {
		/* Neither DMA nor refresh works */
		z180_tick(cpu, 4);
	}
	else if (cpu->halted) {
		/* Fetches the next opcode again and again */
		z180_busTick(cpu, cpu->memCycles);
		z180_endCycle(cpu);
	}
	else {
		execute(cpu, fetch(cpu), NULL);
	}
}
