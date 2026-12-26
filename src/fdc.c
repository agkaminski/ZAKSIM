/* ZAKSIM - 82077AA and PC8477B floppy disk controllers
 *
 * The chip works in the AT mode. TC and DACK aren't connected in the computer, so
 * every transfer ends with the last sector of the command and End of Cylinder in ST1.
 * In the DMA mode of the chip only DACK selects the FIFO, so no data can be transferred
 * then. DMA of Z180 has to use the non-DMA mode, with INT as the request.
 *
 * Disks spin: sectors are found when they come under the head, a byte is transferred
 * every 16 us (high density) and a program that is too slow gets an overrun. */

#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "fdc.h"

#define UNITS_PER_MS (6144u * 125u)

#define NEVER UINT64_MAX

/* Nanoseconds in units of time */
#define NS(ns) ((ns) * 768u / 1000)

/* Registers are accessed at the end of the machine cycle, but RD and WR end 25 ns after the
 * falling edge of the clock in T3 */
#define STROBE_AGO (125u / 2 - NS(25))

#define NONBURST_PULSE NS(350) /* 300-400 ns */

/* Layout of a sector on the disk, in bytes */
#define TRACK_GAP    146 /* from the index hole to the first sector */
#define SECTOR_DATA  60  /* from its beginning to the data */
#define SECTOR_BYTES 574 /* without the gap */
#define SECTOR_LONG  682

#define DOR_RESET 0x04
#define DOR_DMA   0x08

#define MSR_RQM  0x80
#define MSR_DIO  0x40
#define MSR_NDMA 0x20
#define MSR_BUSY 0x10

#define ST0_ABNORMAL 0x40
#define ST0_INVALID  0x80
#define ST0_SEEK     0x20
#define ST0_CHECK    0x10

#define ST1_END      0x80
#define ST1_OVERRUN  0x10
#define ST1_NO_DATA  0x04
#define ST1_READONLY 0x02
#define ST1_MISSING  0x01

#define ST2_CONTROL   0x40
#define ST2_CYLINDER  0x10
#define ST2_EQUAL     0x08
#define ST2_UNMET     0x04

/* Commands, without MT, MFM and SK */
enum {
	cmd_readTrack = 0x02, cmd_specify, cmd_senseDrive, cmd_write, cmd_read, cmd_recalibrate, cmd_senseInterrupt,
	cmd_writeDeleted, cmd_readId, cmd_readDeleted = 0x0c, cmd_format, cmd_dumpreg, cmd_seek, cmd_version,
	cmd_scanEqual, cmd_perpendicular, cmd_configure, cmd_lock, cmd_verify = 0x16, cmd_scanLow = 0x19,
	cmd_scanHigh = 0x1d,
	cmd_mode = 0x01, cmd_nsc = 0x18 /* PC8477B */
};

/* Time of a byte for each data rate: 500, 300, 250 kb/s, 1 Mb/s */
static const unsigned fdc_byteUnits[4] = { 12288, 20480, 24576, 6144 };

static unsigned fdc_op(const struct fdc *fdc)
{
	return fdc->command[0] & 0x1f;
}

static void fdc_schedule(struct fdc *fdc)
{
	fdc->next = fdc->resetAt;
	if (fdc->at < fdc->next) {
		fdc->next = fdc->at;
	}
	for (unsigned i = 0; i < 4; ++i) {
		if (fdc->seek[i].active && fdc->seek[i].at < fdc->next) {
			fdc->next = fdc->seek[i].at;
		}
	}
}

/* ---------- Drives ---------- */

/* The drive is chosen by DOR, the one in the command is only a number */
static struct fdc_drive *fdc_selected(struct fdc *fdc)
{
	unsigned drive = fdc->dor & 3;

	return (drive < FDC_DRIVES) ? &fdc->drive[drive] : NULL;
}

static bool fdc_motor(const struct fdc *fdc, unsigned drive)
{
	return (fdc->dor & (0x10u << drive)) != 0;
}

/* The selected drive if its disk is spinning */
static struct fdc_drive *fdc_spinning(struct fdc *fdc)
{
	struct fdc_drive *drive = fdc_selected(fdc);

	return (drive != NULL && fdc_motor(fdc, fdc->dor & 3) && image_isOpen(&drive->image)) ? drive : NULL;
}

static void drive_step(struct fdc_drive *drive, int direction)
{
	if (drive == NULL) {
		return;
	}
	if (direction > 0 && drive->track < 81) {
		++drive->track;
	}
	else if (direction < 0 && drive->track > 0) {
		--drive->track;
	}
	if (image_isOpen(&drive->image)) {
		drive->changed = false;
	}
}

bool fdc_led(const struct fdc *fdc, unsigned drive)
{
	return (fdc->dor & 3) == drive;
}

