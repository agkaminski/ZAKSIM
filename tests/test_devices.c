/* ZAKSIM - tests of the devices, through ports of the whole computer */

#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "debug.h"
#include "machine.h"
#include "test.h"

static struct machine m;

/* Accesses made by a program, on a real bus and in real time */
static void execute(const uint8_t *code, unsigned length)
{
	memcpy(m.ram + 0x8000, code, length);
	m.cpu.pc = 0x8000;
	m.cpu.halted = false;
	z180_step(&m.cpu);
}

static void out(uint8_t port, uint8_t data)
{
	const uint8_t code[] = { 0xed, 0x39, port }; /* OUT0 (port),A */

	m.cpu.r[z180_A] = data;
	execute(code, sizeof(code));
}

static uint8_t in(uint8_t port)
{
	const uint8_t code[] = { 0xed, 0x38, port };

	execute(code, sizeof(code));

	return m.cpu.r[z180_A];
}

static void pass(uint64_t cycles)
{
	uint64_t end = m.cpu.cycles + cycles;

	m.ram[0x8000] = 0x18; /* JR to itself */
	m.ram[0x8001] = 0xfe;
	m.cpu.pc = 0x8000;
	while (m.cpu.cycles < end) {
		z180_step(&m.cpu);
	}
}

static void setUp(enum machine_type type)
{
	machine_destroy(&m);
	machine_init(&m, type, keyboard_63);
	z180_writeRegister(&m.cpu, z180_DCNTL, 0);
	z180_writeRegister(&m.cpu, z180_RCR, 0);
}

static void makeImage(char path[32], unsigned size)
{
	uint8_t sector[512];
	int fd;

	strcpy(path, "/tmp/zaksim-XXXXXX");
	fd = mkstemp(path);
	for (unsigned i = 0; i < size / 512; ++i) {
		memset(sector, (int)(i & 0xff), sizeof(sector));
		sector[0] = (uint8_t)(i >> 8);
		sector[511] = 0x5a;
		if (write(fd, sector, sizeof(sector)) != sizeof(sector)) {
			abort();
		}
	}
	close(fd);
}

/* ---------- Memory map ---------- */

static void test_memory(void)
{
	setUp(machine_zak180);
	m.rom[0x100] = 0x12;
	CHECK_EQ(m.cpu.bus.read(&m, 0x100), 0x12);
	m.cpu.bus.write(&m, 0x100, 0x34); /* lost */
	m.cpu.bus.write(&m, 0x4000, 0x56);
	CHECK_EQ(m.cpu.bus.read(&m, 0x4000), 0x56);
	in(0x60); /* only a write matters in ZAK180 */
	CHECK_EQ(m.romOn, 1);
	out(0x7f, 0x01);
	CHECK_EQ(m.cpu.bus.read(&m, 0x100), 0x00);
	m.cpu.bus.write(&m, 0x100, 0x34);
	CHECK_EQ(m.cpu.bus.read(&m, 0x100), 0x34);
	out(0x60, 0xfe);
	CHECK_EQ(m.cpu.bus.read(&m, 0x100), 0x12);
	m.cpu.bus.write(&m, 0xfdfff, 1);
	m.cpu.bus.write(&m, 0xfe000, 2);
	CHECK_EQ(m.ram[0xfdfff], 1);
	CHECK_EQ(m.vga.mem[0], 2);
	CHECK_EQ(m.ram[0xfe000], 0);

	setUp(machine_zak181);
	m.cpu.bus.write(&m, 0xfbfff, 1);
	m.cpu.bus.write(&m, 0xfc000, 2);
	m.cpu.bus.write(&m, 0xfe000, 3);
	CHECK_EQ(m.ram[0xfbfff], 1);
	CHECK_EQ(m.vga.mem[0], 2);
	CHECK_EQ(m.vga.mem[VGA_PLANE], 3);
	in(0x60); /* the bus floats high */
	CHECK_EQ(m.romOn, 0);
	machine_reset(&m);
	CHECK_EQ(m.romOn, 1);
}

/* ---------- VGA ---------- */

