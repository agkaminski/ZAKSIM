/* ZAKSIM - on-chip peripherals of Z80180: ASCI, PRT, CSI/O and DMA */

#include <stddef.h>
#include <string.h>

#include "z180_internal.h"

/* CNTLA */
#define ASCI_MPE  0x80
#define ASCI_RE   0x40
#define ASCI_TE   0x20
#define ASCI_EFR  0x08
#define ASCI_8BIT 0x04
#define ASCI_PAR  0x02
#define ASCI_STOP 0x01

/* CNTLB */
#define ASCI_MP  0x40
#define ASCI_PS  0x20
#define ASCI_DR  0x08
#define ASCI_SS  0x07

/* STAT */
#define ASCI_RDRF 0x80
#define ASCI_OVRN 0x40
#define ASCI_PE   0x20
#define ASCI_FE   0x10
#define ASCI_RIE  0x08
#define ASCI_DCD0 0x04
#define ASCI_CTSE 0x04
#define ASCI_TDRE 0x02
#define ASCI_TIE  0x01

/* How often an idle receiver looks for a new character */
#define ASCI_IDLE_POLL 256

/* CNTR */
#define CSIO_EF  0x80
#define CSIO_EIE 0x40
#define CSIO_RE  0x20
#define CSIO_TE  0x10
#define CSIO_SS  0x07

/* DSTAT */
#define DMA_DE1  0x80
#define DMA_DE0  0x40
#define DMA_DWE1 0x20
#define DMA_DWE0 0x10
#define DMA_DIE1 0x08
#define DMA_DIE0 0x04
#define DMA_DME  0x01

#define ICR_IOSTP 0x20

static void z180_updateDma(struct z180 *cpu)
{
	cpu->dmaOn = (cpu->dstat & DMA_DME) && (cpu->dstat & (DMA_DE0 | DMA_DE1));
}

void z180_sampleDreq(struct z180 *cpu)
{
	for (unsigned i = 0; i < 2; ++i) {
		if (!(cpu->dcntl & (0x04u << i))) {
			cpu->dreqSampled[i] = cpu->dreq[i];
		}
		else if (cpu->dreqEdge[i] && !cpu->dreqSampled[i] && (cpu->dstat & (DMA_DE0 << i))) {
			cpu->dreqEdge[i] = false;
			cpu->dreqSampled[i] = true;
		}
	}
}

static void z180_ioStop(struct z180 *cpu)
{
	for (unsigned i = 0; i < 2; ++i) {
		struct z180_asci *a = &cpu->asci[i];

		a->cntla &= (uint8_t)~(ASCI_RE | ASCI_TE);
		a->stat = (uint8_t)((a->stat & (ASCI_RIE | ASCI_DCD0 | ASCI_TIE)) | ASCI_TDRE);
		a->txBusy = false;
		a->rxBusy = false;
	}
	cpu->cntr &= (uint8_t)~(CSIO_EF | CSIO_RE | CSIO_TE);
}

void z180_ioReset(struct z180 *cpu)
{
	for (unsigned i = 0; i < 2; ++i) {
		struct z180_asci *a = &cpu->asci[i];

		a->cntla = (i == 0) ? 0x10 : 0;
		a->cntlb = 0x07;
		a->stat = ASCI_TDRE;
		a->txBusy = false;
		a->rxBusy = false;
		a->rxLeft = 0;
		cpu->prt[i] = (struct z180_prt){ .tmdr = 0xffff, .rldr = 0xffff };
		cpu->dreqEdge[i] = false;
		cpu->dreqSampled[i] = false;
	}
	if (cpu->dcd0) {
		cpu->asci[0].stat &= (uint8_t)~ASCI_DCD0;
	}
	else {
		cpu->asci[0].stat |= ASCI_DCD0;
	}

	cpu->tcr = 0;
	cpu->cntr = 0x07;
	cpu->dstat = 0;
	cpu->dmode = 0;
	cpu->dcntl = 0xf0;
	cpu->il = 0;
	cpu->itc = 0x01;
	cpu->rcr = 0xc0;
	cpu->cbr = 0;
	cpu->bbr = 0;
	cpu->cbar = 0xf0;
	cpu->omcr = 0xe0;
	cpu->icr = 0;
	cpu->frc = 0xff;
	cpu->prescaler = 0;
	cpu->memCycles = 6;
	z180_updateDma(cpu);
}

