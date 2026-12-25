/* ZAKSIM - CompactFlash card in the True IDE mode
 *
 * Only the lower half of the data bus is connected. Until the 8-bit mode is turned on
 * with SET FEATURES, the data register gives the lower byte of each word. */

#include <string.h>

#include "cf.h"

#define ST_BUSY  0x80
#define ST_READY 0x40
#define ST_FAULT 0x20
#define ST_SEEK  0x10
#define ST_DRQ   0x08
#define ST_ERROR 0x01

#define ER_BAD       0x80
#define ER_NOT_FOUND 0x10
#define ER_ABORTED   0x04

#define CYCLES_PER_US 6u

#define TIME_RESET   (5000 * CYCLES_PER_US)
#define TIME_COMMAND (20 * CYCLES_PER_US)
#define TIME_READ    (100 * CYCLES_PER_US)
#define TIME_WRITE   (300 * CYCLES_PER_US)
#define TIME_LED     (30000 * CYCLES_PER_US)

void cf_init(struct cf *cf)
{
	memset(cf, 0, sizeof(*cf));
	image_init(&cf->image);
}

static void cf_signature(struct cf *cf)
{
	cf->error = 0x01; /* no error found */
	cf->count = 1;
	cf->lba[0] = 1;
	cf->lba[1] = 0;
	cf->lba[2] = 0;
	cf->device = 0;
}

void cf_reset(struct cf *cf)
{
	cf_signature(cf);
	cf->status = ST_BUSY;
	cf->command = 0;
	cf->bits8 = false;
	cf->multiple = 0;
	cf->irq = false;
	cf->length = 0;
	cf->position = 0;
	cf->left = 0;
	cf->busy = TIME_RESET;
}

bool cf_insert(struct cf *cf, const char *path, bool readOnly, char *error, unsigned errorSize)
{
	struct image image;

	if (!image_open(&image, path, readOnly, error, errorSize)) {
		return false;
	}
	cf_eject(cf);
	cf->image = image;

	/* Geometry like in real cards: up to 16 heads and 63 sectors */
	cf->spt = (image.sectors < 63 * 16) ? 32 : 63;
	cf->heads = (image.sectors < 32 * 1024) ? 4 : 16;
	cf->defaultCylinders = image.sectors / (cf->heads * cf->spt);
	if (cf->defaultCylinders > 16383) {
		cf->defaultCylinders = 16383;
	}
	cf->cylinders = cf->defaultCylinders;
	cf_reset(cf);

	return true;
}

void cf_eject(struct cf *cf)
{
	image_close(&cf->image);
	cf->irq = false;
	cf->busy = 0;
	cf->led = 0;
}

static void cf_abort(struct cf *cf, uint8_t error)
{
	cf->error = error;
	cf->status = ST_READY | ST_SEEK | ST_ERROR;
	cf->length = 0;
	cf->left = 0;
	cf->irq = true;
}

static void cf_begin(struct cf *cf, uint32_t time)
{
	cf->status = ST_BUSY;
	cf->busy = time;
	cf->led = TIME_LED;
}

/* Returns false if there is no such sector */
static bool cf_getAddress(const struct cf *cf, uint32_t *address)
{
	unsigned head = cf->device & 0xf, cylinder = (unsigned)cf->lba[2] << 8 | cf->lba[1];

	if (cf->device & 0x40) {
		*address = head << 24 | (uint32_t)cylinder << 8 | cf->lba[0];
	}
	else {
		if (cf->lba[0] == 0 || cf->lba[0] > cf->spt || head >= cf->heads) {
			return false;
		}
		*address = (cylinder * cf->heads + head) * cf->spt + cf->lba[0] - 1;
	}

	return *address < cf->image.sectors;
}

static void cf_setAddress(struct cf *cf, uint32_t address)
{
	if (cf->device & 0x40) {
		cf->device = (uint8_t)((cf->device & 0xf0) | ((address >> 24) & 0xf));
		cf->lba[2] = (uint8_t)(address >> 16);
		cf->lba[1] = (uint8_t)(address >> 8);
		cf->lba[0] = (uint8_t)address;
	}
	else {
		unsigned track = address / cf->spt;

		cf->lba[0] = (uint8_t)(address % cf->spt + 1);
		cf->device = (uint8_t)((cf->device & 0xf0) | (track % cf->heads));
		cf->lba[1] = (uint8_t)(track / cf->heads);
		cf->lba[2] = (uint8_t)(track / cf->heads >> 8);
	}
}