static void test_vga(void)
{
	uint64_t frames, start;

	setUp(machine_zak180);
	memset(m.vga.font, 0xff, sizeof(m.vga.font));
	m.vga.font[2048 + 'A' * 8 + 3] = 0x7e; /* bank 1, the outer pixels are lit */
	m.vga.mem[2 * 128 + 5] = 'A';
	out(0xc0, 7);
	out(0xc1, 0x7f);
	out(0xc0, 14);
	out(0xc1, 0x40 | 2); /* bank 1, scrolled by 2 rows */
	pass(MACHINE_HZ / 30);
	CHECK_EQ(m.vga.pixels[3][40], 0xf);
	CHECK_EQ(m.vga.pixels[3][41], 0);
	CHECK_EQ(m.vga.pixels[3][47], 0xf);
	CHECK_EQ(m.vga.pixels[4][40], 0);

	/* 25.175 MHz / 800 / 525 = 59.94 Hz */
	frames = m.vga.frames;
	pass(10 * (uint64_t)MACHINE_HZ);
	CHECK_EQ(m.vga.frames - frames >= 599 && m.vga.frames - frames <= 600, 1);
	CHECK_EQ(m.cpu.int2, 1);
	in(0x40);
	CHECK_EQ(m.cpu.int2, 1);
	out(0x40, 0);
	CHECK_EQ(m.cpu.int2, 0);
	start = m.cpu.cycles;
	while (!m.cpu.int2) {
		pass(1);
	}
	CHECK_EQ(m.cpu.cycles - start < MACHINE_HZ / 59, 1);

	setUp(machine_zak181);
	memset(m.vga.font, 0xff, sizeof(m.vga.font));
	m.vga.font[0] = 0x0f;
	m.vga.port = 0;
	m.vga.mem[VGA_PLANE] = 0xc1; /* red on light blue */
	pass(MACHINE_HZ / 30);
	CHECK_EQ(m.vga.pixels[0][0], 0x1);
	CHECK_EQ(m.vga.pixels[0][4], 0xc);
	CHECK_EQ(vga_rgb(0x1), 0x6e0000);
	CHECK_EQ(vga_rgb(0xc), 0x6e6eff);
	CHECK_EQ(vga_rgb(0xf), 0xffffff);
	CHECK_EQ(m.cpu.int2, 1);
	in(0x40);
	CHECK_EQ(m.cpu.int2, 0);
}

/* ---------- Keyboard, PIO, sound ---------- */

static void test_keyboard(void)
{
	setUp(machine_zak180);
	CHECK_EQ(in(0x81), 0xff);
	keyboard_key(&m.keyboard, 0x04, true); /* A: row 2, column 1 */
	CHECK_EQ(in(0x81), 0xfb);
	CHECK_EQ(in(0x91), 0xfb);
	CHECK_EQ(in(0x82), 0xff);
	keyboard_key(&m.keyboard, 0x04, false);
	CHECK_EQ(in(0x81), 0xff);
	keyboard_key(&m.keyboard, 0x3a, true); /* F1 is Fn and 1 */
	pass(MACHINE_HZ / 10);
	CHECK_EQ(in(0x89), 0xef);
	CHECK_EQ(in(0x81), 0xfe);
}

static void test_pio(void)
{
	const uint8_t reti[] = { 0xed, 0x4d }, ei[] = { 0xfb };

	setUp(machine_zak180);
	out(0xa2, 0x0f); /* port A: output */
	out(0xa0, 0x5a);
	CHECK_EQ(pio_pins(&m.pio, 0), 0x5a);
	CHECK_EQ(in(0xa0), 0x5a);
	CHECK_EQ(in(0xa1), 0xff);

	/* Port B: bits 0-3 are inputs, interrupt when any of 0 and 1 is low */
	out(0xa3, 0xcf);
	out(0xa3, 0x0f);
	out(0xa1, 0xa0);
	CHECK_EQ(in(0xa1), 0xaf);
	out(0xa3, 0x44); /* vector */
	out(0xa3, 0x97);
	out(0xa3, 0xfc);
	pass(100);
	CHECK_EQ(m.cpu.int0, 0);
	pio_setExternal(&m.pio, 1, 0xfd);
	pass(10);
	CHECK_EQ(m.cpu.int0, 1);
	m.ram[0x9044] = 0x34;
	m.ram[0x9045] = 0x12;
	m.cpu.i = 0x90;
	m.cpu.im = 2;
	m.cpu.sp = 0xa000;
	execute(ei, sizeof(ei));
	z180_step(&m.cpu);
	z180_step(&m.cpu);
	CHECK_EQ(m.cpu.pc, 0x1234);
	CHECK_EQ(m.cpu.int0, 0);
	CHECK_EQ(m.pio.port[1].inService, 1);
	pio_setExternal(&m.pio, 1, 0xff);
	pio_setExternal(&m.pio, 1, 0xfe);
	pass(10);
	CHECK_EQ(m.cpu.int0, 0); /* waits for RETI */
	execute(reti, sizeof(reti));
	pass(10);
	CHECK_EQ(m.cpu.int0, 1);
}