static uint32_t asci_bitCycles(const struct z180_asci *a)
{
	unsigned ss = a->cntlb & ASCI_SS;

	if (ss == ASCI_SS) {
		return 0;
	}

	return ((a->cntlb & ASCI_PS) ? 30u : 10u) * ((a->cntlb & ASCI_DR) ? 64u : 16u) << ss;
}

static int32_t asci_charCycles(const struct z180_asci *a)
{
	unsigned bits = 9; /* start, 7 bits of data, stop */

	bits += (a->cntla & ASCI_8BIT) ? 1 : 0;
	bits += (a->cntla & ASCI_STOP) ? 1 : 0;
	bits += (a->cntlb & ASCI_MP) || (a->cntla & ASCI_PAR) ? 1 : 0;

	return (int32_t)(bits * asci_bitCycles(a));
}

unsigned z180_baud(const struct z180 *cpu, unsigned channel, unsigned hz)
{
	uint32_t cycles = asci_bitCycles(&cpu->asci[channel]);

	return (cycles == 0) ? 0 : (hz + cycles / 2) / cycles;
}

static void asci_tick(struct z180 *cpu, unsigned channel, int32_t cycles)
{
	struct z180_asci *a = &cpu->asci[channel];
	uint8_t mask = (a->cntla & ASCI_8BIT) ? 0xff : 0x7f;

	if (a->cntla & ASCI_TE) {
		if (a->txBusy) {
			a->txLeft -= cycles;
			if (a->txLeft <= 0) {
				a->txBusy = false;
				if (cpu->bus.tx != NULL) {
					cpu->bus.tx(cpu->bus.ctx, channel, a->tsr);
				}
			}
		}
		if (!a->txBusy && !(a->stat & ASCI_TDRE) && asci_bitCycles(a) != 0) {
			a->tsr = a->tdr & mask;
			a->stat |= ASCI_TDRE;
			a->txBusy = true;
			/* Keep the exact pace of characters sent one after another */
			a->txLeft = asci_charCycles(a) + ((a->txLeft < 0) ? a->txLeft : 0);
		}
		if (!a->txBusy) {
			a->txLeft = 0;
		}
	}

	if ((a->cntla & ASCI_RE) && (channel != 0 || cpu->dcd0)) {
		a->rxLeft -= cycles;
		if (a->rxLeft > 0) {
			return;
		}
		if (a->rxBusy) {
			a->rxBusy = false;
			if (a->stat & ASCI_RDRF) {
				a->stat |= ASCI_OVRN;
			}
			else {
				a->rdr = a->rsr & mask;
				a->stat |= ASCI_RDRF;
			}
		}
		if (asci_bitCycles(a) != 0 && cpu->bus.rx != NULL && cpu->bus.rx(cpu->bus.ctx, channel, &a->rsr)) {
			a->rxBusy = true;
			a->rxLeft += asci_charCycles(a);
		}
		else {
			a->rxLeft = ASCI_IDLE_POLL;
		}
	}
}

static void prt_tick(struct z180 *cpu, unsigned channel)
{
	struct z180_prt *t = &cpu->prt[channel];

	if (!(cpu->tcr & (1u << channel))) {
		return;
	}
	if (t->tmdr == 0) {
		t->tmdr = t->rldr;
	}
	else if (--t->tmdr == 0) {
		cpu->tcr |= (uint8_t)(0x40u << channel);
		t->tcrRead = false;
	}
}

void z180_ioTick(struct z180 *cpu, unsigned cycles)
{
	cpu->prescaler += cycles;
	while (cpu->prescaler >= 20) {
		cpu->prescaler -= 20;
		cpu->frc -= 2; /* counts every 10 cycles */
		if ((cpu->tcr & 3) && !(cpu->icr & ICR_IOSTP)) {
			prt_tick(cpu, 0);
			prt_tick(cpu, 1);
		}
	}

	if (cpu->icr & ICR_IOSTP) {
		return;
	}

	asci_tick(cpu, 0, (int32_t)cycles);
	asci_tick(cpu, 1, (int32_t)cycles);

	if ((cpu->cntr & (CSIO_TE | CSIO_RE)) && (cpu->cntr & CSIO_SS) != CSIO_SS) {
		cpu->csioLeft -= (int32_t)cycles;
		if (cpu->csioLeft <= 0) {
			if (cpu->cntr & CSIO_RE) {
				cpu->trdr = 0xff; /* RXS isn't connected */
			}
			cpu->cntr &= (uint8_t)~(CSIO_TE | CSIO_RE);
			cpu->cntr |= CSIO_EF;
		}
	}
}