bool fdc_insert(struct fdc *fdc, unsigned drive, const char *path, bool readOnly, char *error, unsigned errorSize)
{
	static const struct {
		uint32_t sectors;
		uint8_t tracks, spt, rate;
	} formats[] = {
		{ 2880, 80, 18, 0 }, /* 1.44 MB */
		{ 1440, 80, 9, 2 },  /* 720 KB */
		{ 5760, 80, 36, 3 }, /* 2.88 MB */
		{ 3360, 80, 21, 0 }, /* 1.68 MB */
		{ 1600, 80, 10, 2 }, /* 800 KB */
	};
	struct fdc_drive *d = &fdc->drive[drive];
	struct image image;

	if (!image_open(&image, path, readOnly, error, errorSize)) {
		return false;
	}
	for (unsigned i = 0; i < sizeof(formats) / sizeof(formats[0]); ++i) {
		if (formats[i].sectors == image.sectors) {
			fdc_eject(fdc, drive);
			d->image = image;
			d->tracks = formats[i].tracks;
			d->spt = formats[i].spt;
			d->rate = formats[i].rate;
			return true;
		}
	}
	snprintf(error, errorSize, "%s: unknown format of a floppy disk (%u bytes)", path, image.sectors * IMAGE_SECTOR);
	image_close(&image);

	return false;
}

void fdc_eject(struct fdc *fdc, unsigned drive)
{
	image_close(&fdc->drive[drive].image);
	fdc->drive[drive].changed = true;
}

/* ---------- FIFO ---------- */

static bool fdc_isWrite(const struct fdc *fdc)
{
	switch (fdc_op(fdc)) {
		case cmd_write: case cmd_writeDeleted: case cmd_format:
		case cmd_scanEqual: case cmd_scanLow: case cmd_scanHigh:
			return true;
		default:
			return false;
	}
}

static bool fdc_noFifo(const struct fdc *fdc)
{
	return fdc->fifoOff || (fdc_isWrite(fdc) ? fdc->fifoWriteOff : fdc->fifoReadOff);
}

static unsigned fdc_fifoSize(const struct fdc *fdc)
{
	return fdc_noFifo(fdc) ? 1 : FDC_FIFO;
}

/* INT reacts to the end of RD or WR with a delay. Data sheets give only the longest one and
 * it's used here, because this is what the computer has to accept. */
static unsigned fdc_intDelay(const struct fdc *fdc)
{
	/* 82077: t13 and t21 = t5 + 125 ns, PC8477B: tRI and tWI */
	return (fdc->chip == fdc_82077aa) ? fdc_byteUnits[fdc->rate] / 64 + NS(125) : NS(55);
}

static bool fdc_intReason(const struct fdc *fdc)
{
	return fdc->irq || (fdc->nonDma && fdc->request);
}

/* The CPU has accessed the FIFO and INT was active before */
static void fdc_clearInt(struct fdc *fdc, bool data)
{
	fdc->intHigh = fdc->now - STROBE_AGO + fdc_intDelay(fdc);
	fdc->intLow = (data && fdc->nonBurst && !fdc_noFifo(fdc)) ? fdc->intHigh + NONBURST_PULSE : 0;
}

/* Once requested, the transfer goes on until the FIFO is empty or full */
static void fdc_updateRequest(struct fdc *fdc, bool flush)
{
	unsigned threshold = fdc_noFifo(fdc) ? 0 : fdc->threshold;

	if (fdc_isWrite(fdc)) {
		if (fdc->hostLeft == 0 || fdc->fifoCount == fdc_fifoSize(fdc)) {
			fdc->request = false;
		}
		else if (fdc->fifoCount <= threshold) {
			fdc->request = true;
		}
	}
	else {
		if (fdc->fifoCount == 0) {
			fdc->request = false;
		}
		else if (flush || fdc->fifoCount >= fdc_fifoSize(fdc) - threshold) {
			fdc->request = true;
		}
	}
}

static bool fifo_push(struct fdc *fdc, uint8_t data)
{
	if (fdc->fifoCount == fdc_fifoSize(fdc)) {
		return false;
	}
	fdc->fifo[(fdc->fifoHead + fdc->fifoCount) % FDC_FIFO] = data;
	++fdc->fifoCount;

	return true;
}

static bool fifo_pop(struct fdc *fdc, uint8_t *data)
{
	if (fdc->fifoCount == 0) {
		return false;
	}
	*data = fdc->fifo[fdc->fifoHead];
	fdc->fifoHead = (fdc->fifoHead + 1) % FDC_FIFO;
	--fdc->fifoCount;

	return true;
}

/* ---------- Execution ---------- */

static void fdc_setResult(struct fdc *fdc, unsigned length)
{
	fdc->state = fdc_result;
	fdc->resultLength = length;
	fdc->resultPos = 0;
	fdc->request = false;
	fdc->fifoCount = 0;
	fdc->at = NEVER;
}

/* End of a command that uses the disk */
static void fdc_finish(struct fdc *fdc)
{
	unsigned op = fdc_op(fdc);
	bool error = (fdc->st1 != 0) || (fdc->st2 & (ST2_CYLINDER | 0x23)) != 0;

	fdc->result[0] = (uint8_t)((error ? ST0_ABNORMAL : 0) | fdc->head << 2 | (fdc->command[1] & 3));
	fdc->result[1] = fdc->st1;
	fdc->result[2] = fdc->st2;
	fdc->result[3] = (uint8_t)fdc->cylinder;
	fdc->result[4] = (op == cmd_readId) ? (uint8_t)fdc->head : fdc->command[3];
	fdc->result[5] = (uint8_t)fdc->sector;
	fdc->result[6] = 2;
	if ((fdc->command[0] & 0x80) && op != cmd_readId && op != cmd_format) {
		fdc->result[4] = (uint8_t)fdc->head;
	}
	fdc_setResult(fdc, 7);
	fdc->irq = true;
}