static void test_sound(void)
{
	static int16_t samples[AY_FIFO];
	size_t count;
	unsigned rises = 0;

	setUp(machine_zak180);
	out(0xc0, 1);
	out(0xc1, 0xff);
	CHECK_EQ(in(0xc0), 0x0f); /* only 4 bits exist */
	CHECK_EQ(in(0xc1), 0xff);
	out(0xc1, 0);
	out(0xc0, 0);
	out(0xc1, 98); /* 1573437.5 / 16 / 98 = 1003 Hz */
	out(0xc0, 7);
	out(0xc1, 0x3e);
	out(0xc0, 8);
	out(0xc1, 0x0f);
	machine_sync(&m);
	ay_samples(&m.ay, samples, AY_FIFO);
	pass(MACHINE_HZ / 10);
	machine_sync(&m);
	count = ay_samples(&m.ay, samples, AY_FIFO);
	CHECK_EQ(count >= 4799 && count <= 4801, 1);
	for (size_t i = 1; i < count; ++i) {
		rises += samples[i] >= 0 && samples[i - 1] < 0;
	}
	CHECK_EQ(rises >= 99 && rises <= 101, 1);

	/* Envelope: one fall, 16 steps of 256 clocks and period 100 */
	out(0xc0, 8);
	out(0xc1, 0x10);
	out(0xc0, 11);
	out(0xc1, 100);
	out(0xc0, 13);
	out(0xc1, 0x00);
	machine_sync(&m);
	CHECK_EQ(ay_amplitude(&m.ay, 0), 15);
	pass(MACHINE_HZ / 1000 * 8);
	machine_sync(&m);
	CHECK_EQ(ay_amplitude(&m.ay, 0), 8); /* a step takes 1.017 ms */
	pass(MACHINE_HZ / 1000 * 10);
	machine_sync(&m);
	CHECK_EQ(ay_amplitude(&m.ay, 0), 0);
	out(0xc0, 13);
	out(0xc1, 0x0d); /* rise and hold */
	pass(MACHINE_HZ / 1000 * 20);
	machine_sync(&m);
	CHECK_EQ(ay_amplitude(&m.ay, 0), 15);
}

/* ---------- Floppy ---------- */

static void fdcCommand(const char *bytes, unsigned length)
{
	for (unsigned i = 0; i < length; ++i) {
		CHECK_EQ(in(0xe4) & 0xc0, 0x80);
		out(0xe5, (uint8_t)bytes[i]);
	}
}

static unsigned fdcResult(uint8_t result[10], unsigned ms)
{
	unsigned count = 0;

	while ((in(0xe4) & 0xe0) != 0xc0 && ms != 0) {
		pass(MACHINE_HZ / 1000);
		--ms;
	}
	while ((in(0xe4) & 0xd0) == 0xd0 && count < 10) {
		result[count++] = in(0xe5);
	}

	return count;
}

static void fdcStart(uint8_t dor)
{
	uint8_t result[10];

	out(0xe2, 0);
	out(0xe2, dor);
	CHECK_EQ(in(0xe4), 0);
	pass(MACHINE_HZ / 1000);
	CHECK_EQ(in(0xe4), 0x80);
	CHECK_EQ(m.cpu.int1, (dor & 8) ? 1 : 0);
	for (unsigned i = 0; i < 4; ++i) {
		fdcCommand("\x08", 1);
		CHECK_EQ(fdcResult(result, 1), 2);
		CHECK_EQ(result[0], 0xc0 | i);
	}
	CHECK_EQ(m.cpu.int1, 0);
	fdcCommand("\x08", 1);
	CHECK_EQ(fdcResult(result, 1), 1);
	CHECK_EQ(result[0], 0x80);
	out(0xe7, 0);
}