enum z180_irq z180_pending(const struct z180 *cpu)
{
	if (cpu->nmi) {
		return z180_irqNmi;
	}
	if (cpu->int0 && (cpu->itc & 0x01)) {
		return z180_irqInt0;
	}
	if (cpu->int1 && (cpu->itc & 0x02)) {
		return z180_irqInt1;
	}
	if (cpu->int2 && (cpu->itc & 0x04)) {
		return z180_irqInt2;
	}
	if ((cpu->tcr & 0x50) == 0x50) {
		return z180_irqPrt0;
	}
	if ((cpu->tcr & 0xa0) == 0xa0) {
		return z180_irqPrt1;
	}
	if ((cpu->dstat & (DMA_DE0 | DMA_DIE0)) == DMA_DIE0) {
		return z180_irqDma0;
	}
	if ((cpu->dstat & (DMA_DE1 | DMA_DIE1)) == DMA_DIE1) {
		return z180_irqDma1;
	}
	if ((cpu->cntr & (CSIO_EF | CSIO_EIE)) == (CSIO_EF | CSIO_EIE)) {
		return z180_irqCsio;
	}
	for (unsigned i = 0; i < 2; ++i) {
		uint8_t stat = z180_peekRegister(cpu, z180_STAT0 + i);

		if (((stat & ASCI_RIE) && (stat & (ASCI_RDRF | ASCI_OVRN | ASCI_PE | ASCI_FE))) ||
				((stat & ASCI_RIE) && i == 0 && (stat & ASCI_DCD0)) ||
				((stat & ASCI_TIE) && (stat & ASCI_TDRE))) {
			return z180_irqAsci0 + i;
		}
	}

	return z180_irqNone;
}

/* ---------- DMA ---------- */

void z180_setDreq(struct z180 *cpu, unsigned channel, bool active)
{
	if (active && !cpu->dreq[channel]) {
		cpu->dreqEdge[channel] = true;
	}
	cpu->dreq[channel] = active;
}

static bool dma_isMemory0(const struct z180 *cpu)
{
	return (cpu->dmode & 0x30) != 0x30 && (cpu->dmode & 0x0c) != 0x0c;
}

static bool dma_request0(const struct z180 *cpu)
{
	bool in = (cpu->dmode & 0x0c) == 0x0c;
	unsigned select;

	if ((cpu->dstat & (DMA_DE0 | DMA_DME)) != (DMA_DE0 | DMA_DME)) {
		return false;
	}
	if (dma_isMemory0(cpu)) {
		return true;
	}

	select = ((in ? cpu->sar0 : cpu->dar0) >> 16) & 3;
	if (select == 0) {
		return cpu->dreqSampled[0];
	}
	if (select == 3) {
		return false;
	}

	return (z180_peekRegister(cpu, z180_STAT0 + select - 1) & (in ? ASCI_RDRF : ASCI_TDRE)) != 0;
}

static bool dma_request1(const struct z180 *cpu)
{
	return (cpu->dstat & (DMA_DE1 | DMA_DME)) == (DMA_DE1 | DMA_DME) && cpu->dreqSampled[1];
}

static void dma_advance(struct z180 *cpu, uint32_t *addr, unsigned mode)
{
	uint32_t old = *addr;

	if (mode == 0) {
		*addr = (*addr + 1) & 0xfffff;
	}
	else if (mode == 1) {
		*addr = (*addr - 1) & 0xfffff;
	}
	if ((old ^ *addr) & 0x10000) {
		z180_tick(cpu, 1);
	}
}

