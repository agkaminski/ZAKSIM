/* ZAKSIM - runs a CP/M program on the bare CPU core, for the Z80 instruction exerciser
 *
 * Usage: cpm FILE.COM [PART PARTS]
 *
 * PART of PARTS (from 0) runs only some of the tests, so they can work in parallel.
 * Tests with instructions that Z180 doesn't have (parts of IX and IY, SLL) are removed
 * from the list of ZEXDOC. Exits with 1 if ERROR was printed. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "z180.h"

static uint8_t mem[0x100000];

static uint8_t readMemory(void *ctx, uint32_t addr)
{
	(void)ctx;
	return mem[addr];
}

static void writeMemory(void *ctx, uint32_t addr, uint8_t data)
{
	(void)ctx;
	mem[addr] = data;
}

static uint8_t readPort(void *ctx, uint16_t port)
{
	(void)ctx;
	(void)port;
	return 0xff;
}

static void writePort(void *ctx, uint16_t port, uint8_t data)
{
	(void)ctx;
	(void)port;
	(void)data;
}

static unsigned word(unsigned addr)
{
	return mem[addr & 0xffff] | (unsigned)mem[(addr + 1) & 0xffff] << 8;
}

static void filterTests(unsigned part, unsigned parts)
{
	static const char *const missing[] = { "ixh", "ixl", "iyh", "iyl", "bcdexya", "shf/rot" };
	unsigned table = 0, out, count = 0;

	for (unsigned i = 0x100; i < 0x300 && table == 0; ++i) {
		if (mem[i] == 0x21 && mem[i + 3] == 0x7e && mem[i + 4] == 0x23 && mem[i + 5] == 0xb6) {
			table = word(i + 1); /* ld hl, tests; ld a, (hl); inc hl; or (hl) */
		}
	}
	if (table == 0) {
		return;
	}
	out = table;
	for (; word(table) != 0; table += 2) {
		const char *name = (const char *)mem + word(table) + 1 + 3 * 20 + 4;
		size_t length = strcspn(name, "$");
		bool skip = false;

		for (size_t i = 0; i < sizeof(missing) / sizeof(missing[0]); ++i) {
			const char *found = strstr(name, missing[i]);

			skip = skip || (found != NULL && found < name + length);
		}
		if (skip) {
			printf("%.*s  skipped\n", (int)length, name);
			continue;
		}
		if (count++ % parts != part) {
			continue;
		}
		mem[out] = mem[table];
		mem[out + 1] = mem[table + 1];
		out += 2;
	}
	mem[out] = 0;
	mem[out + 1] = 0;
}

int main(int argc, char *argv[])
{
	static struct z180 cpu;
	const struct z180_bus bus = { .read = readMemory, .write = writeMemory, .in = readPort, .out = writePort };
	const char *error = "ERROR";
	size_t matched = 0;
	bool failed = false;
	unsigned part = 0, parts = 1;
	FILE *file;

	if (argc == 4) {
		part = (unsigned)atoi(argv[2]);
		parts = (unsigned)atoi(argv[3]);
	}
	if ((argc != 2 && argc != 4) || parts == 0 || (file = fopen(argv[1], "rb")) == NULL) {
		fprintf(stderr, "Usage: cpm FILE.COM [PART PARTS]\n");
		return 2;
	}
	if (fread(mem + 0x100, 1, 0xe000, file) == 0) {
		return 2;
	}
	fclose(file);
	filterTests(part, parts);

	mem[0x0006] = 0x00; /* top of the memory */
	mem[0x0007] = 0xf0;
	z180_init(&cpu, &bus);
	cpu.pc = 0x100;
	cpu.sp = 0xf000;
	z180_writeRegister(&cpu, z180_RCR, 0);
	z180_writeRegister(&cpu, z180_DCNTL, 0);

	while (cpu.pc != 0 && cpu.traps == 0) {
		if (cpu.pc == 5) {
			unsigned addr = z180_de(&cpu);
			char c = (char)cpu.r[z180_E];

			do {
				if (cpu.r[z180_C] == 9) {
					c = (char)mem[addr++ & 0xffff];
					if (c == '$') {
						break;
					}
				}
				putchar(c);
				matched = (c == error[matched]) ? matched + 1 : (c == error[0]) ? 1 : 0;
				if (error[matched] == '\0') {
					failed = true;
					matched = 0;
				}
			} while (cpu.r[z180_C] == 9);
			fflush(stdout);
			cpu.pc = (uint16_t)word(cpu.sp);
			cpu.sp += 2;
			continue;
		}
		z180_step(&cpu);
	}
	if (cpu.traps != 0) {
		printf("\nUndefined opcode\n");
	}
	putchar('\n');

	return (failed || cpu.traps != 0) ? 1 : 0;
}