static void test_floppy(void)
{
	char path[32], error[128];
	uint8_t result[10], sector[512];
	unsigned count;

	setUp(machine_zak180);
	makeImage(path, 1474560);
	CHECK_EQ(fdc_insert(&m.fdc, 1, path, false, error, sizeof(error)), 1);
	fdcStart(0x2d);
	CHECK_EQ(in(0xe7) & 0x80, 0x80); /* changed */
	fdcCommand("\x13\x00\x4f\x00", 4); /* implied seek, FIFO, threshold 1 byte for reads */
	fdcCommand("\x03\xdf\x03", 3);     /* 3 ms, no DMA */
	fdcCommand("\x07\x01", 2);
	CHECK_EQ(in(0xe4) & 0x02, 0x02);
	pass(MACHINE_HZ / 10);
	CHECK_EQ(m.cpu.int1, 1);
	fdcCommand("\x08", 1);
	CHECK_EQ(fdcResult(result, 1), 2);
	CHECK_EQ(result[0], 0x21);
	CHECK_EQ(result[1], 0);
	CHECK_EQ(in(0xe7) & 0x80, 0);

	/* Read the cylinder 3, head 1, sectors 17-18 */
	fdcCommand("\x46\x05\x03\x01\x11\x02\x12\x1b\xff", 9);
	count = 0;
	for (unsigned i = 0; i < 1000000 && count < 1024; ++i) {
		if ((in(0xe4) & 0xf0) == 0xf0) {
			uint8_t data = in(0xe5);

			if (count < 512) {
				sector[count] = data;
			}
			++count;
		}
	}
	CHECK_EQ(count, 1024);
	CHECK_EQ(fdcResult(result, 1), 7);
	CHECK_EQ(result[0], 0x45);
	CHECK_EQ(result[1], 0x80);
	CHECK_EQ(result[2], 0);
	CHECK_EQ(result[3], 4);
	CHECK_EQ(result[5], 1);
	CHECK_EQ(sector[1], (3 * 36 + 18 + 16) & 0xff);
	CHECK_EQ(sector[511], 0x5a);

	/* Too slow: overrun, FIFO keeps only 16 bytes */
	fdcCommand("\x46\x01\x03\x00\x01\x02\x01\x1b\xff", 9);
	pass(MACHINE_HZ / 4);
	for (count = 0; (in(0xe4) & 0xf0) == 0xf0; ++count) {
		in(0xe5);
	}
	CHECK_EQ(count, 16);
	CHECK_EQ(fdcResult(result, 500), 7);
	CHECK_EQ(result[1] & 0x10, 0x10);

	/* Write and read back */
	fdcCommand("\x45\x01\x03\x00\x05\x02\x05\x1b\xff", 9);
	count = 0;
	for (unsigned i = 0; i < 100000 && count < 512; ++i) {
		if ((in(0xe4) & 0xf0) == 0xb0) {
			out(0xe5, (uint8_t)(count++ * 7));
		}
	}
	CHECK_EQ(fdcResult(result, 500), 7);
	CHECK_EQ(result[0], 0x41);
	CHECK_EQ(result[1], 0x80);
	CHECK_EQ(image_read(&m.fdc.drive[1].image, 3 * 36 + 4, sector), 1);
	CHECK_EQ(sector[511], (511 * 7) & 0xff);

	/* No such sector */
	fdcCommand("\x46\x01\x03\x00\x13\x02\x13\x1b\xff", 9);
	CHECK_EQ(fdcResult(result, 500), 7);
	CHECK_EQ(result[0], 0x41);
	CHECK_EQ(result[1], 0x04);

	/* READ ID and other commands without data */
	fdcCommand("\x4a\x05", 2);
	CHECK_EQ(fdcResult(result, 250), 7);
	CHECK_EQ(result[0], 0x05);
	CHECK_EQ(result[3], 3);
	CHECK_EQ(result[5] >= 1 && result[5] <= 18, 1);
	fdcCommand("\x04\x05", 2);
	CHECK_EQ(fdcResult(result, 1), 1);
	CHECK_EQ(result[0], 0x2d);
	fdcCommand("\x10", 1);
	CHECK_EQ(fdcResult(result, 1), 1);
	CHECK_EQ(result[0], 0x90);
	fdcCommand("\x0e", 1);
	CHECK_EQ(fdcResult(result, 1), 10);
	CHECK_EQ(result[1], 3);
	CHECK_EQ(result[8], 0x4f);

	/* FORMAT of a track */
	fdcCommand("\x4d\x01\x02\x12\x54\xe5", 6);
	count = 0;
	for (unsigned i = 0; i < 300000 && count < 72; ++i) {
		if ((in(0xe4) & 0xf0) == 0xb0) {
			const uint8_t id[4] = { 3, 0, (uint8_t)(count / 4 + 1), 2 };

			out(0xe5, id[count++ % 4]);
		}
	}
	CHECK_EQ(count, 72);
	CHECK_EQ(fdcResult(result, 500), 7);
	CHECK_EQ(result[0], 0x01);
	CHECK_EQ(image_read(&m.fdc.drive[1].image, 3 * 36 + 17, sector), 1);
	CHECK_EQ(sector[0], 0xe5);
	CHECK_EQ(image_read(&m.fdc.drive[1].image, 3 * 36 + 18, sector), 1);
	CHECK_EQ(sector[511], 0x5a);

	/* Read only disk, and a disk that was changed */
	CHECK_EQ(fdc_insert(&m.fdc, 1, path, true, error, sizeof(error)), 1);
	CHECK_EQ(in(0xe7) & 0x80, 0x80);
	fdcCommand("\x45\x01\x03\x00\x05\x02\x05\x1b\xff", 9);
	CHECK_EQ(fdcResult(result, 500), 7);
	CHECK_EQ(result[1], 0x02);

	/* No disk: the controller waits until it's reset */
	fdc_eject(&m.fdc, 1);
	fdcCommand("\x46\x01\x03\x00\x01\x02\x01\x1b\xff", 9);
	CHECK_EQ(fdcResult(result, 1000), 0);
	fdcStart(0x2d);

	CHECK_EQ(fdc_insert(&m.fdc, 1, "/dev/null", true, error, sizeof(error)), 0);
	unlink(path);
}

/* DMA channel 1 between the FIFO and the memory at 0x20000 */
static void fdcDma(uint8_t dcntl)
{
	z180_writeRegister(&m.cpu, z180_DSTAT, 0x10);
	z180_writeRegister(&m.cpu, z180_MAR1L, 0x00);
	z180_writeRegister(&m.cpu, z180_MAR1H, 0x00);
	z180_writeRegister(&m.cpu, z180_MAR1B, 0x02);
	z180_writeRegister(&m.cpu, z180_IAR1L, 0xe5);
	z180_writeRegister(&m.cpu, z180_IAR1H, 0x00);
	z180_writeRegister(&m.cpu, z180_BCR1L, 0x00);
	z180_writeRegister(&m.cpu, z180_BCR1H, 0x02);
	z180_writeRegister(&m.cpu, z180_DCNTL, dcntl);
	m.cpu.dreqEdge[1] = false; /* from earlier interrupts */
	z180_writeRegister(&m.cpu, z180_DSTAT, 0x90);
}