static void dma_transfer0(struct z180 *cpu)
{
	unsigned src = (cpu->dmode >> 2) & 3, dst = (cpu->dmode >> 4) & 3;
	uint8_t data;

	cpu->dreqSampled[0] = false;
	data = (src == 3) ? z180_busIn(cpu, (uint16_t)cpu->sar0) :
		z180_busRead(cpu, Z180_NO_ADDRESS, cpu->sar0);
	dma_advance(cpu, &cpu->sar0, src);
	if (dst == 3) {
		z180_busOut(cpu, (uint16_t)cpu->dar0, data);
	}
	else {
		z180_busWrite(cpu, Z180_NO_ADDRESS, cpu->dar0, data);
	}
	dma_advance(cpu, &cpu->dar0, dst);
	if (--cpu->bcr[0] == 0) {
		cpu->dstat &= (uint8_t)~DMA_DE0;
	}
}

static void dma_transfer1(struct z180 *cpu)
{
	unsigned mode = cpu->dcntl & 3;

	cpu->dreqSampled[1] = false;
	if (mode & 2) {
		z180_busWrite(cpu, Z180_NO_ADDRESS, cpu->mar1, z180_busIn(cpu, cpu->iar1));
	}
	else {
		z180_busOut(cpu, cpu->iar1, z180_busRead(cpu, Z180_NO_ADDRESS, cpu->mar1));
	}
	dma_advance(cpu, &cpu->mar1, mode & 1);
	if (--cpu->bcr[1] == 0) {
		cpu->dstat &= (uint8_t)~DMA_DE1;
	}
}

void z180_dma(struct z180 *cpu)
{
	bool memory;

	do {
		if (dma_request0(cpu)) {
			memory = dma_isMemory0(cpu);
			dma_transfer0(cpu);
			if (memory && !(cpu->dmode & 0x02)) {
				break; /* cycle steal */
			}
		}
		else if (dma_request1(cpu)) {
			dma_transfer1(cpu);
		}
		else {
			break;
		}
	} while (!cpu->nmi);

	z180_updateDma(cpu);
}

/* ---------- Registers ---------- */

uint8_t z180_peekRegister(const struct z180 *cpu, unsigned reg)
{
	const struct z180_asci *a = &cpu->asci[reg & 1];
	const struct z180_prt *t = &cpu->prt[(reg >= z180_TMDR1L) ? 1 : 0];
	bool ctsHigh;

	reg &= 0x3f;
	ctsHigh = !a->cts && ((reg & 1) == 0 || (a->stat & ASCI_CTSE));

	switch (reg) {
		case z180_CNTLA0:
		case z180_CNTLA1:
			/* The multiprocessor bit is received as 1, because the host sends the stop bit there */
			return (uint8_t)(a->cntla | ASCI_EFR);
		case z180_CNTLB0:
		case z180_CNTLB1:
			return (uint8_t)((a->cntlb & ~ASCI_PS) | (ctsHigh ? ASCI_PS : 0));
		case z180_STAT0:
		case z180_STAT1:
			return (uint8_t)(a->stat & ~(ctsHigh ? ASCI_TDRE : 0));
		case z180_TDR0:
		case z180_TDR1:
			return a->tdr;
		case z180_RDR0:
		case z180_RDR1:
			return a->rdr;
		case z180_CNTR:
			return cpu->cntr | 0x08;
		case z180_TRDR:
			return cpu->trdr;
		case z180_TMDR0L:
		case z180_TMDR1L:
			return (uint8_t)t->tmdr;
		case z180_TMDR0H:
		case z180_TMDR1H:
			return (uint8_t)(t->tmdr >> 8);
		case z180_RLDR0L:
		case z180_RLDR1L:
			return (uint8_t)t->rldr;
		case z180_RLDR0H:
		case z180_RLDR1H:
			return (uint8_t)(t->rldr >> 8);
		case z180_TCR:
			return cpu->tcr;
		case z180_FRC:
			return (uint8_t)(cpu->frc - ((cpu->prescaler >= 10) ? 1 : 0));
		case z180_SAR0L:
			return (uint8_t)cpu->sar0;
		case z180_SAR0H:
			return (uint8_t)(cpu->sar0 >> 8);
		case z180_SAR0B:
			return (uint8_t)(0xf0 | cpu->sar0 >> 16);
		case z180_DAR0L:
			return (uint8_t)cpu->dar0;
		case z180_DAR0H:
			return (uint8_t)(cpu->dar0 >> 8);
		case z180_DAR0B:
			return (uint8_t)(0xf0 | cpu->dar0 >> 16);
		case z180_BCR0L:
			return (uint8_t)cpu->bcr[0];
		case z180_BCR0H:
			return (uint8_t)(cpu->bcr[0] >> 8);
		case z180_MAR1L:
			return (uint8_t)cpu->mar1;
		case z180_MAR1H:
			return (uint8_t)(cpu->mar1 >> 8);
		case z180_MAR1B:
			return (uint8_t)(0xf0 | cpu->mar1 >> 16);
		case z180_IAR1L:
			return (uint8_t)cpu->iar1;
		case z180_IAR1H:
			return (uint8_t)(cpu->iar1 >> 8);
		case z180_BCR1L:
			return (uint8_t)cpu->bcr[1];
		case z180_BCR1H:
			return (uint8_t)(cpu->bcr[1] >> 8);
		case z180_DSTAT:
			return cpu->dstat | 0x32;
		case z180_DMODE:
			return cpu->dmode | 0xc1;
		case z180_DCNTL:
			return cpu->dcntl;
		case z180_IL:
			return cpu->il;
		case z180_ITC:
			return cpu->itc | 0x38;
		case z180_RCR:
			return cpu->rcr | 0x3c;
		case z180_CBR:
			return cpu->cbr;
		case z180_BBR:
			return cpu->bbr;
		case z180_CBAR:
			return cpu->cbar;
		case z180_OMCR:
			return cpu->omcr | 0x5f;
		case z180_ICR:
			return cpu->icr | 0x1f;
		default:
			return 0xff;
	}
}