static unsigned cf_block(const struct cf *cf)
{
	unsigned block = (cf->command == 0xc4 || cf->command == 0xc5 || cf->command == 0xcd) ? cf->multiple : 1;

	return (cf->left < block) ? cf->left : block;
}

static void cf_ready(struct cf *cf, unsigned length)
{
	cf->length = length;
	cf->position = 0;
	cf->status = ST_READY | ST_SEEK | ST_DRQ;
}

/* The next block of sectors goes to the buffer */
static void cf_loadBlock(struct cf *cf)
{
	unsigned block = cf_block(cf);

	for (unsigned i = 0; i < block; ++i) {
		if (!image_read(&cf->image, cf->address + i, cf->buffer + i * IMAGE_SECTOR)) {
			cf_setAddress(cf, cf->address + i);
			cf->count = (uint8_t)(cf->left - i);
			cf_abort(cf, ER_NOT_FOUND);
			return;
		}
	}
	cf_ready(cf, block * IMAGE_SECTOR);
	cf->irq = true;
}

static void cf_storeBlock(struct cf *cf)
{
	unsigned block = cf->length / IMAGE_SECTOR;

	for (unsigned i = 0; i < block; ++i) {
		if (!image_write(&cf->image, cf->address + i, cf->buffer + i * IMAGE_SECTOR)) {
			cf_setAddress(cf, cf->address + i);
			cf->count = (uint8_t)(cf->left - i);
			cf_abort(cf, (cf->address + i < cf->image.sectors) ? ER_ABORTED : ER_NOT_FOUND);
			return;
		}
	}
	cf->address += block;
	cf->left -= block;
	cf->irq = true;
	if (cf->left != 0) {
		cf_ready(cf, cf_block(cf) * IMAGE_SECTOR);
	}
	else {
		cf_setAddress(cf, cf->address - 1);
		cf->count = 0;
		cf->status = ST_READY | ST_SEEK;
	}
}

static void putWord(uint8_t *buffer, unsigned word, unsigned value)
{
	buffer[2 * word] = (uint8_t)value;
	buffer[2 * word + 1] = (uint8_t)(value >> 8);
}

static void putString(uint8_t *buffer, unsigned word, const char *text, unsigned words)
{
	size_t length = strlen(text);

	for (unsigned i = 0; i < 2 * words; ++i) {
		buffer[2 * word + (i ^ 1)] = (i < length) ? (uint8_t)text[i] : ' ';
	}
}

static void cf_identify(struct cf *cf)
{
	uint8_t *b = cf->buffer;
	unsigned total = cf->image.sectors, chs = cf->cylinders * cf->heads * cf->spt;

	memset(b, 0, IMAGE_SECTOR);
	putWord(b, 0, 0x848a); /* CompactFlash */
	putWord(b, 1, cf->defaultCylinders);
	putWord(b, 3, cf->heads);
	putWord(b, 5, 512);
	putWord(b, 6, cf->spt);
	putWord(b, 7, total >> 16);
	putWord(b, 8, total & 0xffff);
	putString(b, 10, "ZAKSIM0001", 10);
	putWord(b, 20, 2);
	putWord(b, 21, 2);
	putString(b, 23, "1.0", 4);
	putString(b, 27, "ZAKSIM CompactFlash", 20);
	putWord(b, 47, 0x8000 | CF_MULTIPLE);
	putWord(b, 49, 0x0200); /* LBA */
	putWord(b, 51, 0x0200);
	putWord(b, 53, 0x0001);
	putWord(b, 54, cf->cylinders);
	putWord(b, 55, cf->heads);
	putWord(b, 56, cf->spt);
	putWord(b, 57, chs & 0xffff);
	putWord(b, 58, chs >> 16);
	putWord(b, 59, (cf->multiple != 0) ? 0x0100 | cf->multiple : 0);
	putWord(b, 60, total & 0xffff);
	putWord(b, 61, total >> 16);
}

