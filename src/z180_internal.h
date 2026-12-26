/* ZAKSIM - shared between the CPU core and its on-chip peripherals */

#ifndef ZAKSIM_Z180_INTERNAL_H_
#define ZAKSIM_Z180_INTERNAL_H_

#include "z180.h"

/* Pass time without using the bus */
void z180_tick(struct z180 *cpu, unsigned cycles);

/* Bus cycles, used also by DMA */
uint8_t z180_busRead(struct z180 *cpu, uint32_t logical, uint32_t addr);
void z180_busWrite(struct z180 *cpu, uint32_t logical, uint32_t addr, uint8_t data);
uint8_t z180_busIn(struct z180 *cpu, uint16_t port);
void z180_busOut(struct z180 *cpu, uint16_t port, uint8_t data);

/* Peripherals */
void z180_ioReset(struct z180 *cpu);
void z180_ioTick(struct z180 *cpu, unsigned cycles);
uint8_t z180_ioRead(struct z180 *cpu, unsigned reg);

/* Pass the time of a bus cycle. DMAC looks at DREQ in the middle of it. */
void z180_busTick(struct z180 *cpu, unsigned cycles);

/* DMAC samples DREQ */
void z180_sampleDreq(struct z180 *cpu);

/* Transfer bytes, if there is a request. Called after each machine cycle of the CPU. */
void z180_dma(struct z180 *cpu);

#endif /* ZAKSIM_Z180_INTERNAL_H_ */