uint8_t z180_ioRead(struct z180 *cpu, unsigned reg)
{
	struct z180_prt *t = &cpu->prt[(reg >= z180_TMDR1L) ? 1 : 0];
	unsigned channel = (reg >= z180_TMDR1L) ? 1 : 0;
	uint8_t data = z180_peekRegister(cpu, reg);

	switch (reg) {
		case z180_STAT0:
			if (cpu->dcd0) {
				cpu->asci[0].stat &= (uint8_t)~ASCI_DCD0;
			}
			break;
		case z180_RDR0:
		case z180_RDR1:
			cpu->asci[reg & 1].stat &= (uint8_t)~ASCI_RDRF;
			break;
		case z180_TRDR:
			cpu->cntr &= (uint8_t)~CSIO_EF;
			break;
		case z180_TCR:
			cpu->prt[0].tcrRead = true;
			cpu->prt[1].tcrRead = true;
			break;
		case z180_TMDR0L:
		case z180_TMDR1L:
			t->latch = (uint8_t)(t->tmdr >> 8);
			break;
		case z180_TMDR0H:
		case z180_TMDR1H:
			/* While counting it's the value from the moment when the low byte was read */
			if (cpu->tcr & (1u << channel)) {
				data = t->latch;
			}
			break;
		default:
			break;
	}
	if ((reg | 1) == z180_TMDR0H || (reg | 1) == z180_TMDR1H) {
		if (t->tcrRead) {
			t->tcrRead = false;
			cpu->tcr &= (uint8_t)~(0x40u << channel);
		}
	}

	return data;
}

static uint32_t setByte(uint32_t value, unsigned byte, uint8_t data)
{
	return (value & ~(0xffu << (8 * byte))) | (uint32_t)data << (8 * byte);
}

static void asci_writeControl(struct z180_asci *a, uint8_t data)
{
	if (!(data & ASCI_EFR)) {
		a->stat &= (uint8_t)~(ASCI_OVRN | ASCI_PE | ASCI_FE);
	}
	if (!(data & ASCI_TE)) {
		a->txBusy = false;
	}
	if (!(data & ASCI_RE)) {
		a->rxBusy = false;
		a->rxLeft = 0;
	}
	a->cntla = data;
}