/* Transfer the sector 5 (LBA 4), true if everything is right */
static bool dmaTransfer(bool write, uint8_t dcntl, uint8_t seed)
{
	uint8_t result[10], sector[512];
	bool ok;

	for (unsigned i = 0; i < 512; ++i) {
		m.ram[0x20000 + i] = (uint8_t)(i * 7 + (i >> 8) + seed);
	}
	fdcDma(dcntl);
	fdcCommand(write ? "\x45\x01\x00\x00\x05\x02\x05\x1b\xff" : "\x46\x01\x00\x00\x05\x02\x05\x1b\xff", 9);
	pass(MACHINE_HZ / 4);
	ok = !(m.cpu.dstat & 0x80) && fdcResult(result, 1) == 7 && result[0] == 0x41 && result[1] == 0x80;
	image_read(&m.fdc.drive[1].image, 4, sector);

	return ok && memcmp(m.ram + 0x20000, sector, 512) == 0;
}

static void dmaStart(const char *path, enum fdc_chip chip, const char *specify)
{
	char error[128];
	uint8_t result[10];

	setUp(machine_zak180);
	m.fdc.chip = chip;
	CHECK_EQ(fdc_insert(&m.fdc, 1, path, false, error, sizeof(error)), 1);
	fdcStart(0x2d);
	fdcCommand("\x13\x00\x5f\x00", 4); /* FIFO on, polling off, threshold like in ZAKOS */
	fdcCommand(specify, 3);
	fdcCommand("\x07\x01", 2);
	pass(MACHINE_HZ / 10);
	fdcCommand("\x08", 1);
	CHECK_EQ(fdcResult(result, 1), 2);
}

/* DREQ1 = ~(DRQ | INT), DACK isn't connected */
static void test_floppyDma(void)
{
	enum { level = 0x00, edge = 0x08, toMemory = 0x02, wait1 = 0x40, wait2 = 0x80 };
	static const char nonDma[] = "\x03\xdf\x03", dma[] = "\x03\xdf\x02";
	static const char nonBurst[] = "\x01\x02\x20\xc8\x00", noFifo[] = "\x13\x00\x70\x00";
	uint8_t result[10];
	char path[32];

	makeImage(path, 1474560);

	/* PC8477B clears INT before DREQ1 is sampled again */
	dmaStart(path, fdc_pc8477b, nonDma);
	fdcCommand("\x18", 1);
	CHECK_EQ(fdcResult(result, 1), 1);
	CHECK_EQ(result[0], 0x73);
	CHECK_EQ(dmaTransfer(false, level | toMemory, 0), 1);

	/* Burst: a level is sampled before the end of WR, so bytes are written to the full FIFO,
	 * and there is only one edge */
	CHECK_EQ(dmaTransfer(true, level, 1), 0);
	dmaStart(path, fdc_pc8477b, nonDma);
	CHECK_EQ(dmaTransfer(true, edge, 2), 0);

	/* Non-burst: an edge for each byte */
	dmaStart(path, fdc_pc8477b, nonDma);
	fdcCommand(nonBurst, 5);
	CHECK_EQ(dmaTransfer(true, edge, 3), 1);
	CHECK_EQ(dmaTransfer(false, level | toMemory, 0), 1);
	CHECK_EQ(dmaTransfer(false, edge | toMemory, 0), 1);

	/* A software reset keeps the mode only after LOCK */
	fdcCommand("\x94", 1);
	CHECK_EQ(fdcResult(result, 1), 1);
	fdcStart(0x2d);
	CHECK_EQ(m.fdc.nonBurst, 1);
	fdcCommand("\x14", 1);
	CHECK_EQ(fdcResult(result, 1), 1);
	fdcStart(0x2d);
	CHECK_EQ(m.fdc.nonBurst, 0);

	/* 82077AA has no such mode. With its longest delay INT is still active in the write to
	 * the memory, unless there are 2 wait states. */
	dmaStart(path, fdc_82077aa, nonDma);
	fdcCommand("\x18", 1);
	CHECK_EQ(fdcResult(result, 1), 1);
	CHECK_EQ(result[0], 0x80);
	CHECK_EQ(dmaTransfer(false, level | toMemory | wait2, 0), 1);
	CHECK_EQ(dmaTransfer(false, level | toMemory | wait1, 0), 0);
	dmaStart(path, fdc_82077aa, nonDma);
	CHECK_EQ(dmaTransfer(false, level | toMemory, 0), 0);
	dmaStart(path, fdc_82077aa, nonDma);
	CHECK_EQ(dmaTransfer(true, edge, 4), 0);

	/* Without the FIFO every byte has its own interrupt also there */
	dmaStart(path, fdc_82077aa, nonDma);
	fdcCommand(noFifo, 4);
	CHECK_EQ(dmaTransfer(false, edge | toMemory, 0), 1);
	CHECK_EQ(dmaTransfer(true, edge, 5), 1);
	dmaStart(path, fdc_pc8477b, nonDma);
	fdcCommand(noFifo, 4);
	CHECK_EQ(dmaTransfer(false, edge | toMemory, 0), 1);
	CHECK_EQ(dmaTransfer(true, edge, 6), 1);

	/* DRQ is useless without DACK */
	dmaStart(path, fdc_pc8477b, dma);
	CHECK_EQ(dmaTransfer(false, level | toMemory, 0), 0);

	unlink(path);
}

