/* ZAKSIM - the whole computer, ZAK180 or ZAK181 */

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "font.h"
#include "machine.h"

/* ---------- Memory ---------- */

static uint8_t machine_read(void *ctx, uint32_t addr)
{
	return machine_peek(ctx, addr);
}

static void machine_write(void *ctx, uint32_t addr, uint8_t data)
{
	struct machine *m = ctx;

	if (addr >= m->vramBase) {
		m->vga.mem[addr - m->vramBase] = data;
	}
	else if (!m->romOn || addr >= MACHINE_ROM_SIZE) {
		m->ram[addr] = data;
	}
}

uint8_t machine_peek(const struct machine *m, uint32_t addr)
{
	addr &= MACHINE_RAM_SIZE - 1;

	if (addr >= m->vramBase) {
		return m->vga.mem[addr - m->vramBase];
	}
	if (m->romOn && addr < MACHINE_ROM_SIZE) {
		return m->rom[addr];
	}

	return m->ram[addr];
}

void machine_poke(struct machine *m, uint32_t addr, uint8_t data)
{
	addr &= MACHINE_RAM_SIZE - 1;

	if (m->romOn && addr < MACHINE_ROM_SIZE) {
		m->rom[addr] = data;
	}
	else {
		machine_write(m, addr, data);
	}
}

/* ---------- I/O ---------- */

/* DREQ1 = ~(DRQ | INT) of the floppy disk controller, since the commit 335d672 of ZAK180.
 * The gate U11 (74HC02) needs up to 23 ns and DREQ1 has to be stable 20 ns before the clock.
 * In units of 1/125 of the clock cycle. */
#define DREQ_DELAY 33

static void machine_updateInterrupts(struct machine *m)
{
	if (m->cpu.m1) {
		m->pio.armed = true;
	}
	m->cpu.int0 = pio_int(&m->pio);
	if (m->type == machine_zak180) {
		m->cpu.int1 = fdc_int(&m->fdc, 0);
		z180_setDreq(&m->cpu, 1, fdc_drq(&m->fdc) || fdc_int(&m->fdc, DREQ_DELAY));
	}
	else {
		m->cpu.int1 = m->cf.irq;
	}
	m->cpu.int2 = m->vga.irq;
}

void machine_sync(struct machine *m)
{
	ay_run(&m->ay, (unsigned)(m->cpu.cycles - m->soundTime));
	m->soundTime = m->cpu.cycles;
}

/* Both sides of the access are decoded in ZAK181 by a GAL, that doesn't look at RD and WR */
static void machine_strobe(struct machine *m, uint16_t port, uint8_t data)
{
	if ((port & 0xe0) == machine_portVblank) {
		m->vga.irq = false;
	}
	else if ((port & 0xe0) == machine_portRom) {
		m->romOn = !(data & 1);
	}
}

uint8_t machine_peekPort(const struct machine *m, uint16_t port)
{
	if ((port & 0xffc0) == (m->cpu.icr & 0xc0)) {
		return z180_peekRegister(&m->cpu, port & 0x3f);
	}

	switch (port & 0xe0) {
		case machine_portKeyboard:
			return keyboard_read(&m->keyboard, port & 0xf);
		case machine_portPio:
			return pio_read(&m->pio, port & 3);
		case machine_portSound:
			return (port & 1) ? 0xff : ay_read(&m->ay);
		case machine_portDisk:
			return (m->type == machine_zak180) ? fdc_peek(&m->fdc, port & 7) : cf_peek(&m->cf, port & 7);
		default:
			return 0xff;
	}
}