/* Everything that needs only time. Returns false if the command isn't known. */
static bool cf_simple(struct cf *cf)
{
	uint32_t address;

	if ((cf->command & 0xf0) == 0x10 || (cf->command & 0xf0) == 0x70) { /* RECALIBRATE, SEEK */
		if ((cf->command & 0xf0) == 0x70 && !cf_getAddress(cf, &address)) {
			cf_abort(cf, ER_NOT_FOUND);
			return true;
		}
		cf->status = ST_READY | ST_SEEK;
		cf->irq = true;
		return true;
	}

	switch (cf->command) {
		case 0x40: /* READ VERIFY */
		case 0x41:
		case 0xc0: { /* ERASE */
			unsigned count = (cf->count != 0) ? cf->count : 256;

			if (!cf_getAddress(cf, &address) || cf->image.sectors - address < count) {
				cf_abort(cf, ER_NOT_FOUND);
				return true;
			}
			if (cf->command == 0xc0) {
				memset(cf->buffer, 0xff, IMAGE_SECTOR);
				for (unsigned i = 0; i < count; ++i) {
					if (!image_write(&cf->image, address + i, cf->buffer)) {
						cf_abort(cf, ER_ABORTED);
						return true;
					}
				}
			}
			break;
		}
		case 0x03: /* REQUEST SENSE */
			cf->error = 0;
			break;
		case 0x90: /* EXECUTE DIAGNOSTIC */
			cf_signature(cf);
			break;
		case 0x91: /* INITIALIZE DRIVE PARAMETERS */
			if (cf->count == 0) {
				cf_abort(cf, ER_ABORTED);
				return true;
			}
			cf->spt = cf->count;
			cf->heads = (cf->device & 0xfu) + 1;
			cf->cylinders = cf->image.sectors / (cf->heads * cf->spt);
			break;
		case 0xc6: /* SET MULTIPLE */
			if (cf->count > CF_MULTIPLE || (cf->count & (cf->count - 1)) != 0) {
				cf->multiple = 0;
				cf_abort(cf, ER_ABORTED);
				return true;
			}
			cf->multiple = cf->count;
			break;
		case 0xef: /* SET FEATURES */
			switch (cf->feature) {
				case 0x01:
					cf->bits8 = true;
					break;
				case 0x81:
					cf->bits8 = false;
					break;
				case 0x03: /* only PIO modes */
					if (cf->count >= 0x10) {
						cf_abort(cf, ER_ABORTED);
						return true;
					}
					break;
				case 0x55: case 0x66: case 0x69: case 0x96: case 0x97: case 0x9a: case 0xaa: case 0xbb: case 0xcc:
					break;
				default:
					cf_abort(cf, ER_ABORTED);
					return true;
			}
			break;
		case 0xe5: /* CHECK POWER MODE */
		case 0x98:
			cf->count = 0xff;
			break;
		case 0xe0: case 0xe1: case 0xe2: case 0xe3: case 0xe6: /* power modes */
		case 0x94: case 0x95: case 0x96: case 0x97: case 0x99:
		case 0xe7: /* FLUSH CACHE */
			break;
		case 0xf5: /* WEAR LEVEL */
			cf->count = 0;
			break;
		default:
			return false;
	}
	cf->status = ST_READY | ST_SEEK;
	cf->irq = true;

	return true;
}

/* Is it a write of sectors */
static bool cf_isWrite(uint8_t command)
{
	return command == 0x30 || command == 0x31 || command == 0x38 || command == 0x3c ||
		command == 0xc5 || command == 0xcd;
}

void cf_done(struct cf *cf)
{
	if (cf->command == 0) {
		cf->status = ST_READY | ST_SEEK; /* after the reset */
		return;
	}

	switch (cf->command) {
		case 0xec: /* IDENTIFY */
			cf_identify(cf);
			cf->sectorData = false;
			cf_ready(cf, IMAGE_SECTOR);
			cf->irq = true;
			return;
		case 0xe4: /* READ BUFFER */
			cf->sectorData = false;
			cf_ready(cf, IMAGE_SECTOR);
			cf->irq = true;
			return;
		case 0x20: case 0x21: case 0xc4:
			cf_loadBlock(cf);
			return;
		default:
			break;
	}
	if (cf_isWrite(cf->command)) {
		cf_storeBlock(cf);
	}
	else if (!cf_simple(cf)) {
		cf_abort(cf, ER_ABORTED);
	}
}

