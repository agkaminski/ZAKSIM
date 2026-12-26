/* ZAKSIM - tests of the CPU core and its on-chip peripherals */

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#include "test.h"
#include "z180.h"

static struct z180 cpu;
static uint8_t mem[0x100000];
static uint8_t ports[256];
static uint16_t lastPort;
static uint8_t vector;
static unsigned retis;
static const uint8_t *rxData;
static unsigned rxCount;
static uint8_t txData[16];
static uint64_t txTime[16];
static unsigned txCount;

static uint8_t busRead(void *ctx, uint32_t addr)
{
	(void)ctx;
	return mem[addr];
}

static void busWrite(void *ctx, uint32_t addr, uint8_t data)
{
	(void)ctx;
	mem[addr] = data;
}

static uint8_t busIn(void *ctx, uint16_t port)
{
	(void)ctx;
	lastPort = port;
	return ports[port & 0xff];
}

static void busOut(void *ctx, uint16_t port, uint8_t data)
{
	(void)ctx;
	lastPort = port;
	ports[port & 0xff] = data;
}

static uint8_t busAck(void *ctx)
{
	(void)ctx;
	return vector;
}

static void busReti(void *ctx)
{
	(void)ctx;
	++retis;
}

static bool busRx(void *ctx, unsigned channel, uint8_t *byte)
{
	(void)ctx;
	if (channel != 0 || rxCount == 0) {
		return false;
	}
	*byte = *rxData++;
	--rxCount;
	return true;
}

static void busTx(void *ctx, unsigned channel, uint8_t byte)
{
	(void)ctx;
	(void)channel;
	txTime[txCount] = cpu.cycles;
	txData[txCount++] = byte;
}

/* Start with the given code at 0x1000, without wait states and refresh */
static void setUp(const char *code)
{
	const struct z180_bus bus = {
		.read = busRead, .write = busWrite, .in = busIn, .out = busOut,
		.intAck = busAck, .reti = busReti, .rx = busRx, .tx = busTx
	};
	uint16_t addr = 0x1000;

	memset(mem, 0, sizeof(mem));
	memset(ports, 0, sizeof(ports));
	txCount = 0;
	rxCount = 0;
	retis = 0;
	z180_init(&cpu, &bus);
	z180_writeRegister(&cpu, z180_DCNTL, 0);
	z180_writeRegister(&cpu, z180_RCR, 0);
	cpu.pc = 0x1000;
	cpu.sp = 0x8000;
	while (*code != '\0') {
		char *end;

		mem[addr++] = (uint8_t)strtoul(code, &end, 16);
		code = (*end == ' ') ? end + 1 : end;
	}
}

static void steps(unsigned count)
{
	while (count-- != 0) {
		z180_step(&cpu);
	}
}

static void setPairs(uint16_t bc, uint16_t de, uint16_t hl)
{
	cpu.r[z180_B] = (uint8_t)(bc >> 8);
	cpu.r[z180_C] = (uint8_t)bc;
	cpu.r[z180_D] = (uint8_t)(de >> 8);
	cpu.r[z180_E] = (uint8_t)de;
	cpu.r[z180_H] = (uint8_t)(hl >> 8);
	cpu.r[z180_L] = (uint8_t)hl;
}

