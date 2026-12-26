/* ZAKSIM - Z80180 CPU with MMU and all its on-chip peripherals */

#ifndef ZAKSIM_Z180_H_
#define ZAKSIM_Z180_H_

#include <stdbool.h>
#include <stdint.h>

/* Order in the opcodes. Place of (HL) is used for F. */
enum { z180_B, z180_C, z180_D, z180_E, z180_H, z180_L, z180_F, z180_A };

/* Flags */
#define Z180_CF 0x01
#define Z180_NF 0x02
#define Z180_PF 0x04
#define Z180_HF 0x10
#define Z180_ZF 0x40
#define Z180_SF 0x80

/* On-chip registers, offsets in the block of 64 addresses */
enum {
	z180_CNTLA0 = 0x00, z180_CNTLA1, z180_CNTLB0, z180_CNTLB1, z180_STAT0, z180_STAT1,
	z180_TDR0, z180_TDR1, z180_RDR0, z180_RDR1, z180_CNTR, z180_TRDR,
	z180_TMDR0L, z180_TMDR0H, z180_RLDR0L, z180_RLDR0H, z180_TCR,
	z180_TMDR1L = 0x14, z180_TMDR1H, z180_RLDR1L, z180_RLDR1H, z180_FRC,
	z180_SAR0L = 0x20, z180_SAR0H, z180_SAR0B, z180_DAR0L, z180_DAR0H, z180_DAR0B, z180_BCR0L, z180_BCR0H,
	z180_MAR1L, z180_MAR1H, z180_MAR1B, z180_IAR1L, z180_IAR1H,
	z180_BCR1L = 0x2e, z180_BCR1H, z180_DSTAT, z180_DMODE, z180_DCNTL, z180_IL, z180_ITC,
	z180_RCR = 0x36,
	z180_CBR = 0x38, z180_BBR, z180_CBAR,
	z180_OMCR = 0x3e, z180_ICR
};

/* Interrupt sources, from the highest priority */
enum z180_irq {
	z180_irqNone, z180_irqNmi, z180_irqInt0, z180_irqInt1, z180_irqInt2, z180_irqPrt0, z180_irqPrt1,
	z180_irqDma0, z180_irqDma1, z180_irqCsio, z180_irqAsci0, z180_irqAsci1
};

enum z180_access { z180_read, z180_write, z180_in, z180_out };

#define Z180_NO_ADDRESS 0xffffffffu /* not made by the CPU, but by the DMA controller */

struct z180_bus {
	void *ctx;

	uint8_t (*read)(void *ctx, uint32_t addr);
	void (*write)(void *ctx, uint32_t addr, uint8_t data);
	uint8_t (*in)(void *ctx, uint16_t port);
	void (*out)(void *ctx, uint16_t port, uint8_t data);

	/* INT0 acknowledge, returns the vector */
	uint8_t (*intAck)(void *ctx);

	/* RETI seen by devices in the daisy chain */
	void (*reti)(void *ctx);

	/* Clock cycles passed. Called before the data is transferred. */
	void (*tick)(void *ctx, unsigned cycles);

	/* Serial ports. rx returns false if there is nothing to receive. */
	bool (*rx)(void *ctx, unsigned channel, uint8_t *byte);
	void (*tx)(void *ctx, unsigned channel, uint8_t byte);

	/* Optional, data accesses for the debugger. Logical address is Z180_NO_ADDRESS
	 * for DMA, for I/O both addresses are the same. */
	void (*watch)(void *ctx, enum z180_access type, uint32_t logical, uint32_t physical, uint8_t data);
};

struct z180_asci {
	uint8_t cntla, cntlb, stat;
	uint8_t tdr, tsr, rdr, rsr;
	bool txBusy, rxBusy;
	bool cts; /* input, true - active */
	int32_t txLeft, rxLeft;
};

struct z180_prt {
	uint16_t tmdr, rldr;
	uint8_t latch;
	bool tcrRead;
};

struct z180 {
	struct z180_bus bus;
	uint64_t cycles;

	uint8_t r[8], alt[8];
	uint16_t ix, iy, sp, pc;
	uint8_t i, refresh;
	uint8_t im;
	bool ief1, ief2;
	bool halted, sleeping;
	bool inhibit; /* don't accept interrupts before the next instruction */

	/* Inputs, true - active */
	bool nmi, int0, int1, int2;
	bool dreq[2];
	bool dcd0;

	/* Peripherals */
	struct z180_asci asci[2];
	struct z180_prt prt[2];
	uint8_t tcr;
	uint8_t cntr, trdr;
	int32_t csioLeft;
	uint32_t sar0, dar0, mar1;
	uint16_t iar1, bcr[2];
	uint8_t dstat, dmode, dcntl;
	bool dreqEdge[2];    /* a falling edge that hasn't been used yet */
	bool dreqSampled[2]; /* what DMAC has seen before the last clock of the machine cycle */
	uint8_t il, itc, rcr;
	uint8_t cbr, bbr, cbar;
	uint8_t omcr, icr;
	uint8_t frc;
	unsigned prescaler;

	unsigned refreshTimer;
	bool refreshRequest;
	bool m1; /* M1 pin was active since the machine cleared it */
	bool m1Temporary;
	uint32_t traps; /* counts undefined opcodes */
	enum z180_irq accepted; /* the last interrupt, cleared by the debugger */

	/* Derived from registers */
	unsigned memCycles;
	bool dmaOn;
};

void z180_init(struct z180 *cpu, const struct z180_bus *bus);

void z180_reset(struct z180 *cpu);

/* Execute one instruction, accept an interrupt or spend a while halted */
void z180_step(struct z180 *cpu);

/* The interrupt that would be accepted now, regardless of IEF1 */
enum z180_irq z180_pending(const struct z180 *cpu);

/* DREQ0 and DREQ1 pins */
void z180_setDreq(struct z180 *cpu, unsigned channel, bool active);

uint32_t z180_translate(const struct z180 *cpu, uint16_t addr);

/* Read and write an on-chip register without side effects of the read */
uint8_t z180_peekRegister(const struct z180 *cpu, unsigned reg);
void z180_writeRegister(struct z180 *cpu, unsigned reg, uint8_t data);

/* Name of the on-chip register or NULL */
const char *z180_registerName(unsigned reg);

/* Baud rate of ASCI, 0 if it needs an external clock */
unsigned z180_baud(const struct z180 *cpu, unsigned channel, unsigned hz);

static inline uint16_t z180_bc(const struct z180 *cpu)
{
	return (uint16_t)(cpu->r[z180_B] << 8 | cpu->r[z180_C]);
}

static inline uint16_t z180_de(const struct z180 *cpu)
{
	return (uint16_t)(cpu->r[z180_D] << 8 | cpu->r[z180_E]);
}

static inline uint16_t z180_hl(const struct z180 *cpu)
{
	return (uint16_t)(cpu->r[z180_H] << 8 | cpu->r[z180_L]);
}

static inline uint16_t z180_af(const struct z180 *cpu)
{
	return (uint16_t)(cpu->r[z180_A] << 8 | cpu->r[z180_F]);
}

#endif /* ZAKSIM_Z180_H_ */