static void fdc_fail(struct fdc *fdc, uint8_t st1, uint8_t st2)
{
	fdc->st1 |= st1;
	fdc->st2 |= st2;
	fdc_finish(fdc);
}

/* Where the disk is, in bytes from the index hole */
static unsigned fdc_trackBytes(const struct fdc_drive *drive)
{
	/* 300 rpm */
	return 200 * UNITS_PER_MS / fdc_byteUnits[drive->rate];
}

static unsigned fdc_angle(const struct fdc *fdc, const struct fdc_drive *drive)
{
	return (unsigned)((fdc->now - fdc->motorStart[fdc->dor & 3]) / fdc_byteUnits[drive->rate] %
		fdc_trackBytes(drive));
}

static unsigned fdc_sectorStart(const struct fdc_drive *drive, unsigned sector)
{
	unsigned stride = (fdc_trackBytes(drive) - TRACK_GAP) / drive->spt;

	return TRACK_GAP + (sector - 1) * ((stride > SECTOR_LONG) ? SECTOR_LONG : stride);
}

/* Bytes until the place on the track comes */
static unsigned fdc_distance(const struct fdc *fdc, const struct fdc_drive *drive, unsigned place)
{
	unsigned length = fdc_trackBytes(drive);

	return (place + length - fdc_angle(fdc, drive) - 1) % length + 1;
}

/* The first sector whose beginning will come under the head */
static unsigned fdc_nextSector(const struct fdc *fdc, const struct fdc_drive *drive)
{
	unsigned angle = fdc_angle(fdc, drive), sector = 1;

	while (sector <= drive->spt && fdc_sectorStart(drive, sector) <= angle) {
		++sector;
	}

	return (sector > drive->spt) ? 1 : sector;
}

static uint32_t fdc_lba(const struct fdc *fdc, const struct fdc_drive *drive, unsigned sector)
{
	return (drive->track * 2 + fdc->head) * drive->spt + sector - 1;
}

static void fdc_wait(struct fdc *fdc, uint64_t bytes, unsigned rate)
{
	fdc->at = fdc->now + bytes * fdc_byteUnits[rate];
}

/* Error after two rotations of the disk. The sector isn't there, so just wait. */
static void fdc_notFound(struct fdc *fdc, uint8_t st1, uint8_t st2)
{
	fdc->st1 = st1;
	fdc->st2 |= st2;
	fdc->state = fdc_drain;
	fdc->at = fdc->now + 400 * (uint64_t)UNITS_PER_MS;
}

/* Heads are in place, look for the sector */
static void fdc_startSector(struct fdc *fdc)
{
	struct fdc_drive *drive = fdc_spinning(fdc);
	unsigned op = fdc_op(fdc);

	fdc->state = fdc_find;
	if (drive == NULL) {
		/* No index pulses. The controller waits for them until it's reset. */
		fdc->at = fdc->now + UNITS_PER_MS;
		return;
	}
	if ((op == cmd_write || op == cmd_writeDeleted || op == cmd_format) && drive->image.readOnly) {
		fdc_fail(fdc, ST1_READONLY, 0);
		return;
	}

	if (op == cmd_format) {
		if (fdc->position == 0) {
			fdc_wait(fdc, fdc_distance(fdc, drive, 0) + TRACK_GAP, fdc->rate);
		}
		else {
			fdc_wait(fdc, 62u + 512 + fdc->command[4], fdc->rate);
		}
		return;
	}

	if (drive->rate != fdc->rate || !(fdc->command[0] & 0x40) || drive->track >= drive->tracks) {
		fdc_notFound(fdc, ST1_MISSING, 0);
		return;
	}

	if (op == cmd_readId) {
		fdc->sector = fdc_nextSector(fdc, drive);
		fdc->cylinder = drive->track;
		fdc_wait(fdc, fdc_distance(fdc, drive, fdc_sectorStart(drive, fdc->sector)) + 22, drive->rate);
		return;
	}

	if (fdc->cylinder != drive->track) {
		fdc_notFound(fdc, ST1_NO_DATA, ST2_CYLINDER);
		return;
	}
	if (op != cmd_readTrack && fdc->command[3] != (fdc->command[1] >> 2 & 1)) {
		fdc_notFound(fdc, ST1_NO_DATA, 0);
		return;
	}
	if (fdc->sector == 0 || fdc->sector > drive->spt || fdc->command[5] != 2) {
		fdc_notFound(fdc, ST1_NO_DATA, 0);
		return;
	}
	fdc_wait(fdc, fdc_distance(fdc, drive, fdc_sectorStart(drive, fdc->sector)) + SECTOR_DATA, drive->rate);
}