/* Numbers of states from the user manual, tables 38-50 */
static void test_timing(void)
{
	static const struct {
		const char *code;
		unsigned states;
		uint8_t f;
		uint16_t bc;
	} list[] = {
		{ "00", 3, 0, 0 }, { "41", 4, 0, 0 }, { "06 12", 6, 0, 0 }, { "46", 6, 0, 0 }, { "70", 7, 0, 0 },
		{ "36 12", 9, 0, 0 }, { "DD 46 01", 14, 0, 0 }, { "DD 70 01", 15, 0, 0 }, { "FD 36 01 02", 15, 0, 0 },
		{ "0A", 6, 0, 0x4000 }, { "02", 7, 0, 0x4000 }, { "3A 00 40", 12, 0, 0 }, { "32 00 40", 13, 0, 0 },
		{ "ED 57", 6, 0, 0 }, { "ED 47", 6, 0, 0 }, { "ED 4F", 6, 0, 0 },
		{ "01 34 12", 9, 0, 0 }, { "DD 21 34 12", 12, 0, 0 }, { "2A 00 40", 15, 0, 0 }, { "ED 4B 00 40", 18, 0, 0 },
		{ "DD 2A 00 40", 18, 0, 0 }, { "22 00 40", 16, 0, 0 }, { "ED 43 00 40", 19, 0, 0 },
		{ "FD 22 00 40", 19, 0, 0 }, { "F9", 4, 0, 0 }, { "DD F9", 7, 0, 0 },
		{ "C5", 11, 0, 0 }, { "DD E5", 14, 0, 0 }, { "C1", 9, 0, 0 }, { "F1", 9, 0, 0 }, { "DD E1", 12, 0, 0 },
		{ "08", 4, 0, 0 }, { "EB", 3, 0, 0 }, { "D9", 3, 0, 0 }, { "E3", 16, 0, 0 }, { "DD E3", 19, 0, 0 },
		{ "ED A0", 12, 0, 1 }, { "ED B0", 14, 0, 2 }, { "ED B0", 12, 0, 1 }, { "ED B8", 14, 0, 2 },
		{ "ED A1", 12, 0, 1 }, { "ED B1", 14, 0, 2 }, { "ED B1", 12, 0, 1 },
		{ "80", 4, 0, 0 }, { "86", 6, 0, 0 }, { "C6 01", 6, 0, 0 }, { "DD 86 01", 14, 0, 0 },
		{ "04", 4, 0, 0 }, { "34", 10, 0, 0 }, { "DD 34 01", 18, 0, 0 }, { "03", 4, 0, 0 }, { "DD 23", 7, 0, 0 },
		{ "09", 7, 0, 0 }, { "DD 09", 10, 0, 0 }, { "ED 4A", 10, 0, 0 }, { "ED 42", 10, 0, 0 }, { "ED 4C", 17, 0, 0 },
		{ "ED 44", 6, 0, 0 }, { "ED 04", 7, 0, 0 }, { "ED 34", 10, 0, 0 }, { "ED 64 01", 9, 0, 0 },
		{ "07", 3, 0, 0 }, { "CB 00", 7, 0, 0 }, { "CB 06", 13, 0, 0 }, { "DD CB 01 06", 19, 0, 0 },
		{ "ED 67", 16, 0, 0 }, { "CB 40", 6, 0, 0 }, { "CB 46", 9, 0, 0 }, { "DD CB 01 46", 15, 0, 0 },
		{ "CB C0", 7, 0, 0 }, { "CB 86", 13, 0, 0 }, { "FD CB 01 C6", 19, 0, 0 },
		{ "CD 00 20", 16, 0, 0 }, { "CC 00 20", 6, 0, 0 }, { "CC 00 20", 16, Z180_ZF, 0 },
		{ "10 10", 9, 0, 0x200 }, { "10 10", 7, 0, 0x100 }, { "C3 00 20", 9, 0, 0 }, { "CA 00 20", 6, 0, 0 },
		{ "CA 00 20", 9, Z180_ZF, 0 }, { "E9", 3, 0, 0 }, { "DD E9", 6, 0, 0 }, { "18 10", 8, 0, 0 },
		{ "28 10", 6, 0, 0 }, { "28 10", 8, Z180_ZF, 0 }, { "C9", 9, 0, 0 }, { "C8", 5, 0, 0 },
		{ "C8", 10, Z180_ZF, 0 }, { "ED 4D", 22, 0, 0 }, { "ED 45", 12, 0, 0 }, { "C7", 11, 0, 0 },
		{ "27", 4, 0, 0 }, { "2F", 3, 0, 0 }, { "37", 3, 0, 0 }, { "F3", 3, 0, 0 }, { "FB", 3, 0, 0 },
		{ "76", 3, 0, 0 }, { "ED 46", 6, 0, 0 }, { "ED 76", 8, 0, 0 },
		/* On-chip I/O, no wait states */
		{ "DB 38", 9, 0, 0 }, { "D3 38", 10, 0, 0 }, { "ED 78", 9, 0, 0x38 }, { "ED 79", 10, 0, 0x38 },
		{ "ED 38 38", 12, 0, 0 }, { "ED 39 38", 13, 0, 0 }, { "ED 74 01", 12, 0, 0x38 },
		{ "ED 83", 14, 0, 0x238 }, { "ED 93", 16, 0, 0x238 }, { "ED 93", 14, 0, 0x138 }, { "ED A2", 12, 0, 0x38 },
		/* External I/O has one more, always */
		{ "DB 80", 10, 0, 0 }, { "ED 39 80", 14, 0, 0 }, { "ED B2", 15, 0, 0x280 }, { "ED B3", 13, 0, 0x180 }
	};

	for (size_t i = 0; i < sizeof(list) / sizeof(list[0]); ++i) {
		uint64_t start;

		setUp(list[i].code);
		setPairs(list[i].bc, 0x5000, 0x4000);
		cpu.r[z180_F] = list[i].f;
		mem[0x4000] = 1; /* for CPIR */
		start = cpu.cycles;
		steps(1);
		if (cpu.cycles - start != list[i].states || cpu.traps != 0) {
			fprintf(stderr, "%s: %u states, expected %u\n", list[i].code, (unsigned)(cpu.cycles - start),
				list[i].states);
			test_failed = 1;
		}
	}

	/* Wait states: 2 for memory, 3 for I/O (4 with the constant one) */
	setUp("DB 80");
	z180_writeRegister(&cpu, z180_DCNTL, 0xb0);
	steps(1);
	CHECK_EQ(cpu.cycles, 5 + 5 + 7);

	/* Refresh: 3 cycles after every 10 */
	setUp("");
	z180_writeRegister(&cpu, z180_RCR, 0xc0);
	for (unsigned i = 0; i < 1000; ++i) {
		steps(1);
	}
	CHECK_EQ(cpu.cycles > 4200 && cpu.cycles < 4400, 1);
}

