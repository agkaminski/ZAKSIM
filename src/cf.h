/* ZAKSIM - CompactFlash card in the True IDE mode */

#ifndef ZAKSIM_CF_H_
#define ZAKSIM_CF_H_

#include <stdbool.h>
#include <stdint.h>

#include "image.h"

#define CF_MULTIPLE 16 /* the biggest block of READ and WRITE MULTIPLE */

struct cf {
	struct image image;
	unsigned defaultCylinders;
	unsigned cylinders, heads, spt;

	/* Task file */
	uint8_t feature, error, count, status, device;
	uint8_t lba[3];
	uint8_t command;

	bool bits8;        /* data register is 8 bits wide */
	unsigned multiple; /* 0 - disabled */
	bool irq;

	/* Data transfer */
	bool write;        /* from the computer */
	uint32_t address;
	unsigned left;     /* sectors, including the ones in the buffer */
	unsigned length;   /* bytes in the buffer */
	unsigned position;
	bool sectorData;   /* the buffer is a part of the card, not a special block */
	uint8_t buffer[CF_MULTIPLE * IMAGE_SECTOR];

	uint32_t busy; /* CPU clock cycles until the end of the operation, 0 - not busy */
	uint32_t led;  /* and to the end of the light */
};

void cf_init(struct cf *cf);

void cf_reset(struct cf *cf);

/* The card has finished its operation */
void cf_done(struct cf *cf);

static inline void cf_tick(struct cf *cf, unsigned cycles)
{
	cf->led = (cf->led > cycles) ? cf->led - cycles : 0;
	if (cf->busy != 0) {
		if (cf->busy > cycles) {
			cf->busy -= cycles;
		}
		else {
			cf->busy = 0;
			cf_done(cf);
		}
	}
}

/* Task file registers, selected by CS0. The bus floats without a card. */
uint8_t cf_read(struct cf *cf, unsigned addr);
void cf_write(struct cf *cf, unsigned addr, uint8_t data);

/* Read without side effects */
uint8_t cf_peek(const struct cf *cf, unsigned addr);

bool cf_insert(struct cf *cf, const char *path, bool readOnly, char *error, unsigned errorSize);

void cf_eject(struct cf *cf);

#endif /* ZAKSIM_CF_H_ */