/* The transfer is over, but the FIFO may still have some data */
static void fdc_endTransfer(struct fdc *fdc)
{
	if (!fdc_isWrite(fdc) && fdc->fifoCount != 0) {
		fdc->state = fdc_drain;
		fdc->at = NEVER;
		fdc_updateRequest(fdc, true);
	}
	else {
		fdc_finish(fdc);
	}
}

/* Move to the next sector. Returns false after the last one. */
static bool fdc_advance(struct fdc *fdc, unsigned step)
{
	unsigned eot = fdc->command[6];

	if (fdc->sector + step <= eot && fdc->sector != eot) {
		fdc->sector += step;
		return true;
	}
	fdc->sector = 1;
	if ((fdc->command[0] & 0x80) && fdc->head == 0) {
		fdc->head = 1;
		fdc->command[3] ^= 1;
		fdc->command[1] ^= 4;
		return true;
	}
	if (fdc->command[0] & 0x80) {
		fdc->head = 0;
	}
	++fdc->cylinder;

	return false;
}

static void fdc_scanByte(struct fdc *fdc, uint8_t disk, uint8_t host)
{
	if (disk == host || host == 0xff || disk == 0xff) {
		return;
	}
	/* The first difference decides */
	if (fdc->scanEqual) {
		fdc->scanMet = (fdc_op(fdc) == cmd_scanLow) ? (disk < host) :
			(fdc_op(fdc) == cmd_scanHigh && disk > host);
	}
	fdc->scanEqual = false;
}

static void fdc_endSector(struct fdc *fdc, struct fdc_drive *drive)
{
	unsigned op = fdc_op(fdc);

	switch (op) {
		case cmd_write:
		case cmd_writeDeleted:
			if (!image_write(&drive->image, fdc_lba(fdc, drive, fdc->sector), fdc->buffer)) {
				fdc_fail(fdc, 0x20, 0x20);
				return;
			}
			break;

		case cmd_scanEqual:
		case cmd_scanLow:
		case cmd_scanHigh:
			if (fdc->scanEqual || fdc->scanMet) {
				fdc->st2 |= fdc->scanEqual ? ST2_EQUAL : 0;
				fdc_finish(fdc);
				return;
			}
			break;

		case cmd_readDeleted:
			/* There are no deleted sectors in an image */
			fdc->st2 |= ST2_CONTROL;
			fdc_endTransfer(fdc);
			return;

		case cmd_verify:
			if ((fdc->command[1] & 0x80) && --fdc->remaining == 0) {
				fdc_advance(fdc, 1);
				fdc_finish(fdc);
				return;
			}
			break;

		default:
			break;
	}

	if (fdc->st1 & ST1_OVERRUN) {
		fdc_endTransfer(fdc);
		return;
	}

	if (!fdc_advance(fdc, (op == cmd_scanEqual || op == cmd_scanLow || op == cmd_scanHigh) ? fdc->command[8] : 1)) {
		if (op == cmd_scanEqual || op == cmd_scanLow || op == cmd_scanHigh) {
			fdc->st2 |= ST2_UNMET;
		}
		else if (op != cmd_verify) {
			fdc->st1 |= ST1_END;
		}
		fdc_endTransfer(fdc);
		return;
	}
	fdc->hostLeft = IMAGE_SECTOR;
	fdc_startSector(fdc);
	fdc_updateRequest(fdc, true);
}

static void fdc_formatSector(struct fdc *fdc, struct fdc_drive *drive)
{
	uint8_t id[4];

	for (unsigned i = 0; i < 4; ++i) {
		if (!fifo_pop(fdc, &id[i])) {
			fdc_fail(fdc, ST1_OVERRUN, 0);
			return;
		}
	}
	memset(fdc->buffer, fdc->command[5], sizeof(fdc->buffer));

	/* An image can keep only standard sectors */
	if (id[0] == drive->track && id[1] == fdc->head && id[2] >= 1 && id[2] <= drive->spt && id[3] == 2 &&
			drive->track < drive->tracks && fdc->rate == drive->rate) {
		image_write(&drive->image, fdc_lba(fdc, drive, id[2]), fdc->buffer);
	}
	fdc_updateRequest(fdc, false);
	++fdc->position;
	if (--fdc->remaining == 0) {
		fdc->state = fdc_drain;
		fdc_wait(fdc, fdc_distance(fdc, drive, 0), fdc->rate);
		return;
	}
	fdc_startSector(fdc);
}

static void fdc_byte(struct fdc *fdc)
{
	struct fdc_drive *drive = fdc_spinning(fdc);
	uint8_t data = 0;

	if (drive == NULL) {
		/* The disk was taken out or stopped */
		fdc_startSector(fdc);
		return;
	}

	switch (fdc_op(fdc)) {
		case cmd_verify:
			break;
		case cmd_write:
		case cmd_writeDeleted:
			if (!fifo_pop(fdc, &data)) {
				fdc->st1 |= ST1_OVERRUN;
				data = (fdc->position != 0) ? fdc->buffer[fdc->position - 1] : 0;
				fdc->hostLeft = 0;
			}
			fdc->buffer[fdc->position] = data;
			fdc_updateRequest(fdc, false);
			break;
		case cmd_scanEqual:
		case cmd_scanLow:
		case cmd_scanHigh:
			if (!fifo_pop(fdc, &data)) {
				fdc->st1 |= ST1_OVERRUN;
				fdc->hostLeft = 0;
			}
			fdc_scanByte(fdc, fdc->buffer[fdc->position], data);
			fdc_updateRequest(fdc, false);
			break;
		default:
			if (!(fdc->st1 & ST1_OVERRUN) && !fifo_push(fdc, fdc->buffer[fdc->position])) {
				fdc->st1 |= ST1_OVERRUN;
			}
			fdc_updateRequest(fdc, fdc->position == IMAGE_SECTOR - 1);
			break;
	}

	fdc->at += fdc_byteUnits[drive->rate];
	if (++fdc->position == IMAGE_SECTOR) {
		fdc_endSector(fdc, drive);
	}
}