static void test_z180Instructions(void)
{
	setUp("ED 4C ED 4C ED 6C ED 7C"); /* MLT */
	setPairs(0xffff, 0, 0x1234);
	steps(1);
	CHECK_EQ(z180_bc(&cpu), 0xfe01);
	steps(2);
	CHECK_EQ(z180_hl(&cpu), 0x12 * 0x34);
	steps(1);
	CHECK_EQ(cpu.sp, 0);

	setUp("ED 38 80 ED 39 81 ED 30 80"); /* IN0, OUT0 with 0 on A8-A15 */
	cpu.r[z180_A] = 0x55;
	ports[0x80] = 0x80;
	steps(1);
	CHECK_EQ(cpu.r[z180_A], 0x80);
	CHECK_EQ(lastPort, 0x0080);
	CHECK_EQ(cpu.r[z180_F] & (Z180_SF | Z180_ZF), Z180_SF);
	steps(1);
	CHECK_EQ(ports[0x81], 0x80);
	ports[0x80] = 0;
	steps(1);
	CHECK_EQ(cpu.r[z180_A], 0x80);
	CHECK_EQ(cpu.r[z180_F] & Z180_ZF, Z180_ZF);

	setUp("DB 80 D3 80"); /* A on A8-A15 */
	cpu.r[z180_A] = 0x12;
	steps(1);
	CHECK_EQ(lastPort, 0x1280);
	steps(1);
	CHECK_EQ(lastPort, 0x0080);

	setUp("ED 64 0F ED 74 F0"); /* TST, TSTIO don't change the operand */
	cpu.r[z180_A] = 0xf0;
	cpu.r[z180_C] = 0x90;
	ports[0x90] = 0x80;
	steps(1);
	CHECK_EQ(cpu.r[z180_A], 0xf0);
	CHECK_EQ(cpu.r[z180_F] & 0xd7, Z180_ZF | Z180_HF | Z180_PF);
	steps(1);
	CHECK_EQ(cpu.r[z180_F] & 0xd7, Z180_SF | Z180_HF);

	setUp("ED 93"); /* OTIMR */
	setPairs(0x0380, 0, 0x4000);
	memcpy(mem + 0x4000, "\x11\x22\x33", 3);
	steps(3);
	CHECK_EQ(ports[0x80], 0x11);
	CHECK_EQ(ports[0x81], 0x22);
	CHECK_EQ(ports[0x82], 0x33);
	CHECK_EQ(z180_hl(&cpu), 0x4003);
	CHECK_EQ(z180_bc(&cpu), 0x0083);
	CHECK_EQ(cpu.pc, 0x1002);
	CHECK_EQ(cpu.r[z180_F] & 0xd7, Z180_ZF | Z180_PF);
	CHECK_EQ(lastPort, 0x0082);

	setUp("CB 00 CB 08 CB 10 CB 18 CB 20 CB 28 CB 38"); /* rotations and shifts */
	cpu.r[z180_B] = 0x81;
	steps(1);
	CHECK_EQ(cpu.r[z180_B], 0x03);
	CHECK_EQ(cpu.r[z180_F] & 1, 1);
	steps(1);
	CHECK_EQ(cpu.r[z180_B], 0x81);
	steps(1); /* RL with C = 1 */
	CHECK_EQ(cpu.r[z180_B], 0x03);
	steps(1); /* RR with C = 1 */
	CHECK_EQ(cpu.r[z180_B], 0x81);
	steps(1);
	CHECK_EQ(cpu.r[z180_B], 0x02);
	cpu.r[z180_B] = 0x82;
	steps(1);
	CHECK_EQ(cpu.r[z180_B], 0xc1);
	steps(1);
	CHECK_EQ(cpu.r[z180_B], 0x60);
	CHECK_EQ(cpu.r[z180_F] & 1, 1);
}