/* ---------- CF ---------- */

static uint8_t cfWait(void)
{
	for (unsigned i = 0; i < 10000; ++i) {
		uint8_t status = in(0xe7);

		if (!(status & 0x80)) {
			return status;
		}
	}

	return 0xff;
}

static uint8_t cfCommand(uint8_t command, uint8_t count, uint32_t lba)
{
	out(0xe2, count);
	out(0xe3, (uint8_t)lba);
	out(0xe4, (uint8_t)(lba >> 8));
	out(0xe5, (uint8_t)(lba >> 16));
	out(0xe6, (uint8_t)(0xe0 | lba >> 24));
	out(0xe7, command);

	return cfWait();
}

static void test_cf(void)
{
	char path[32], error[128];
	uint8_t sector[512];

	setUp(machine_zak181);
	CHECK_EQ(in(0xe7), 0xff); /* no card */
	makeImage(path, 4 * 1024 * 1024);
	CHECK_EQ(cf_insert(&m.cf, path, false, error, sizeof(error)), 1);
	CHECK_EQ(in(0xe7), 0x80);
	CHECK_EQ(cfWait(), 0x50);
	CHECK_EQ(in(0xe1), 0x01);

	/* Before the 8-bit mode: only even bytes */
	CHECK_EQ(cfCommand(0x20, 1, 300), 0x58);
	CHECK_EQ(in(0xe0), 300 >> 8);
	for (unsigned i = 1; i < 256; ++i) {
		in(0xe0);
	}
	CHECK_EQ(cfWait(), 0x50);

	out(0xe1, 0x01);
	CHECK_EQ(cfCommand(0xef, 0, 0), 0x50);
	CHECK_EQ(cfCommand(0xec, 0, 0), 0x58);
	for (unsigned i = 0; i < 512; ++i) {
		sector[i] = in(0xe0);
	}
	CHECK_EQ(sector[0] | sector[1] << 8, 0x848a);
	CHECK_EQ(sector[120] | sector[121] << 8, 8192);
	CHECK_EQ(memcmp(sector + 54, "AZSKMI", 6), 0);

	/* Two sectors, with interrupts */
	in(0xe7);
	CHECK_EQ(m.cpu.int1, 0);
	out(0xe2, 2);
	out(0xe3, 0x10);
	out(0xe4, 0);
	out(0xe7, 0x20);
	for (unsigned s = 0; s < 2; ++s) {
		pass(MACHINE_HZ / 1000);
		CHECK_EQ(m.cpu.int1, 1);
		CHECK_EQ(in(0xe7), 0x58);
		CHECK_EQ(m.cpu.int1, 0);
		for (unsigned i = 0; i < 512; ++i) {
			sector[i] = in(0xe0);
		}
		CHECK_EQ(sector[1], 0x10 + s);
		CHECK_EQ(sector[511], 0x5a);
	}
	CHECK_EQ(cfWait(), 0x50);

	/* Write */
	CHECK_EQ(cfCommand(0x30, 1, 0x123), 0x58);
	for (unsigned i = 0; i < 512; ++i) {
		out(0xe0, (uint8_t)(i * 3));
	}
	CHECK_EQ(cfWait(), 0x50);
	CHECK_EQ(image_read(&m.cf.image, 0x123, sector), 1);
	CHECK_EQ(sector[511], (511 * 3) & 0xff);

	/* READ MULTIPLE */
	CHECK_EQ(cfCommand(0xc4, 4, 0), 0x51);
	CHECK_EQ(in(0xe1), 0x04);
	CHECK_EQ(cfCommand(0xc6, 4, 0), 0x50);
	CHECK_EQ(cfCommand(0xc4, 6, 0x20), 0x58);
	for (unsigned i = 0; i < 6 * 512; ++i) {
		uint8_t data = in(0xe0);

		if (i % 512 == 1) {
			CHECK_EQ(data, 0x20 + i / 512);
		}
		if (i == 4 * 512 - 1) {
			CHECK_EQ(cfWait(), 0x58);
		}
	}
	CHECK_EQ(cfWait(), 0x50);

	/* Cylinders, heads and sectors: 0/1/1 */
	out(0xe2, 1);
	out(0xe3, 1);
	out(0xe4, 0);
	out(0xe5, 0);
	out(0xe6, 0xa1);
	out(0xe7, 0x20);
	CHECK_EQ(cfWait(), 0x58);
	in(0xe0);
	CHECK_EQ(in(0xe0), m.cf.spt);

	/* Errors */
	CHECK_EQ(cfCommand(0x20, 1, 8192), 0x51);
	CHECK_EQ(in(0xe1), 0x10);
	CHECK_EQ(cfCommand(0xb0, 1, 0), 0x51);
	CHECK_EQ(in(0xe1), 0x04);

	unlink(path);
}