void z180_writeRegister(struct z180 *cpu, unsigned reg, uint8_t data)
{
	struct z180_asci *a = &cpu->asci[reg & 1];
	struct z180_prt *t = &cpu->prt[(reg >= z180_TMDR1L) ? 1 : 0];

	reg &= 0x3f;

	switch (reg) {
		case z180_CNTLA0:
		case z180_CNTLA1:
			if (cpu->icr & ICR_IOSTP) {
				data &= (uint8_t)~(ASCI_RE | ASCI_TE);
			}
			asci_writeControl(a, data);
			break;
		case z180_CNTLB0:
		case z180_CNTLB1:
			a->cntlb = data;
			break;
		case z180_STAT0:
			a->stat = (uint8_t)((a->stat & ~(ASCI_RIE | ASCI_TIE)) | (data & (ASCI_RIE | ASCI_TIE)));
			break;
		case z180_STAT1:
			a->stat = (uint8_t)((a->stat & ~(ASCI_RIE | ASCI_CTSE | ASCI_TIE)) |
				(data & (ASCI_RIE | ASCI_CTSE | ASCI_TIE)));
			break;
		case z180_TDR0:
		case z180_TDR1:
			a->tdr = data;
			a->stat &= (uint8_t)~ASCI_TDRE;
			break;
		case z180_RDR0:
		case z180_RDR1:
			if (!(a->stat & ASCI_RDRF)) {
				a->rdr = data;
			}
			break;
		case z180_CNTR:
			if ((data & ~cpu->cntr) & (CSIO_TE | CSIO_RE)) {
				cpu->csioLeft = (int32_t)(8 * (20u << (data & CSIO_SS)));
				cpu->cntr &= (uint8_t)~CSIO_EF;
			}
			cpu->cntr = (uint8_t)((cpu->cntr & CSIO_EF) | (data & 0x77));
			break;
		case z180_TRDR:
			cpu->trdr = data;
			cpu->cntr &= (uint8_t)~CSIO_EF;
			break;
		case z180_TMDR0L:
		case z180_TMDR1L:
			t->tmdr = (uint16_t)setByte(t->tmdr, 0, data);
			break;
		case z180_TMDR0H:
		case z180_TMDR1H:
			t->tmdr = (uint16_t)setByte(t->tmdr, 1, data);
			break;
		case z180_RLDR0L:
		case z180_RLDR1L:
			t->rldr = (uint16_t)setByte(t->rldr, 0, data);
			break;
		case z180_RLDR0H:
		case z180_RLDR1H:
			t->rldr = (uint16_t)setByte(t->rldr, 1, data);
			break;
		case z180_TCR:
			cpu->tcr = (uint8_t)((cpu->tcr & 0xc0) | (data & 0x3f));
			break;
		case z180_SAR0L:
		case z180_SAR0H:
		case z180_SAR0B:
			cpu->sar0 = setByte(cpu->sar0, reg - z180_SAR0L, data) & 0xfffff;
			break;
		case z180_DAR0L:
		case z180_DAR0H:
		case z180_DAR0B:
			cpu->dar0 = setByte(cpu->dar0, reg - z180_DAR0L, data) & 0xfffff;
			break;
		case z180_BCR0L:
		case z180_BCR0H:
			cpu->bcr[0] = (uint16_t)setByte(cpu->bcr[0], reg - z180_BCR0L, data);
			break;
		case z180_MAR1L:
		case z180_MAR1H:
		case z180_MAR1B:
			cpu->mar1 = setByte(cpu->mar1, reg - z180_MAR1L, data) & 0xfffff;
			break;
		case z180_IAR1L:
		case z180_IAR1H:
			cpu->iar1 = (uint16_t)setByte(cpu->iar1, reg - z180_IAR1L, data);
			break;
		case z180_BCR1L:
		case z180_BCR1H:
			cpu->bcr[1] = (uint16_t)setByte(cpu->bcr[1], reg - z180_BCR1L, data);
			break;
		case z180_DSTAT:
			if (!(data & DMA_DWE1)) {
				cpu->dstat = (uint8_t)((cpu->dstat & ~DMA_DE1) | (data & DMA_DE1));
				cpu->dstat |= (data & DMA_DE1) ? DMA_DME : 0;
			}
			if (!(data & DMA_DWE0)) {
				cpu->dstat = (uint8_t)((cpu->dstat & ~DMA_DE0) | (data & DMA_DE0));
				cpu->dstat |= (data & DMA_DE0) ? DMA_DME : 0;
			}
			cpu->dstat = (uint8_t)((cpu->dstat & ~(DMA_DIE0 | DMA_DIE1)) | (data & (DMA_DIE0 | DMA_DIE1)));
			z180_updateDma(cpu);
			for (unsigned i = 0; i < 2; ++i) {
				if (!(data & (DMA_DWE0 << i))) {
					/* The edge isn't used up, when the transfer hasn't started */
					cpu->dreqEdge[i] = cpu->dreqEdge[i] || (cpu->dreqSampled[i] && (cpu->dcntl & (0x04u << i)));
					cpu->dreqSampled[i] = false;
				}
			}
			z180_sampleDreq(cpu);
			break;
		case z180_DMODE:
			cpu->dmode = data & 0x3e;
			break;
		case z180_DCNTL:
			cpu->dcntl = data;
			cpu->memCycles = 3u + (data >> 6);
			break;
		case z180_IL:
			cpu->il = data & 0xe0;
			break;
		case z180_ITC:
			/* TRAP can be only cleared, UFO is read only */
			cpu->itc = (uint8_t)((cpu->itc & 0x40) | (cpu->itc & data & 0x80) | (data & 0x07));
			break;
		case z180_RCR:
			cpu->rcr = data & 0xc3;
			break;
		case z180_CBR:
			cpu->cbr = data;
			break;
		case z180_BBR:
			cpu->bbr = data;
			break;
		case z180_CBAR:
			cpu->cbar = data;
			break;
		case z180_OMCR:
			cpu->omcr = data & 0xa0;
			if (!(data & 0x40)) {
				cpu->m1Temporary = true;
			}
			break;
		case z180_ICR:
			cpu->icr = data & 0xe0;
			if (cpu->icr & ICR_IOSTP) {
				z180_ioStop(cpu);
			}
			break;
		default:
			break;
	}
}