static void test_trap(void)
{
	static const struct {
		const char *code;
		uint16_t pushed;
		uint8_t itc;
	} list[] = {
		{ "DD 24", 0x1001, 0x80 }, { "ED 71", 0x1001, 0x80 }, { "ED 00 00", 0, 0 }, { "CB 30", 0x1001, 0x80 },
		{ "DD CB 05 00", 0x1002, 0xc0 }, { "FD CB 05 36", 0x1002, 0xc0 }, { "DD DD", 0x1001, 0x80 },
		{ "ED 80", 0x1001, 0x80 }, { "FD 76", 0x1001, 0x80 }, { "ED 31", 0x1001, 0x80 }
	};

	for (size_t i = 0; i < sizeof(list) / sizeof(list[0]); ++i) {
		setUp(list[i].code);
		steps(1);
		CHECK_EQ(cpu.traps, (list[i].itc != 0) ? 1 : 0);
		if (list[i].itc != 0) {
			CHECK_EQ(cpu.pc, 0);
			CHECK_EQ(mem[0x7ffe] | mem[0x7fff] << 8, list[i].pushed);
			CHECK_EQ(z180_peekRegister(&cpu, z180_ITC) & 0xc7, list[i].itc | 1);
		}
	}

	/* Software can only clear the flag */
	z180_writeRegister(&cpu, z180_ITC, 0x81);
	CHECK_EQ(z180_peekRegister(&cpu, z180_ITC) & 0x80, 0x80);
	z180_writeRegister(&cpu, z180_ITC, 0x01);
	CHECK_EQ(z180_peekRegister(&cpu, z180_ITC) & 0x80, 0);
	z180_writeRegister(&cpu, z180_ITC, 0x81);
	CHECK_EQ(z180_peekRegister(&cpu, z180_ITC) & 0x80, 0);
}