static uint8_t machine_in(void *ctx, uint16_t port)
{
	struct machine *m = ctx;
	uint8_t data = 0xff; /* nothing drives the bus */

	switch (port & 0xe0) {
		case machine_portVblank:
		case machine_portRom:
			if (m->type == machine_zak181) {
				machine_strobe(m, port, data);
			}
			break;
		case machine_portKeyboard:
			data = keyboard_read(&m->keyboard, port & 0xf);
			break;
		case machine_portPio:
			data = pio_read(&m->pio, port & 3);
			break;
		case machine_portSound:
			if (!(port & 1)) {
				data = ay_read(&m->ay);
			}
			break;
		case machine_portDisk:
			data = (m->type == machine_zak180) ? fdc_read(&m->fdc, port & 7) : cf_read(&m->cf, port & 7);
			break;
		default:
			break;
	}
	machine_updateInterrupts(m);

	return data;
}

static void machine_out(void *ctx, uint16_t port, uint8_t data)
{
	struct machine *m = ctx;

	switch (port & 0xe0) {
		case machine_portVblank:
		case machine_portRom:
			machine_strobe(m, port, data);
			break;
		case machine_portPio:
			pio_write(&m->pio, port & 3, data);
			if (!m->pio.armed) {
				m->cpu.m1 = false; /* wait for the next one */
			}
			break;
		case machine_portSound:
			machine_sync(m);
			if (port & 1) {
				ay_write(&m->ay, data);
				m->vga.port = ay_portA(&m->ay);
			}
			else {
				ay_select(&m->ay, data);
			}
			break;
		case machine_portDisk:
			if (m->type == machine_zak180) {
				fdc_write(&m->fdc, port & 7, data);
			}
			else {
				cf_write(&m->cf, port & 7, data);
			}
			break;
		default:
			break;
	}
	machine_updateInterrupts(m);
}

void machine_writePort(struct machine *m, uint16_t port, uint8_t data)
{
	if ((port & 0xffc0) == (m->cpu.icr & 0xc0)) {
		z180_writeRegister(&m->cpu, port & 0x3f, data);
	}
	else {
		machine_out(m, port, data);
	}
}

/* ---------- Time and signals ---------- */

static void machine_tick(void *ctx, unsigned cycles)
{
	struct machine *m = ctx;

	vga_tick(&m->vga, cycles);
	keyboard_tick(&m->keyboard, cycles);
	if (m->type == machine_zak180) {
		fdc_tick(&m->fdc, cycles);
	}
	else {
		cf_tick(&m->cf, cycles);
	}
	machine_updateInterrupts(m);
}

static uint8_t machine_intAck(void *ctx)
{
	struct machine *m = ctx;
	uint8_t vector = pio_acknowledge(&m->pio);

	machine_updateInterrupts(m);

	return vector;
}

static void machine_reti(void *ctx)
{
	struct machine *m = ctx;

	pio_reti(&m->pio);
	machine_updateInterrupts(m);
}

static bool machine_rx(void *ctx, unsigned channel, uint8_t *byte)
{
	struct machine *m = ctx;

	return serial_get(&m->line[channel], byte);
}

static void machine_tx(void *ctx, unsigned channel, uint8_t byte)
{
	struct machine *m = ctx;

	serial_put(&m->line[channel], byte);
}

/* A real serial port of the host has to work with the settings chosen by the software */
static void machine_updateBaud(struct machine *m)
{
	for (unsigned i = 0; i < 2; ++i) {
		const struct z180_asci *a = &m->cpu.asci[i];
		unsigned baud = z180_baud(&m->cpu, i, MACHINE_HZ);
		unsigned settings = baud << 4 | (a->cntla & 7u) | ((a->cntlb & 0x10) ? 8 : 0);

		if (baud != 0 && settings != m->baud[i] && (a->cntla & 0x60)) {
			m->baud[i] = settings;
			serial_configure(&m->line[i], baud, (a->cntla & 4) ? 8 : 7,
				(a->cntla & 2) ? ((a->cntlb & 0x10) ? 'O' : 'E') : 'N', (a->cntla & 1) ? 2 : 1);
		}
	}
}

/* ---------- Life cycle ---------- */

