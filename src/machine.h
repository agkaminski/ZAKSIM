/* ZAKSIM - the whole computer, ZAK180 or ZAK181 */

#ifndef ZAKSIM_MACHINE_H_
#define ZAKSIM_MACHINE_H_

#include <stdbool.h>
#include <stdint.h>

#include "ay.h"
#include "cf.h"
#include "fdc.h"
#include "keyboard.h"
#include "pio.h"
#include "serial.h"
#include "vga.h"
#include "z180.h"

#define MACHINE_HZ       6144000
#define MACHINE_ROM_SIZE 0x4000
#define MACHINE_RAM_SIZE 0x100000

enum machine_type { machine_zak180, machine_zak181 };

/* Blocks of external I/O ports, chosen by address bits 5-7 */
enum {
	machine_portVblank = 0x40,
	machine_portRom = 0x60,
	machine_portKeyboard = 0x80,
	machine_portPio = 0xa0,
	machine_portSound = 0xc0,
	machine_portDisk = 0xe0
};

struct machine {
	enum machine_type type;
	struct z180 cpu;
	struct vga vga;
	struct keyboard keyboard;
	struct pio pio;
	struct ay ay;
	struct fdc fdc;    /* ZAK180 */
	struct cf cf;      /* ZAK181 */
	struct serial line[2]; /* RS-232 and USB, in the order of ASCI channels */

	uint8_t rom[MACHINE_ROM_SIZE];
	uint8_t ram[MACHINE_RAM_SIZE];
	bool romOn;
	uint32_t vramBase;

	uint64_t soundTime; /* AY is simulated up to this moment */
	unsigned baud[2];

	void *debug; /* for the debugger only */
};

void machine_init(struct machine *m, enum machine_type type, enum keyboard_layout layout);

void machine_destroy(struct machine *m);

/* Fill RAM and VRAM as they are after the power is turned on. The seed makes it repeatable. */
void machine_randomize(struct machine *m, uint64_t seed);

/* Reset button */
void machine_reset(struct machine *m);

/* Load EPROM images. A smaller image is placed at the beginning. */
bool machine_loadRom(struct machine *m, const char *path, char *error, unsigned errorSize);
bool machine_loadFont(struct machine *m, const char *path, char *error, unsigned errorSize);

/* Run whole instructions, at least the given number of cycles */
void machine_run(struct machine *m, unsigned cycles);

/* Bring the devices that work in the background up to date */
void machine_sync(struct machine *m);

/* Physical memory as seen by the CPU, without side effects. Poke changes also the EPROM. */
uint8_t machine_peek(const struct machine *m, uint32_t addr);
void machine_poke(struct machine *m, uint32_t addr, uint8_t data);

/* Value that would be read from the port, without side effects */
uint8_t machine_peekPort(const struct machine *m, uint16_t port);

/* Write to the port as the CPU does it */
void machine_writePort(struct machine *m, uint16_t port, uint8_t data);

const char *machine_name(const struct machine *m);

#endif /* ZAKSIM_MACHINE_H_ */