static void test_mmu(void)
{
	setUp("");
	CHECK_EQ(z180_translate(&cpu, 0xf123), 0x0f123);
	z180_writeRegister(&cpu, z180_CBAR, 0x86);
	z180_writeRegister(&cpu, z180_BBR, 0xfc);
	z180_writeRegister(&cpu, z180_CBR, 0xe0);
	CHECK_EQ(z180_translate(&cpu, 0x5fff), 0x05fff);
	CHECK_EQ(z180_translate(&cpu, 0x6000), 0x02000); /* over the end of 1 MB */
	CHECK_EQ(z180_translate(&cpu, 0x7fff), 0x03fff);
	CHECK_EQ(z180_translate(&cpu, 0x8000), 0xe8000);
	CHECK_EQ(z180_translate(&cpu, 0xffff), 0xeffff);

	/* CBAR written by the code changes the map at once */
	setUp("ED 39 3A 3E 77");
	cpu.r[z180_A] = 0x10;
	z180_writeRegister(&cpu, z180_CBR, 0x40);
	memcpy(mem + 0x41003, "\x3e\x99", 2);
	steps(2);
	CHECK_EQ(cpu.r[z180_A], 0x99);
}

static void test_interrupts(void)
{
	uint64_t start;

	/* Not after EI, then vectored */
	setUp("FB 00 00");
	cpu.i = 0x20;
	z180_writeRegister(&cpu, z180_IL, 0xe0);
	z180_writeRegister(&cpu, z180_ITC, 0x06);
	mem[0x20e2] = 0x00; /* INT2 */
	mem[0x20e3] = 0x30;
	cpu.int2 = true;
	steps(1);
	CHECK_EQ(cpu.pc, 0x1001);
	steps(1);
	CHECK_EQ(cpu.pc, 0x1002);
	start = cpu.cycles;
	steps(1);
	CHECK_EQ(cpu.pc, 0x3000);
	CHECK_EQ(cpu.cycles - start, 18);
	CHECK_EQ(cpu.ief1, 0);
	CHECK_EQ(mem[0x7ffe] | mem[0x7fff] << 8, 0x1002);

	/* Priorities */
	cpu.int1 = true;
	CHECK_EQ(z180_pending(&cpu), z180_irqInt1);
	cpu.int0 = true;
	CHECK_EQ(z180_pending(&cpu), z180_irqInt1); /* INT0 is masked in ITC */
	z180_writeRegister(&cpu, z180_ITC, 0x07);
	CHECK_EQ(z180_pending(&cpu), z180_irqInt0);
	cpu.nmi = true;
	CHECK_EQ(z180_pending(&cpu), z180_irqNmi);

	/* INT0: mode 1, 2 and 0 */
	setUp("FB ED 56 00");
	cpu.int0 = true;
	steps(2);
	start = cpu.cycles;
	steps(1);
	CHECK_EQ(cpu.pc, 0x0038);
	CHECK_EQ(cpu.cycles - start, 11);
	setUp("FB ED 5E 00");
	cpu.int0 = true;
	cpu.i = 0x20;
	vector = 0x44;
	mem[0x2045] = 0x31;
	steps(3);
	CHECK_EQ(cpu.pc, 0x3100);
	setUp("FB 00");
	cpu.int0 = true;
	vector = 0xd7; /* RST 10 */
	steps(3);
	CHECK_EQ(cpu.pc, 0x0010);
	CHECK_EQ(mem[0x7ffe] | mem[0x7fff] << 8, 0x1002);

	/* NMI saves IEF1, RETN restores it */
	setUp("FB 00");
	steps(2);
	cpu.nmi = true;
	mem[0x66] = 0xed;
	mem[0x67] = 0x45;
	steps(1);
	CHECK_EQ(cpu.pc, 0x0066);
	CHECK_EQ(cpu.ief1, 0);
	steps(1);
	CHECK_EQ(cpu.pc, 0x1002);
	CHECK_EQ(cpu.ief1, 1);

	/* HALT */
	setUp("FB 76 00");
	z180_writeRegister(&cpu, z180_ITC, 0x04);
	steps(20);
	CHECK_EQ(cpu.halted, 1);
	CHECK_EQ(cpu.pc, 0x1002);
	cpu.int2 = true;
	steps(1);
	CHECK_EQ(cpu.halted, 0);
	CHECK_EQ(mem[0x7ffe], 0x02);

	/* SLP with interrupts disabled goes on with the next instruction */
	setUp("F3 ED 76 3C");
	z180_writeRegister(&cpu, z180_ITC, 0x04);
	steps(20);
	CHECK_EQ(cpu.sleeping, 1);
	cpu.int2 = true;
	steps(1);
	CHECK_EQ(cpu.sleeping, 0);
	CHECK_EQ(cpu.r[z180_A], 1);

	setUp("ED 4D");
	mem[0x8001] = 0x12;
	steps(1);
	CHECK_EQ(retis, 1);
	CHECK_EQ(cpu.pc, 0x1200);
}