/* ---------- Debugger ---------- */

static void test_debug(void)
{
	static struct debug d;
	struct debug_breakpoint *b;
	int32_t value;
	uint32_t addr;
	struct disasm code;
	struct debug_caller callers[4];
	char error[128], text[64], path[] = "/tmp/zaksim-XXXXXX";
	FILE *file;
	static const struct {
		const char *text;
		uint8_t bytes[4];
	} list[] = {
		{ "nop", { 0 } }, { "ld a, (1234h)", { 0x3a, 0x34, 0x12 } }, { "ld (ix-02h), 55h", { 0xdd, 0x36, 0xfe, 0x55 } },
		{ "set 3, (iy+10h)", { 0xfd, 0xcb, 0x10, 0xde } }, { "in0 a, (E5h)", { 0xed, 0x38, 0xe5 } },
		{ "add a, (hl)", { 0x86 } }, { "add hl, de", { 0x19 } }, { "adc a, 12h", { 0xce, 0x12 } }, { "or b", { 0xb0 } },
		{ "cp 0Dh", { 0xfe, 0x0d } }, { "sub (ix+01h)", { 0xdd, 0x96, 0x01 } }, { "jr nz, 7FFEh", { 0x20, 0xfc } },
		{ "db DDh, 24h", { 0xdd, 0x24 } }, { "otimr", { 0xed, 0x93 } }, { "tst 01h", { 0xed, 0x64, 0x01 } },
		{ "mlt bc", { 0xed, 0x4c } }, { "ldir", { 0xed, 0xb0 } }, { "ex (sp), iy", { 0xfd, 0xe3 } },
		{ "rst 38h", { 0xff } }, { "call nc, 1234h", { 0xd4, 0x34, 0x12 } }, { "out (80h), a", { 0xd3, 0x80 } },
		{ "ld l, (ix+7Fh)", { 0xdd, 0x6e, 0x7f } }, { "jp (hl)", { 0xe9 } }, { "sbc hl, sp", { 0xed, 0x72 } }
	};

	setUp(machine_zak180);
	debug_init(&d, &m);

	for (size_t i = 0; i < sizeof(list) / sizeof(list[0]); ++i) {
		memcpy(m.ram + 0x8000, list[i].bytes, 4);
		debug_disasm(&d, 0x8000, &code);
		if (strcmp(code.text, list[i].text) != 0) {
			fprintf(stderr, "'%s', expected '%s'\n", code.text, list[i].text);
			test_failed = 1;
		}
	}

	/* The disassembler and the core agree about each instruction */
	for (unsigned i = 0; i < 7 * 256; ++i) {
		static const uint8_t prefixes[7][2] = { { 0 }, { 0xcb }, { 0xed }, { 0xdd }, { 0xfd }, { 0xdd, 0xcb }, { 0xfd, 0xcb } };
		uint8_t *p = m.ram + 0x8000, op = (uint8_t)i;
		uint32_t traps = m.cpu.traps;

		memset(p, 0, 8);
		*p = prefixes[i >> 8][0];
		p += (*p != 0) ? 1 : 0;
		if ((i >> 8) >= 5) {
			*p = 0xcb;
			p += 2;
		}
		*p = op;
		debug_disasm(&d, 0x8000, &code);
		m.cpu.pc = 0x8000;
		m.cpu.sp = 0x9000;
		m.cpu.halted = false;
		m.cpu.sleeping = false;
		m.cpu.ief1 = false;
		for (unsigned r = 0; r < 8; ++r) {
			m.cpu.r[r] = 0x90;
		}
		z180_writeRegister(&m.cpu, z180_CBAR, 0xf0);
		z180_step(&m.cpu);
		if ((code.flow == disasm_invalid) != (m.cpu.traps != traps)) {
			fprintf(stderr, "%03X: %s\n", i, code.text);
			test_failed = 1;
		}
		if (code.flow == disasm_next && m.cpu.pc != 0x8000 + code.length) {
			fprintf(stderr, "%03X: %s has %u bytes\n", i, code.text, code.length);
			test_failed = 1;
		}
	}

	setUp(machine_zak180);
	debug_init(&d, &m);
	m.cpu.r[z180_C] = 0x37;
	m.cpu.r[z180_H] = 0x80;
	m.ram[0x8000] = 0x99;
	CHECK_EQ(debug_evaluate(&d, "c == 37 && [hl] = 99", &value) && value, 1);
	CHECK_EQ(debug_evaluate(&d, "(10 + 0a - 1) & 1f", &value), 1);
	CHECK_EQ(value, 0x19);
	CHECK_EQ(debug_evaluate(&d, "1 || 0 && 0", &value) && value, 1);
	CHECK_EQ(debug_evaluate(&d, "c ==", &value), 0);
	CHECK_EQ(debug_evaluate(&d, "xyz", &value), 0);

	file = fdopen(mkstemp(path), "w");
	fputs("DEF s__CODE 0x8000\nDEF _main 0x8100\n     00008200  _other     main\n", file);
	fclose(file);
	CHECK_EQ(debug_loadSymbols(&d, path, error, sizeof(error)), 1);
	unlink(path);
	debug_format(&d, 0x8105, text, sizeof(text));
	CHECK_EQ(strcmp(text, "_main+5"), 0);
	CHECK_EQ(debug_parseAddress(&d, "other", &addr) && addr == 0x8200, 1);

	/* 8000: CALL 8100, LD B,2, DJNZ itself, OUT0 (60),A  8100: LD (9000),A, RET */
	memcpy(m.ram + 0x8000, "\xcd\x00\x81\x06\x02\x10\xfe\xed\x39\x60", 10);
	memcpy(m.ram + 0x8100, "\x32\x00\x90\xc9", 4);
	m.cpu.pc = 0x8000;
	m.cpu.sp = 0xa000;
	CHECK_EQ(debug_stepOver(&d), 0);
	CHECK_EQ(debug_run(&d, 1000), 1);
	CHECK_EQ(m.cpu.pc, 0x8003);

	m.cpu.pc = 0x8000;
	debug_stepInto(&d);
	CHECK_EQ(m.cpu.pc, 0x8100);
	CHECK_EQ(debug_callers(&d, callers, 4), 1);
	CHECK_EQ(callers[0].ret, 0x8003);
	CHECK_EQ(callers[0].target, 0x8100);
	debug_stepOut(&d);
	CHECK_EQ(debug_run(&d, 1000), 1);
	CHECK_EQ(m.cpu.pc, 0x8003);

	b = debug_add(&d, debug_execute, false, 0x8005, 0x8005);
	strcpy(b->condition, "b == 1");
	debug_continue(&d);
	CHECK_EQ(debug_run(&d, 1000), 1);
	CHECK_EQ(m.cpu.pc, 0x8005);
	CHECK_EQ(m.cpu.r[z180_B], 1);
	CHECK_EQ(b->hits, 1);

	b = debug_add(&d, debug_ioWrite, false, 0x60, 0x60);
	debug_continue(&d);
	CHECK_EQ(debug_run(&d, 1000), 1);
	CHECK_EQ(m.cpu.pc, 0x800a);
	CHECK_EQ(b->hits, 1);

	b = debug_add(&d, debug_memoryWrite, true, 0x9000, 0x900f);
	m.cpu.pc = 0x8000;
	debug_continue(&d);
	CHECK_EQ(debug_run(&d, 1000), 1);
	CHECK_EQ(m.cpu.pc, 0x8103);
	CHECK_EQ(b->hits, 1);

	debug_destroy(&d);
}