void machine_init(struct machine *m, enum machine_type type, enum keyboard_layout layout)
{
	const struct z180_bus bus = {
		.ctx = m,
		.read = machine_read,
		.write = machine_write,
		.in = machine_in,
		.out = machine_out,
		.intAck = machine_intAck,
		.reti = machine_reti,
		.tick = machine_tick,
		.rx = machine_rx,
		.tx = machine_tx
	};

	memset(m, 0, sizeof(*m));
	m->type = type;
	m->vramBase = MACHINE_RAM_SIZE - ((type == machine_zak180) ? VGA_PLANE : 2 * VGA_PLANE);
	memset(m->rom, 0xff, sizeof(m->rom));

	vga_init(&m->vga, type == machine_zak181);
	memcpy(m->vga.font, font_rom, sizeof(m->vga.font));
	keyboard_init(&m->keyboard, layout);
	pio_init(&m->pio);
	fdc_init(&m->fdc);
	cf_init(&m->cf);
	serial_open(&m->line[0], "rs232", NULL);
	serial_open(&m->line[1], "usb", NULL);
	z180_init(&m->cpu, &bus);
	machine_reset(m);
}

static void machine_fill(uint8_t *mem, size_t size, uint64_t *state)
{
	/* splitmix64 */
	for (size_t i = 0; i < size; i += 8) {
		uint64_t x = *state += 0x9e3779b97f4a7c15u;

		x = (x ^ x >> 30) * 0xbf58476d1ce4e5b9u;
		x = (x ^ x >> 27) * 0x94d049bb133111ebu;
		x ^= x >> 31;
		for (unsigned j = 0; j < 8; ++j) {
			mem[i + j] = (uint8_t)(x >> (8 * j));
		}
	}
}

void machine_randomize(struct machine *m, uint64_t seed)
{
	machine_fill(m->ram, sizeof(m->ram), &seed);
	machine_fill(m->vga.mem, sizeof(m->vga.mem), &seed);
}

void machine_destroy(struct machine *m)
{
	for (unsigned i = 0; i < FDC_DRIVES; ++i) {
		fdc_eject(&m->fdc, i);
	}
	cf_eject(&m->cf);
	serial_close(&m->line[0]);
	serial_close(&m->line[1]);
}

void machine_reset(struct machine *m)
{
	machine_sync(m);
	z180_reset(&m->cpu);
	m->cpu.nmi = false;
	m->cpu.m1 = false;
	m->romOn = true;
	vga_reset(&m->vga);
	pio_reset(&m->pio);
	ay_reset(&m->ay);
	m->vga.port = ay_portA(&m->ay);
	fdc_reset(&m->fdc);
	cf_reset(&m->cf);
	machine_updateInterrupts(m);
}

static bool machine_load(const char *path, uint8_t *mem, size_t size, char *error, unsigned errorSize)
{
	static uint8_t data[MACHINE_ROM_SIZE + 1];
	FILE *file = fopen(path, "rb");
	size_t length;

	if (file == NULL) {
		snprintf(error, errorSize, "%s: %s", path, strerror(errno));
		return false;
	}
	length = fread(data, 1, size + 1, file);
	fclose(file);
	if (length == 0 || length > size) {
		snprintf(error, errorSize, "%s: expected an image of up to %zu bytes", path, size);
		return false;
	}
	memset(mem, 0xff, size);
	memcpy(mem, data, length);

	return true;
}

bool machine_loadRom(struct machine *m, const char *path, char *error, unsigned errorSize)
{
	return machine_load(path, m->rom, sizeof(m->rom), error, errorSize);
}

bool machine_loadFont(struct machine *m, const char *path, char *error, unsigned errorSize)
{
	return machine_load(path, m->vga.font, sizeof(m->vga.font), error, errorSize);
}

void machine_run(struct machine *m, unsigned cycles)
{
	uint64_t end = m->cpu.cycles + cycles;

	while (m->cpu.cycles < end) {
		z180_step(&m->cpu);
	}
	machine_sync(m);
	machine_updateBaud(m);
}

const char *machine_name(const struct machine *m)
{
	return (m->type == machine_zak180) ? "ZAK180" : "ZAK181";
}