static void test_prt(void)
{
	uint64_t start;
	unsigned count = 0;

	setUp("");
	z180_writeRegister(&cpu, z180_RLDR1L, 99);
	z180_writeRegister(&cpu, z180_RLDR1H, 0);
	z180_writeRegister(&cpu, z180_TMDR1L, 99);
	z180_writeRegister(&cpu, z180_TMDR1H, 0);
	z180_writeRegister(&cpu, z180_TCR, 0x22);
	start = cpu.cycles;
	while (z180_pending(&cpu) == z180_irqNone && ++count < 10000) {
		steps(1);
	}
	CHECK_EQ(z180_pending(&cpu), z180_irqPrt1);
	CHECK_EQ(cpu.cycles - start >= 1980 && cpu.cycles - start < 1990, 1);

	/* Cleared by reading TCR and then the counter */
	setUp("ED 38 10 ED 38 14 ED 38 10");
	cpu.tcr = 0x80;
	steps(2);
	CHECK_EQ(cpu.tcr, 0);

	/* The high byte is latched with the low one */
	setUp("ED 38 0C ED 38 0D");
	cpu.tcr = 0x01;
	cpu.prt[0].tmdr = 0x1200;
	steps(1);
	CHECK_EQ(cpu.r[z180_A], 0x00);
	cpu.prt[0].tmdr = 0x11ff;
	steps(1);
	CHECK_EQ(cpu.r[z180_A], 0x12);
}

static void writeDma0(uint32_t src, uint32_t dst, uint16_t count)
{
	for (unsigned i = 0; i < 3; ++i) {
		z180_writeRegister(&cpu, z180_SAR0L + i, (uint8_t)(src >> (8 * i)));
		z180_writeRegister(&cpu, z180_DAR0L + i, (uint8_t)(dst >> (8 * i)));
	}
	z180_writeRegister(&cpu, z180_BCR0L, (uint8_t)count);
	z180_writeRegister(&cpu, z180_BCR0H, (uint8_t)(count >> 8));
}