static void fdc_found(struct fdc *fdc)
{
	struct fdc_drive *drive = fdc_spinning(fdc);

	if (drive == NULL) {
		fdc_startSector(fdc);
		return;
	}
	if (fdc_op(fdc) == cmd_format) {
		fdc_formatSector(fdc, drive);
		return;
	}
	if (fdc_op(fdc) == cmd_readId) {
		fdc_finish(fdc);
		return;
	}
	if (fdc_op(fdc) == cmd_readDeleted && (fdc->command[0] & 0x20)) {
		/* Skip a sector without the deleted mark */
		fdc->st2 |= ST2_CONTROL;
		if (fdc_advance(fdc, 1)) {
			fdc_startSector(fdc);
		}
		else {
			fdc_fail(fdc, ST1_END, 0);
		}
		return;
	}

	if (!image_read(&drive->image, fdc_lba(fdc, drive, fdc->sector), fdc->buffer)) {
		fdc_fail(fdc, 0x20, 0x20);
		return;
	}
	fdc->state = fdc_data;
	fdc->position = 0;
	fdc->scanEqual = true;
	fdc->scanMet = false;
	fdc->at += fdc_byteUnits[drive->rate];
}

/* ---------- Seek ---------- */

static uint64_t fdc_stepTime(const struct fdc *fdc)
{
	/* 1 ms units at 500 kb/s, longer with slower data rates */
	return (16u - fdc->stepRate) * (uint64_t)UNITS_PER_MS * fdc_byteUnits[fdc->rate] / fdc_byteUnits[0];
}

static void fdc_startSeek(struct fdc *fdc, int steps, bool recalibrate)
{
	unsigned drive = fdc->command[1] & 3;

	fdc->seek[drive].active = true;
	fdc->seek[drive].recalibrate = recalibrate;
	fdc->seek[drive].steps = steps;
	fdc->seek[drive].at = fdc->now + fdc_stepTime(fdc);
	fdc->state = fdc_idle;
}

static void fdc_runSeek(struct fdc *fdc, unsigned drive)
{
	struct fdc_drive *selected = fdc_selected(fdc);
	bool home = selected != NULL && selected->track == 0;
	uint8_t st0 = (uint8_t)(ST0_SEEK | drive);

	if (fdc->seek[drive].steps != 0 && !(fdc->seek[drive].steps < 0 && home)) {
		drive_step(selected, fdc->seek[drive].steps);
		fdc->seek[drive].steps += (fdc->seek[drive].steps > 0) ? -1 : 1;
		fdc->seek[drive].at += fdc_stepTime(fdc);
		return;
	}

	if (fdc->seek[drive].recalibrate && !home) {
		st0 |= ST0_ABNORMAL | ST0_CHECK;
	}
	else {
		st0 |= (uint8_t)(fdc->command[1] & 4);
	}
	fdc->seek[drive].active = false;
	fdc->pending[drive] = st0;
	fdc->irq = true;
}

/* ---------- Commands ---------- */

static unsigned fdc_length(enum fdc_chip chip, uint8_t op)
{
	switch (op & 0x1f) {
		case cmd_read: case cmd_readDeleted: case cmd_write: case cmd_writeDeleted: case cmd_verify:
		case cmd_scanEqual: case cmd_scanLow: case cmd_scanHigh:
			return 9;
		case cmd_readTrack:
			return (op & 0xa0) ? 1 : 9;
		case cmd_format:
			return (op & 0xa0) ? 1 : 6;
		case cmd_configure:
			return (op == cmd_configure) ? 4 : 1;
		case cmd_mode:
			return (chip == fdc_pc8477b && op == cmd_mode) ? 5 : 1;
		case cmd_specify:
		case cmd_seek:
			return 3;
		case cmd_senseDrive: case cmd_recalibrate: case cmd_perpendicular: case cmd_readId:
			return 2;
		default:
			return 1;
	}
}

static void fdc_invalid(struct fdc *fdc)
{
	fdc->result[0] = ST0_INVALID;
	fdc_setResult(fdc, 1);
}

static void fdc_senseInterrupt(struct fdc *fdc)
{
	for (unsigned i = 0; i < 4; ++i) {
		if (fdc->pending[i] != 0) {
			fdc->result[0] = fdc->pending[i];
			fdc->result[1] = fdc->track[i];
			fdc->pending[i] = 0;
			fdc_setResult(fdc, 2);
			return;
		}
	}
	fdc_invalid(fdc);
}