const char *z180_registerName(unsigned reg)
{
	static const char *const names[64] = {
		[z180_CNTLA0] = "CNTLA0", [z180_CNTLA1] = "CNTLA1", [z180_CNTLB0] = "CNTLB0", [z180_CNTLB1] = "CNTLB1",
		[z180_STAT0] = "STAT0", [z180_STAT1] = "STAT1", [z180_TDR0] = "TDR0", [z180_TDR1] = "TDR1",
		[z180_RDR0] = "RDR0", [z180_RDR1] = "RDR1", [z180_CNTR] = "CNTR", [z180_TRDR] = "TRDR",
		[z180_TMDR0L] = "TMDR0L", [z180_TMDR0H] = "TMDR0H", [z180_RLDR0L] = "RLDR0L", [z180_RLDR0H] = "RLDR0H",
		[z180_TCR] = "TCR",
		[z180_TMDR1L] = "TMDR1L", [z180_TMDR1H] = "TMDR1H", [z180_RLDR1L] = "RLDR1L", [z180_RLDR1H] = "RLDR1H",
		[z180_FRC] = "FRC",
		[z180_SAR0L] = "SAR0L", [z180_SAR0H] = "SAR0H", [z180_SAR0B] = "SAR0B",
		[z180_DAR0L] = "DAR0L", [z180_DAR0H] = "DAR0H", [z180_DAR0B] = "DAR0B",
		[z180_BCR0L] = "BCR0L", [z180_BCR0H] = "BCR0H",
		[z180_MAR1L] = "MAR1L", [z180_MAR1H] = "MAR1H", [z180_MAR1B] = "MAR1B",
		[z180_IAR1L] = "IAR1L", [z180_IAR1H] = "IAR1H", [z180_BCR1L] = "BCR1L", [z180_BCR1H] = "BCR1H",
		[z180_DSTAT] = "DSTAT", [z180_DMODE] = "DMODE", [z180_DCNTL] = "DCNTL",
		[z180_IL] = "IL", [z180_ITC] = "ITC", [z180_RCR] = "RCR",
		[z180_CBR] = "CBR", [z180_BBR] = "BBR", [z180_CBAR] = "CBAR",
		[z180_OMCR] = "OMCR", [z180_ICR] = "ICR"
	};

	return names[reg & 0x3f];
}
