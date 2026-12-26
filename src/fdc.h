/* ZAKSIM - 82077AA or PC8477B floppy disk controller with two 3.5" drives */

#ifndef ZAKSIM_FDC_H_
#define ZAKSIM_FDC_H_

#include <stdbool.h>
#include <stdint.h>

#include "image.h"

#define FDC_DRIVES 2
#define FDC_FIFO   16

enum fdc_chip { fdc_82077aa, fdc_pc8477b };

struct fdc_drive {
	struct image image;
	unsigned tracks, spt; /* geometry of the disk, it always has 2 sides */
	unsigned rate;        /* data rate code of the disk */
	unsigned track;       /* position of heads */
	bool changed;         /* disk change latch */
};

enum fdc_state {
	fdc_idle,
	fdc_command,
	fdc_step,    /* implied seek */
	fdc_find,    /* look for the sector */
	fdc_data,    /* bytes pass under the head */
	fdc_drain,   /* wait until the FIFO is read */
	fdc_result
};

struct fdc {
	struct fdc_drive drive[FDC_DRIVES];

	enum fdc_chip chip; /* may be changed after fdc_init */

	uint8_t dor, tdr, rate;

	/* CONFIGURE, SPECIFY and others */
	bool impliedSeek, fifoOff, pollOff, lock;
	uint8_t threshold, precomp, perpendicular;
	uint8_t stepRate, headUnload, headLoad;
	bool nonDma;
	bool nonBurst, fifoReadOff, fifoWriteOff; /* MODE of PC8477B */
	uint8_t eot;

	enum fdc_state state;
	uint8_t command[9];
	unsigned commandLength, commandPos;
	uint8_t result[10];
	unsigned resultLength, resultPos;

	uint8_t track[4]; /* where the controller thinks heads are */
	struct {
		bool active;
		bool recalibrate;
		int steps; /* negative - out */
		uint64_t at;
	} seek[4];
	uint8_t pending[4]; /* ST0 for SENSE INTERRUPT, 0 - none */

	bool irq; /* result phase or a finished seek */
	bool request; /* FIFO needs service */
	uint64_t intHigh; /* INT is still active until this time, after it was cleared */
	uint64_t intLow;  /* and then it's inactive until this one, even if there is a reason */

	uint8_t fifo[FDC_FIFO];
	unsigned fifoHead, fifoCount;

	/* The executed command */
	uint8_t st1, st2;
	unsigned cylinder, head, sector;
	unsigned position;   /* in the sector */
	unsigned hostLeft;   /* bytes that the CPU can still write */
	unsigned remaining;  /* sectors left, FORMAT and VERIFY */
	bool scanEqual, scanMet;
	uint8_t buffer[IMAGE_SECTOR];
	uint64_t at;

	/* In 1/125 of the CPU clock cycle, there is a whole number of them in a byte */
	uint64_t now, next;
	uint64_t resetAt;
	uint64_t motorStart[FDC_DRIVES];
};

void fdc_init(struct fdc *fdc);

void fdc_reset(struct fdc *fdc);

void fdc_run(struct fdc *fdc);

/* Advance by CPU clock cycles */
static inline void fdc_tick(struct fdc *fdc, unsigned cycles)
{
	fdc->now += cycles * 125u;
	if (fdc->now >= fdc->next) {
		fdc_run(fdc);
	}
}

uint8_t fdc_read(struct fdc *fdc, unsigned addr);
void fdc_write(struct fdc *fdc, unsigned addr, uint8_t data);

/* Read without side effects */
uint8_t fdc_peek(const struct fdc *fdc, unsigned addr);

/* Outputs, true - active. INT is as it was the given time ago (in units of now), which
 * is for what is connected to it and has its own delay. */
bool fdc_int(const struct fdc *fdc, unsigned ago);
bool fdc_drq(const struct fdc *fdc);

/* The drive is selected and its LED is on */
bool fdc_led(const struct fdc *fdc, unsigned drive);

bool fdc_insert(struct fdc *fdc, unsigned drive, const char *path, bool readOnly, char *error, unsigned errorSize);

void fdc_eject(struct fdc *fdc, unsigned drive);

#endif /* ZAKSIM_FDC_H_ */