static void fdc_startTransfer(struct fdc *fdc)
{
	unsigned drive = fdc->command[1] & 3, op = fdc_op(fdc);

	fdc->st1 = 0;
	fdc->st2 = 0;
	fdc->irq = false;
	fdc->head = (fdc->command[1] >> 2) & 1;
	fdc->position = 0;
	fdc->hostLeft = IMAGE_SECTOR;
	fdc->fifoCount = 0;
	fdc->fifoHead = 0;
	fdc->request = false;

	if (op == cmd_format) {
		fdc->remaining = fdc->command[3];
		fdc->hostLeft = 4 * fdc->remaining;
		fdc->cylinder = fdc->track[drive];
		fdc->sector = 1;
		fdc->eot = fdc->command[3];
		if (fdc->remaining == 0) {
			fdc_finish(fdc);
			return;
		}
	}
	else if (op != cmd_readId) {
		int steps = fdc->command[2] - fdc->track[drive];

		fdc->cylinder = fdc->command[2];
		fdc->sector = (op == cmd_readTrack) ? 1 : fdc->command[4];
		fdc->remaining = (fdc->command[8] != 0) ? fdc->command[8] : 256;
		fdc->eot = fdc->command[6];
		if (fdc->impliedSeek && steps != 0) {
			fdc->track[drive] = fdc->command[2];
			for (int i = steps; i != 0; i += (i > 0) ? -1 : 1) {
				drive_step(fdc_selected(fdc), i);
			}
			fdc->state = fdc_step;
			fdc->at = fdc->now + fdc_stepTime(fdc) * (uint64_t)((steps > 0) ? steps : -steps);
			fdc_updateRequest(fdc, false);
			return;
		}
	}
	fdc_startSector(fdc);
	if (fdc->state != fdc_result) {
		fdc_updateRequest(fdc, false);
	}
}

static void fdc_execute(struct fdc *fdc)
{
	const uint8_t *cmd = fdc->command;
	unsigned drive = cmd[1] & 3;
	struct fdc_drive *selected = fdc_selected(fdc);

	switch (cmd[0]) {
		case cmd_specify:
			fdc->stepRate = cmd[1] >> 4;
			fdc->headUnload = cmd[1] & 0xf;
			fdc->headLoad = cmd[2] >> 1;
			fdc->nonDma = (cmd[2] & 1) != 0;
			fdc->state = fdc_idle;
			return;
		case cmd_senseDrive:
			fdc->result[0] = (uint8_t)(0x28 | (cmd[1] & 7));
			if (selected != NULL) {
				fdc->result[0] |= (selected->track == 0) ? 0x10 : 0;
				fdc->result[0] |= (selected->image.readOnly || !image_isOpen(&selected->image)) ? 0x40 : 0;
			}
			fdc_setResult(fdc, 1);
			return;
		case cmd_recalibrate:
			fdc->track[drive] = 0;
			fdc_startSeek(fdc, -79, true);
			return;
		case cmd_senseInterrupt:
			fdc_senseInterrupt(fdc);
			return;
		case cmd_dumpreg:
			memcpy(fdc->result, fdc->track, 4);
			fdc->result[4] = (uint8_t)(fdc->stepRate << 4 | fdc->headUnload);
			fdc->result[5] = (uint8_t)(fdc->headLoad << 1 | (fdc->nonDma ? 1 : 0));
			fdc->result[6] = fdc->eot;
			fdc->result[7] = (uint8_t)((fdc->lock ? 0x80 : 0) | (fdc->perpendicular & 0x3f));
			fdc->result[8] = (uint8_t)((fdc->impliedSeek ? 0x40 : 0) | (fdc->fifoOff ? 0x20 : 0) |
				(fdc->pollOff ? 0x10 : 0) | fdc->threshold);
			fdc->result[9] = fdc->precomp;
			fdc_setResult(fdc, 10);
			return;
		case cmd_seek: {
			int steps = cmd[2] - fdc->track[drive];

			fdc->track[drive] = cmd[2];
			fdc_startSeek(fdc, steps, false);
			return;
		}
		case cmd_seek | 0x80: /* RELATIVE SEEK */
			fdc->track[drive] = (uint8_t)(fdc->track[drive] - cmd[2]);
			fdc_startSeek(fdc, -(int)cmd[2], false);
			return;
		case cmd_seek | 0xc0:
			fdc->track[drive] = (uint8_t)(fdc->track[drive] + cmd[2]);
			fdc_startSeek(fdc, cmd[2], false);
			return;
		case cmd_version:
			fdc->result[0] = 0x90;
			fdc_setResult(fdc, 1);
			return;
		case cmd_perpendicular:
			fdc->perpendicular = (cmd[1] & 0x80) ? cmd[1] & 0x3f :
				(uint8_t)((fdc->perpendicular & 0x3c) | (cmd[1] & 3));
			fdc->state = fdc_idle;
			return;
		case cmd_configure:
			fdc->impliedSeek = (cmd[2] & 0x40) != 0;
			fdc->fifoOff = (cmd[2] & 0x20) != 0;
			fdc->pollOff = (cmd[2] & 0x10) != 0;
			fdc->threshold = cmd[2] & 0xf;
			fdc->precomp = cmd[3];
			fdc->state = fdc_idle;
			return;
		case cmd_mode:
			if (fdc->chip != fdc_pc8477b) {
				break;
			}
			/* Other bits are about motors, power and the interface of drives */
			fdc->fifoWriteOff = (cmd[2] & 0x80) != 0;
			fdc->fifoReadOff = (cmd[2] & 0x40) != 0;
			fdc->nonBurst = (cmd[2] & 0x20) != 0;
			fdc->state = fdc_idle;
			return;
		case cmd_nsc:
			if (fdc->chip != fdc_pc8477b) {
				break;
			}
			fdc->result[0] = 0x73;
			fdc_setResult(fdc, 1);
			return;
		case cmd_lock:
		case cmd_lock | 0x80:
			fdc->lock = (cmd[0] & 0x80) != 0;
			fdc->result[0] = fdc->lock ? 0x10 : 0;
			fdc_setResult(fdc, 1);
			return;
		default:
			break;
	}

	switch (fdc_op(fdc)) {
		case cmd_readTrack: case cmd_format: case cmd_readId:
			if (cmd[0] & 0xa0) {
				break;
			}
			fdc_startTransfer(fdc);
			return;
		case cmd_write: case cmd_writeDeleted:
			if (cmd[0] & 0x20) {
				break;
			}
			fdc_startTransfer(fdc);
			return;
		case cmd_read: case cmd_readDeleted: case cmd_verify:
		case cmd_scanEqual: case cmd_scanLow: case cmd_scanHigh:
			fdc_startTransfer(fdc);
			return;
		default:
			break;
	}
	fdc_invalid(fdc);
}

