/* ZAKSIM - makes a FAT12 image of a 1.44 MB disk for tests */

#ifndef ZAKSIM_FAT12_H_
#define ZAKSIM_FAT12_H_

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define FAT12_SIZE 1474560

struct fat12 {
	uint8_t data[FAT12_SIZE];
	unsigned next; /* the first free cluster */
};

static void fat12_put16(uint8_t *out, unsigned value)
{
	out[0] = (uint8_t)value;
	out[1] = (uint8_t)(value >> 8);
}

static void fat12_init(struct fat12 *f)
{
	static const uint8_t boot[] = {
		0xeb, 0x3c, 0x90, 'Z', 'A', 'K', 'S', 'I', 'M', ' ', ' ', 0x00, 0x02, 1, 1, 0, 2, 224, 0, 0x40, 0x0b,
		0xf0, 9, 0, 18, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x29, 1, 2, 3, 4,
		'T', 'E', 'S', 'T', ' ', ' ', ' ', ' ', ' ', ' ', ' ', 'F', 'A', 'T', '1', '2', ' ', ' ', ' '
	};

	memset(f, 0, sizeof(*f));
	memcpy(f->data, boot, sizeof(boot));
	f->data[510] = 0x55;
	f->data[511] = 0xaa;
	memcpy(f->data + 512, "\xf0\xff\xff", 3);
	memcpy(f->data + 10 * 512, "\xf0\xff\xff", 3);
	f->next = 2;
}

static uint8_t *fat12_cluster(struct fat12 *f, unsigned cluster)
{
	return f->data + (33 + cluster - 2) * 512;
}

static void fat12_link(struct fat12 *f, unsigned cluster, unsigned value)
{
	for (unsigned copy = 0; copy < 2; ++copy) {
		uint8_t *entry = f->data + 512 * (1 + 9 * copy) + cluster * 3 / 2;

		if (cluster & 1) {
			entry[0] = (uint8_t)((entry[0] & 0x0f) | value << 4);
			entry[1] = (uint8_t)(value >> 4);
		}
		else {
			entry[0] = (uint8_t)value;
			entry[1] = (uint8_t)((entry[1] & 0xf0) | value >> 8);
		}
	}
}

/* Directory 0 is the root. Name has 11 characters. Returns the first cluster. */
static unsigned fat12_add(struct fat12 *f, unsigned dir, const char *name, uint8_t attr, const uint8_t *data, unsigned size)
{
	uint8_t *entry = (dir == 0) ? f->data + 19 * 512 : fat12_cluster(f, dir);
	unsigned first = f->next, count = (size + 511) / 512;

	if (count == 0) {
		count = 1;
	}
	while (entry[0] != 0) {
		entry += 32;
	}
	memcpy(entry, name, 11);
	entry[11] = attr;
	fat12_put16(entry + 24, 0x5c21);
	fat12_put16(entry + 26, first);
	fat12_put16(entry + 28, size);
	fat12_put16(entry + 30, size >> 16);
	if (data != NULL) {
		memcpy(fat12_cluster(f, first), data, size);
	}
	for (unsigned i = 0; i < count; ++i) {
		fat12_link(f, first + i, (i + 1 == count) ? 0xfff : first + i + 1);
	}
	f->next += count;

	return first;
}

static unsigned fat12_mkdir(struct fat12 *f, const char *name)
{
	unsigned cluster = fat12_add(f, 0, name, 0x10, NULL, 0);
	uint8_t *data = fat12_cluster(f, cluster);

	memcpy(data, ".          \x10", 12);
	fat12_put16(data + 26, cluster);
	memcpy(data + 32, "..         \x10", 12);

	return cluster;
}

#endif /* ZAKSIM_FAT12_H_ */