static void test_dma(void)
{
	/* Burst: everything at the end of the instruction, 6 cycles for a byte */
	setUp("ED 39 30 00");
	memcpy(mem + 0x23456, "ZAKSIM", 6);
	writeDma0(0x23456, 0x7fffd, 6);
	z180_writeRegister(&cpu, z180_DMODE, 0x02);
	cpu.r[z180_A] = 0x64; /* DE0, DIE0, DWE1 */
	steps(1);
	CHECK_EQ(memcmp(mem + 0x7fffd, "ZAKSIM", 6), 0);
	CHECK_EQ(cpu.cycles, 13 + 6 * 6 + 1); /* and one for crossing 64 KB */
	CHECK_EQ(z180_pending(&cpu), z180_irqDma0);
	CHECK_EQ(z180_peekRegister(&cpu, z180_DSTAT) & 0xc1, 0x01);
	CHECK_EQ(cpu.sar0, 0x2345c);
	CHECK_EQ(cpu.dar0, 0x80003);

	/* Cycle steal: one byte after each machine cycle */
	setUp("ED 39 30 00 00 00 00");
	writeDma0(0x20000, 0x30000, 4);
	mem[0x20003] = 0x77;
	z180_writeRegister(&cpu, z180_DMODE, 0x00);
	cpu.r[z180_A] = 0x60;
	steps(3);
	CHECK_EQ(cpu.bcr[0], 1);
	steps(1);
	CHECK_EQ(mem[0x30003], 0x77);

	/* Channel 1, from I/O on request */
	setUp("ED 39 30 00 00 00 00");
	z180_writeRegister(&cpu, z180_MAR1L, 0x00);
	z180_writeRegister(&cpu, z180_MAR1H, 0x00);
	z180_writeRegister(&cpu, z180_MAR1B, 0x05);
	z180_writeRegister(&cpu, z180_IAR1L, 0xe5);
	z180_writeRegister(&cpu, z180_IAR1H, 0x00);
	z180_writeRegister(&cpu, z180_BCR1L, 2);
	z180_writeRegister(&cpu, z180_BCR1H, 0);
	z180_writeRegister(&cpu, z180_DCNTL, 0x0a); /* edge */
	ports[0xe5] = 0x42;
	cpu.r[z180_A] = 0x90;
	steps(2);
	CHECK_EQ(cpu.bcr[1], 2);
	z180_setDreq(&cpu, 1, true);
	steps(1);
	CHECK_EQ(cpu.bcr[1], 1);
	CHECK_EQ(mem[0x50000], 0x42);
	steps(1);
	CHECK_EQ(cpu.bcr[1], 1);
	z180_setDreq(&cpu, 1, false);
	z180_setDreq(&cpu, 1, true);
	steps(1);
	CHECK_EQ(cpu.bcr[1], 0);
	CHECK_EQ(cpu.dstat & 0x80, 0);

	/* An edge during a burst of the channel 0 isn't lost */
	setUp("ED 39 30 00 00 00 00");
	z180_writeRegister(&cpu, z180_IAR1L, 0xe5);
	z180_writeRegister(&cpu, z180_IAR1H, 0x00);
	z180_writeRegister(&cpu, z180_BCR1L, 2);
	z180_writeRegister(&cpu, z180_BCR1H, 0);
	z180_writeRegister(&cpu, z180_DCNTL, 0x0a);
	z180_writeRegister(&cpu, z180_DSTAT, 0x90);
	writeDma0(0x23456, 0x30000, 6);
	z180_writeRegister(&cpu, z180_DMODE, 0x02);
	cpu.r[z180_A] = 0x60;
	z180_setDreq(&cpu, 1, true);
	steps(1);
	CHECK_EQ(cpu.bcr[0], 0);
	CHECK_EQ(cpu.bcr[1], 1);

	/* A level isn't remembered, and an edge comes only when DREQ becomes active */
	setUp("00 00 00 00");
	z180_writeRegister(&cpu, z180_BCR1L, 9);
	z180_writeRegister(&cpu, z180_BCR1H, 0);
	z180_writeRegister(&cpu, z180_IAR1L, 0xe5);
	z180_writeRegister(&cpu, z180_IAR1H, 0x00);
	z180_writeRegister(&cpu, z180_DCNTL, 0x02);
	z180_writeRegister(&cpu, z180_DSTAT, 0x90);
	z180_setDreq(&cpu, 1, true);
	z180_setDreq(&cpu, 1, false);
	steps(2);
	CHECK_EQ(cpu.bcr[1], 9);
}