static void test_halt(void)
{
	static const uint8_t dead[] = { 0xf3, 0x76 }, waits[] = { 0xfb, 0x76, 0x18, 0xfd };
	static struct machine other;
	static struct debug d;

	machine_init(&other, machine_zak180, keyboard_63);
	debug_init(&d, &other);
	debug_add(&d, debug_halt, false, 0, 0);

	memcpy(other.rom, waits, sizeof(waits));
	debug_continue(&d);
	CHECK_EQ(debug_run(&d, 100000), 0);
	CHECK_EQ(other.cpu.halted, 1);

	memcpy(other.rom, dead, sizeof(dead));
	machine_reset(&other);
	CHECK_EQ(debug_run(&d, 100000), 1);
	CHECK_EQ(other.cpu.pc, 2);
	CHECK_EQ(d.breakpoints[0].hits, 1);
	debug_continue(&d);
	CHECK_EQ(debug_run(&d, 100000), 0);

	/* The seed repeats contents of RAM */
	machine_randomize(&other, 5);
	memcpy(m.ram, other.ram, sizeof(m.ram));
	machine_randomize(&other, 6);
	CHECK_EQ(memcmp(m.ram, other.ram, sizeof(m.ram)) != 0, 1);
	machine_randomize(&other, 5);
	CHECK_EQ(memcmp(m.ram, other.ram, sizeof(m.ram)), 0);

	debug_destroy(&d);
	machine_destroy(&other);
}

int main(void)
{
	machine_init(&m, machine_zak180, keyboard_63);
	test_memory();
	test_vga();
	test_keyboard();
	test_pio();
	test_sound();
	test_floppy();
	test_floppyDma();
	test_cf();
	test_debug();
	test_halt();
	machine_destroy(&m);

	return test_failed;
}