/* ---------- Registers ---------- */

static void fdc_softReset(struct fdc *fdc)
{
	fdc->state = fdc_idle;
	fdc->irq = false;
	fdc->request = false;
	fdc->intHigh = 0;
	fdc->intLow = 0;
	fdc->fifoCount = 0;
	fdc->at = NEVER;
	fdc->commandPos = 0;
	fdc->perpendicular &= 0x3c;
	for (unsigned i = 0; i < 4; ++i) {
		fdc->seek[i].active = false;
		fdc->pending[i] = 0;
		fdc->track[i] = 0;
	}
	if (!fdc->lock) {
		fdc->fifoOff = true;
		fdc->threshold = 0;
		fdc->precomp = 0;
		fdc->nonBurst = false;
		fdc->fifoReadOff = false;
		fdc->fifoWriteOff = false;
	}
	fdc->impliedSeek = false;
	fdc->pollOff = false;

	/* Ready after the reset is released */
	fdc->resetAt = fdc->now + UNITS_PER_MS / 8;
}

void fdc_reset(struct fdc *fdc)
{
	fdc->dor = 0;
	fdc->tdr = 0;
	fdc->rate = 2;
	fdc->lock = false;
	fdc->perpendicular = 0;
	fdc->nonDma = false;
	fdc_softReset(fdc);
	fdc->resetAt = NEVER;
	fdc_schedule(fdc);
}

void fdc_init(struct fdc *fdc)
{
	memset(fdc, 0, sizeof(*fdc));
	for (unsigned i = 0; i < FDC_DRIVES; ++i) {
		image_init(&fdc->drive[i].image);
		fdc->drive[i].changed = true;
		fdc->drive[i].track = 10; /* anywhere, only RECALIBRATE tells where the heads are */
	}
	fdc_reset(fdc);
}

void fdc_run(struct fdc *fdc)
{
	if (fdc->now >= fdc->resetAt) {
		fdc->resetAt = NEVER;
		if (!fdc->pollOff) {
			/* The first polling finds that all drives became ready */
			for (unsigned i = 0; i < 4; ++i) {
				fdc->pending[i] = (uint8_t)(0xc0 | i);
			}
			fdc->irq = true;
		}
	}

	for (unsigned i = 0; i < 4; ++i) {
		while (fdc->seek[i].active && fdc->now >= fdc->seek[i].at) {
			fdc_runSeek(fdc, i);
		}
	}

	while (fdc->now >= fdc->at) {
		switch (fdc->state) {
			case fdc_step:
				fdc_startSector(fdc);
				break;
			case fdc_find:
				fdc_found(fdc);
				break;
			case fdc_data:
				fdc_byte(fdc);
				break;
			case fdc_drain:
				fdc_finish(fdc);
				break;
			default:
				fdc->at = NEVER;
				break;
		}
	}

	fdc_schedule(fdc);
}

static bool fdc_inReset(const struct fdc *fdc)
{
	return !(fdc->dor & DOR_RESET) || fdc->resetAt != NEVER;
}

static bool fdc_executing(const struct fdc *fdc)
{
	return fdc->state == fdc_step || fdc->state == fdc_find || fdc->state == fdc_data || fdc->state == fdc_drain;
}

bool fdc_int(const struct fdc *fdc, unsigned ago)
{
	if (!(fdc->dor & DOR_DMA)) {
		return false;
	}
	if (fdc->now < fdc->intHigh + ago) {
		return true;
	}

	return fdc->now >= fdc->intLow + ago && fdc_intReason(fdc);
}