static void test_asci(void)
{
	uint64_t start;

	setUp("");
	z180_writeRegister(&cpu, z180_CNTLB0, 0x01); /* 19200 */
	z180_writeRegister(&cpu, z180_CNTLA0, 0x64); /* 8N1 */
	CHECK_EQ(z180_baud(&cpu, 0, 6144000), 19200);
	z180_writeRegister(&cpu, z180_CNTLB1, 0x20); /* PHI / 30 / 16 */
	CHECK_EQ(z180_baud(&cpu, 1, 6144000), 12800);
	z180_writeRegister(&cpu, z180_TDR0, 'A');
	CHECK_EQ(z180_peekRegister(&cpu, z180_STAT0) & 2, 0);
	steps(1);
	CHECK_EQ(z180_peekRegister(&cpu, z180_STAT0) & 2, 2);
	z180_writeRegister(&cpu, z180_TDR0, 'B');
	steps(1);
	CHECK_EQ(z180_peekRegister(&cpu, z180_STAT0) & 2, 0);
	start = cpu.cycles;
	while (txCount < 2 && cpu.cycles - start < 10000) {
		steps(1);
	}
	CHECK_EQ(txData[0], 'A');
	CHECK_EQ(txData[1], 'B');
	CHECK_EQ(txTime[1] - txTime[0] >= 3198 && txTime[1] - txTime[0] <= 3202, 1); /* 10 bits, 320 cycles each */

	/* Receiver with an overrun */
	rxData = (const uint8_t *)"xyz";
	rxCount = 3;
	z180_writeRegister(&cpu, z180_STAT0, 0x08);
	start = cpu.cycles;
	while (cpu.cycles - start < 3 * 3200 + 600) {
		steps(1);
	}
	CHECK_EQ(z180_pending(&cpu), z180_irqAsci0);
	CHECK_EQ(z180_peekRegister(&cpu, z180_STAT0) & 0xc0, 0xc0);
	CHECK_EQ(z180_peekRegister(&cpu, z180_RDR0), 'x');
	z180_writeRegister(&cpu, z180_CNTLA0, 0x64); /* EFR = 0 */
	CHECK_EQ(z180_peekRegister(&cpu, z180_STAT0) & 0xc0, 0x80);

	/* CTS blocks TDRE */
	cpu.asci[0].cts = false;
	CHECK_EQ(z180_peekRegister(&cpu, z180_STAT0) & 2, 0);
	CHECK_EQ(z180_peekRegister(&cpu, z180_CNTLB0) & 0x20, 0x20);
}

static void test_other(void)
{
	/* Relocation of on-chip registers */
	setUp("ED 39 3F ED 38 B8 ED 38 38");
	cpu.r[z180_A] = 0x80;
	z180_writeRegister(&cpu, z180_CBR, 0x12);
	ports[0x38] = 0x55;
	steps(2);
	CHECK_EQ(cpu.r[z180_A], 0x12);
	steps(1);
	CHECK_EQ(cpu.r[z180_A], 0x55);

	/* CSI/O */
	setUp("");
	z180_writeRegister(&cpu, z180_CNTR, 0x50);
	steps(40);
	CHECK_EQ(z180_pending(&cpu), z180_irqNone);
	steps(20);
	CHECK_EQ(z180_pending(&cpu), z180_irqCsio);
	z180_writeRegister(&cpu, z180_TRDR, 0);
	CHECK_EQ(z180_pending(&cpu), z180_irqNone);

	/* Reset */
	z180_writeRegister(&cpu, z180_CBAR, 0x11);
	z180_reset(&cpu);
	CHECK_EQ(z180_peekRegister(&cpu, z180_CBAR), 0xf0);
	CHECK_EQ(z180_peekRegister(&cpu, z180_DCNTL), 0xf0);
	CHECK_EQ(z180_peekRegister(&cpu, z180_CNTLA0) & 0xf7, 0x10);
	CHECK_EQ(cpu.pc, 0);
}

int main(void)
{
	test_timing();
	test_z180Instructions();
	test_trap();
	test_mmu();
	test_interrupts();
	test_prt();
	test_dma();
	test_asci();
	test_other();

	return test_failed;
}
