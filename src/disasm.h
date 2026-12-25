/* ZAKSIM - disassembler of Z180 */

#ifndef ZAKSIM_DISASM_H_
#define ZAKSIM_DISASM_H_

#include <stdbool.h>
#include <stdint.h>

enum disasm_flow {
	disasm_next,   /* goes to the next instruction */
	disasm_jump,   /* may go elsewhere */
	disasm_call,   /* CALL, RST */
	disasm_return,
	disasm_repeat, /* LDIR and others, HALT, SLP */
	disasm_invalid /* undefined opcode */
};

struct disasm {
	char text[32];
	uint8_t bytes[4];
	uint8_t length;
	enum disasm_flow flow;
	bool hasAddress; /* there is an address of memory: operand or target of a jump */
	bool hasPort;    /* or of an I/O port */
	uint16_t address;
};

/* Read is called only for bytes of the instruction */
void disasm(struct disasm *d, uint16_t pc, uint8_t (*read)(void *ctx, uint16_t addr), void *ctx);

#endif /* ZAKSIM_DISASM_H_ */