static void cf_start(struct cf *cf, uint8_t command)
{
	cf->command = command;
	cf->irq = false;
	cf->error = 0;
	cf->length = 0;
	cf->position = 0;
	cf->write = false;

	if (command == 0) { /* NOP always fails */
		cf_abort(cf, ER_ABORTED);
		return;
	}

	if (command == 0x20 || command == 0x21 || command == 0xc4 || cf_isWrite(command)) {
		if ((command == 0xc4 || command == 0xc5 || command == 0xcd) && cf->multiple == 0) {
			cf_abort(cf, ER_ABORTED);
			return;
		}
		if (!cf_getAddress(cf, &cf->address)) {
			cf_abort(cf, ER_NOT_FOUND);
			return;
		}
		cf->left = (cf->count != 0) ? cf->count : 256;
		cf->sectorData = true;
		if (cf_isWrite(command)) {
			/* The first block is requested without the interrupt */
			cf->write = true;
			cf->led = TIME_LED;
			cf_ready(cf, cf_block(cf) * IMAGE_SECTOR);
			return;
		}
		cf_begin(cf, TIME_READ);
		return;
	}

	if (command == 0xe8) { /* WRITE BUFFER */
		cf->write = true;
		cf->sectorData = false;
		cf_ready(cf, IMAGE_SECTOR);
		return;
	}

	cf_begin(cf, TIME_COMMAND);
}

/* All data of the block has been transferred */
static void cf_endBlock(struct cf *cf)
{
	cf->status = ST_READY | ST_SEEK;

	if (!cf->sectorData) {
		cf->length = 0;
		cf->irq = cf->irq || cf->write;
		return;
	}
	if (cf->write) {
		cf_begin(cf, TIME_WRITE);
		return;
	}

	cf->address += cf->length / IMAGE_SECTOR;
	cf->left -= cf->length / IMAGE_SECTOR;
	cf->length = 0;
	if (cf->left != 0) {
		cf_begin(cf, TIME_READ);
	}
	else {
		cf_setAddress(cf, cf->address - 1);
		cf->count = 0;
	}
}

static bool cf_present(const struct cf *cf)
{
	return image_isOpen(&cf->image);
}

uint8_t cf_peek(const struct cf *cf, unsigned addr)
{
	addr &= 7;
	if (!cf_present(cf)) {
		return 0xff;
	}
	if ((cf->device & 0x10) && addr != 6) {
		return 0; /* there is no slave, the master answers with zeros */
	}
	if ((cf->status & ST_BUSY) && addr != 0) {
		return cf->status;
	}

	switch (addr) {
		case 0:
			return ((cf->status & ST_DRQ) && !cf->write) ? cf->buffer[cf->position] : 0xff;
		case 1:
			return cf->error;
		case 2:
			return cf->count;
		case 3: case 4: case 5:
			return cf->lba[addr - 3];
		case 6:
			return cf->device | 0xa0;
		default:
			return cf->status;
	}
}

uint8_t cf_read(struct cf *cf, unsigned addr)
{
	uint8_t data = cf_peek(cf, addr);

	if (!cf_present(cf) || (cf->device & 0x10)) {
		return data;
	}
	if ((addr & 7) == 7) {
		cf->irq = false;
	}
	else if ((addr & 7) == 0 && (cf->status & ST_DRQ) && !cf->write) {
		cf->position += cf->bits8 ? 1 : 2;
		if (cf->position >= cf->length) {
			cf_endBlock(cf);
		}
	}

	return data;
}

void cf_write(struct cf *cf, unsigned addr, uint8_t data)
{
	addr &= 7;
	if (!cf_present(cf) || (cf->status & ST_BUSY)) {
		return;
	}

	switch (addr) {
		case 0:
			if ((cf->status & ST_DRQ) && cf->write && !(cf->device & 0x10)) {
				cf->buffer[cf->position++] = data;
				if (!cf->bits8) {
					cf->buffer[cf->position++] = 0xff; /* D8-D15 aren't connected */
				}
				if (cf->position >= cf->length) {
					cf_endBlock(cf);
				}
			}
			break;
		case 1:
			cf->feature = data;
			break;
		case 2:
			cf->count = data;
			break;
		case 3: case 4: case 5:
			cf->lba[addr - 3] = data;
			break;
		case 6:
			cf->device = data;
			break;
		default:
			if (!(cf->device & 0x10) || data == 0x90) {
				cf_start(cf, data);
			}
			break;
	}
}
