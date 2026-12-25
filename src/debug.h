/* ZAKSIM - debugger: breakpoints, stepping and symbols, without any user interface */

#ifndef ZAKSIM_DEBUG_H_
#define ZAKSIM_DEBUG_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "disasm.h"
#include "machine.h"

#define DEBUG_BREAKPOINTS 64
#define DEBUG_SETS        16
#define DEBUG_CONDITION   64

enum debug_event {
	debug_execute,
	debug_memoryRead, debug_memoryWrite, debug_memoryAccess,
	debug_ioRead, debug_ioWrite, debug_ioAccess,
	debug_interrupt, /* address is enum z180_irq, 0 - any */
	debug_trap,      /* undefined opcode */
	debug_halt       /* HALT with interrupts disabled, only reset or NMI can end it */
};

struct debug_breakpoint {
	bool enabled;
	enum debug_event event;
	bool physical;       /* memory: physical addresses, logical otherwise */
	uint32_t from, to;   /* inclusive */
	char condition[DEBUG_CONDITION]; /* empty - always */
	uint32_t hits;
};

struct debug_symbol {
	uint16_t address;
	uint8_t set;
	char *name;
};

struct debug_set {
	char *path;
	bool enabled;
	unsigned count;
};

struct debug_caller {
	uint16_t sp;     /* where the return address is */
	uint16_t ret;
	uint16_t target; /* called address */
};

struct debug {
	struct machine *m;

	struct debug_breakpoint breakpoints[DEBUG_BREAKPOINTS];
	unsigned count;

	/* What ends the run, besides breakpoints */
	enum { debug_free, debug_until, debug_out } mode;
	uint16_t target;
	uint16_t sp;
	bool checkSp;
	bool resume; /* ignore breakpoints at the first instruction */

	char reason[128]; /* why it has stopped */

	/* Data for conditions */
	uint32_t accessAddress;
	uint8_t accessData;
	bool hit;

	struct debug_symbol *symbols; /* sorted by address */
	size_t symbolsCount, symbolsMax;
	struct debug_set sets[DEBUG_SETS];
	unsigned setsCount;
};

void debug_init(struct debug *d, struct machine *m);
void debug_destroy(struct debug *d);

/* Run at least the given number of cycles. Returns true if something has stopped it. */
bool debug_run(struct debug *d, unsigned cycles);

/* Choose what debug_run() does. Step into is done at once. */
void debug_continue(struct debug *d);
void debug_stepInto(struct debug *d);
bool debug_stepOver(struct debug *d); /* true if it's already done */
void debug_stepOut(struct debug *d);
void debug_runTo(struct debug *d, uint16_t addr);

/* Returns the new breakpoint or NULL if there are too many */
struct debug_breakpoint *debug_add(struct debug *d, enum debug_event event, bool physical, uint32_t from, uint32_t to);
void debug_remove(struct debug *d, unsigned index);

/* Call after breakpoints were changed directly */
void debug_update(struct debug *d);

/* Breakpoint on execution at this logical address, NULL if there is none */
struct debug_breakpoint *debug_find(struct debug *d, uint16_t addr);

/* XXXX - logical, pXXXXX - physical address of an instruction */
bool debug_parseBreakpoint(struct debug *d, const char *text);

/* Numbers are hexadecimal, a digit is needed at the beginning if it could be a register.
 * Registers, memory as [address], data and addr of the access, operators of C.
 * Returns false if there is a syntax error. */
bool debug_evaluate(const struct debug *d, const char *text, int32_t *value);

/* Logical memory without side effects */
uint8_t debug_peek(const struct debug *d, uint16_t addr);
void debug_poke(struct debug *d, uint16_t addr, uint8_t data);
void debug_disasm(const struct debug *d, uint16_t addr, struct disasm *out);

/* What is at this physical address: EPROM, RAM or VRAM */
const char *debug_area(const struct machine *m, uint32_t addr);

/* Name of the port, empty if there isn't any */
const char *debug_portName(const struct machine *m, uint8_t port);

/* Look for return addresses on the stack. It's a guess, but usually right. */
unsigned debug_callers(const struct debug *d, struct debug_caller *out, unsigned max);

/* Write registers, MMU, code at PC and the stack in a readable form */
void debug_dump(const struct debug *d, FILE *out);

/* Symbols from SDCC and other tools: .map, .noi or lines with an address and a name */
bool debug_loadSymbols(struct debug *d, const char *path, char *error, unsigned errorSize);
void debug_removeSymbols(struct debug *d, unsigned set);

/* The nearest symbol at or before the address, NULL if there is none */
const struct debug_symbol *debug_symbol(const struct debug *d, uint16_t addr);
const struct debug_symbol *debug_findSymbol(const struct debug *d, const char *name);

/* "name", "name+12" or nothing */
void debug_format(const struct debug *d, uint16_t addr, char *out, size_t size);

/* Address given by the user: hexadecimal number, name of a symbol or a register */
bool debug_parseAddress(const struct debug *d, const char *text, uint32_t *addr);

#endif /* ZAKSIM_DEBUG_H_ */