bool fdc_drq(const struct fdc *fdc)
{
	return (fdc->dor & DOR_DMA) && !fdc->nonDma && fdc->request;
}

static uint8_t fdc_status(const struct fdc *fdc)
{
	uint8_t status = 0;

	if (fdc_inReset(fdc)) {
		return 0;
	}
	for (unsigned i = 0; i < 4; ++i) {
		status |= (uint8_t)(fdc->seek[i].active ? 1u << i : 0);
	}
	if (fdc->state == fdc_idle || fdc->state == fdc_command) {
		status |= MSR_RQM | ((fdc->state == fdc_command) ? MSR_BUSY : 0);
	}
	else if (fdc->state == fdc_result) {
		status |= MSR_RQM | MSR_DIO | MSR_BUSY;
	}
	else {
		status |= MSR_BUSY;
		if (fdc->nonDma) {
			status |= MSR_NDMA | (fdc->request ? MSR_RQM : 0);
		}
		status |= fdc_isWrite(fdc) ? 0 : MSR_DIO;
	}

	return status;
}

uint8_t fdc_peek(const struct fdc *fdc, unsigned addr)
{
	unsigned drive = fdc->dor & 3;

	switch (addr & 7) {
		case 2:
			return fdc->dor;
		case 3:
			return fdc->tdr | 0xfc;
		case 4:
			return fdc_status(fdc);
		case 5:
			if (fdc->state == fdc_result) {
				return fdc->result[fdc->resultPos];
			}
			return (fdc->fifoCount != 0 && !fdc_isWrite(fdc)) ? fdc->fifo[fdc->fifoHead] : 0xff;
		case 7:
			/* Only the disk change bit is driven in the AT mode */
			return (drive < FDC_DRIVES && fdc->drive[drive].changed) ? 0xff : 0x7f;
		default:
			return 0xff;
	}
}

uint8_t fdc_read(struct fdc *fdc, unsigned addr)
{
	uint8_t data = fdc_peek(fdc, addr);

	bool active = fdc_intReason(fdc);

	if ((addr & 7) != 5 || fdc_inReset(fdc)) {
		return data;
	}

	if (fdc->state == fdc_result) {
		fdc->irq = false;
		for (unsigned i = 0; i < 4; ++i) {
			/* Sense Interrupt has to be used for each of them */
			fdc->irq = fdc->irq || fdc->pending[i] != 0;
		}
		if (++fdc->resultPos == fdc->resultLength) {
			fdc->state = fdc_idle;
			fdc->commandPos = 0;
		}
		if (active) {
			fdc_clearInt(fdc, false);
		}
	}
	else if (fdc_executing(fdc) && !fdc_isWrite(fdc) && fdc->nonDma && fifo_pop(fdc, &data)) {
		if (active) {
			fdc_clearInt(fdc, true);
		}
		fdc_updateRequest(fdc, false);
		if (fdc->state == fdc_drain && fdc->fifoCount == 0 && fdc->at == NEVER) {
			fdc_finish(fdc);
		}
	}
	fdc_schedule(fdc);

	return data;
}

static void fdc_writeData(struct fdc *fdc, uint8_t data)
{
	bool active = fdc_intReason(fdc);

	if (fdc_inReset(fdc)) {
		return;
	}

	if (fdc->state == fdc_idle || fdc->state == fdc_command) {
		if (fdc->state == fdc_idle) {
			fdc->state = fdc_command;
			fdc->commandPos = 0;
			fdc->commandLength = fdc_length(fdc->chip, data);
		}
		fdc->command[fdc->commandPos++] = data;
		if (fdc->commandPos == fdc->commandLength) {
			fdc_execute(fdc);
		}
	}
	else if (fdc_executing(fdc) && fdc_isWrite(fdc) && fdc->nonDma && fdc->hostLeft != 0) {
		if (active) {
			fdc_clearInt(fdc, true);
		}
		if (fifo_push(fdc, data)) {
			--fdc->hostLeft;
			fdc_updateRequest(fdc, false);
		}
	}
	fdc_schedule(fdc);
}

void fdc_write(struct fdc *fdc, unsigned addr, uint8_t data)
{
	uint8_t old = fdc->dor;

	switch (addr & 7) {
		case 2:
			fdc->dor = data;
			for (unsigned i = 0; i < FDC_DRIVES; ++i) {
				if ((data & ~old) & (0x10u << i)) {
					fdc->motorStart[i] = fdc->now;
				}
			}
			if ((data ^ old) & DOR_RESET) {
				fdc_softReset(fdc);
				if (!(data & DOR_RESET)) {
					fdc->resetAt = NEVER;
				}
				fdc_schedule(fdc);
			}
			break;
		case 3:
			fdc->tdr = data & 3;
			break;
		case 4:
			fdc->rate = data & 3;
			if ((data & 0x80) && (fdc->dor & DOR_RESET)) {
				fdc_softReset(fdc);
				fdc_schedule(fdc);
			}
			break;
		case 5:
			fdc_writeData(fdc, data);
			break;
		case 7:
			fdc->rate = data & 3;
			break;
		default:
			break;
	}
}
