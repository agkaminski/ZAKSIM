/* ZAKSIM - saved state of the machine
 *
 * The file has the structure of the machine as it is in the memory. STATE_LAYOUT is a
 * checksum of headers that define it, so a file from another version is rejected. */

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "state.h"

#define DISKS (FDC_DRIVES + 1) /* floppies and the CF card */
#define PATH_SIZE 4096

struct header {
	char magic[8];
	char layout[65];
	uint32_t size; /* also detects another order of bytes */
	char path[DISKS][PATH_SIZE]; /* empty - no disk */
};

static struct image *state_image(struct machine *m, unsigned disk)
{
	return (disk < FDC_DRIVES) ? &m->fdc.drive[disk].image : &m->cf.image;
}

static void state_header(struct header *h)
{
	memset(h, 0, sizeof(*h));
	memcpy(h->magic, "ZAKSIM\n", sizeof(h->magic));
	snprintf(h->layout, sizeof(h->layout), "%s", STATE_LAYOUT);
	h->size = sizeof(struct machine);
}

/* Only what belongs to the simulated computer */
static void state_strip(struct machine *m)
{
	memset(&m->cpu.bus, 0, sizeof(m->cpu.bus));
	memset(m->line, 0, sizeof(m->line));
	memset(m->baud, 0, sizeof(m->baud));
	m->debug = NULL;
	for (unsigned i = 0; i < DISKS; ++i) {
		state_image(m, i)->path = NULL;
		state_image(m, i)->fd = -1;
	}
}

bool state_save(struct machine *m, const char *path, char *error, unsigned errorSize)
{
	struct header *h = malloc(sizeof(*h));
	struct machine *copy = malloc(sizeof(*copy));
	FILE *file = NULL;
	bool ok = h != NULL && copy != NULL;

	if (!ok) {
		snprintf(error, errorSize, "Out of memory");
	}
	else {
		state_header(h);
		for (unsigned i = 0; ok && i < DISKS; ++i) {
			const struct image *img = state_image(m, i);

			if (image_isOpen(img)) {
				/* The state may be loaded in another directory */
				char *full = realpath(img->path, NULL);
				const char *name = (full != NULL) ? full : img->path;

				ok = strlen(name) < PATH_SIZE;
				if (ok) {
					strcpy(h->path[i], name);
				}
				else {
					snprintf(error, errorSize, "%s: too long path", name);
				}
				free(full);
			}
		}
	}
	if (ok) {
		machine_sync(m);
		memcpy(copy, m, sizeof(*copy));
		state_strip(copy);

		file = fopen(path, "wb");
		ok = file != NULL && fwrite(h, sizeof(*h), 1, file) == 1 && fwrite(copy, sizeof(*copy), 1, file) == 1;
		if (file != NULL) {
			ok = (fclose(file) == 0) && ok;
		}
		if (!ok) {
			snprintf(error, errorSize, "%s: %s", path, strerror(errno));
		}
	}
	free(h);
	free(copy);

	return ok;
}

bool state_load(struct machine *m, const char *path, bool keepType, const struct state_disks *disks, char *error, unsigned errorSize)
{
	struct header expected, *h = malloc(sizeof(*h));
	struct machine *saved = malloc(sizeof(*saved));
	struct image images[DISKS];
	FILE *file = fopen(path, "rb");
	bool ok = false;

	for (unsigned i = 0; i < DISKS; ++i) {
		image_init(&images[i]);
	}
	state_header(&expected);
	if (h == NULL || saved == NULL) {
		snprintf(error, errorSize, "Out of memory");
	}
	else if (file == NULL) {
		snprintf(error, errorSize, "%s: %s", path, strerror(errno));
	}
	else if (fread(h, sizeof(*h), 1, file) != 1 || memcmp(h->magic, expected.magic, sizeof(h->magic)) != 0) {
		snprintf(error, errorSize, "%s: not a saved state", path);
	}
	else if (memcmp(h->layout, expected.layout, sizeof(h->layout)) != 0 || h->size != expected.size) {
		snprintf(error, errorSize, "%s: saved by another version of the simulator", path);
	}
	else if (fread(saved, sizeof(*saved), 1, file) != 1) {
		snprintf(error, errorSize, "%s: incomplete file", path);
	}
	else if (keepType && saved->type != m->type) {
		snprintf(error, errorSize, "%s: it's a state of %s", path, machine_name(saved));
	}
	else {
		ok = true;
	}
	if (file != NULL) {
		fclose(file);
	}

	/* Another file may be used, but it has to look like the same disk */
	for (unsigned i = 0; ok && i < DISKS; ++i) {
		const char *other = (disks == NULL) ? NULL : (i < FDC_DRIVES) ? disks->floppy[i] : disks->cf;
		const struct image *was = state_image(saved, i);

		h->path[i][PATH_SIZE - 1] = '\0';
		if (h->path[i][0] == '\0') {
			if (other != NULL) {
				snprintf(error, errorSize, "%s: there was no such disk when the state was saved", other);
				ok = false;
			}
			continue;
		}
		ok = image_open(&images[i], (other != NULL) ? other : h->path[i],
			was->readOnly || (disks != NULL && disks->readOnly), error, errorSize);
		if (ok && images[i].sectors != was->sectors) {
			snprintf(error, errorSize, "%s: size of the disk has changed since the state was saved", images[i].path);
			ok = false;
		}
	}

	if (ok) {
		saved->cpu.bus = m->cpu.bus;
		memcpy(saved->line, m->line, sizeof(m->line));
		saved->debug = m->debug;
		for (unsigned i = 0; i < DISKS; ++i) {
			image_close(state_image(m, i));
			*state_image(saved, i) = images[i];
		}
		memcpy(m, saved, sizeof(*m));
		keyboard_releaseAll(&m->keyboard);
	}
	else {
		for (unsigned i = 0; i < DISKS; ++i) {
			image_close(&images[i]);
		}
	}
	free(h);
	free(saved);

	return ok;
}
