/* ZAKSIM - image file of a floppy disk or a CF card */

#define _POSIX_C_SOURCE 200809L
#define _FILE_OFFSET_BITS 64

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "image.h"

void image_init(struct image *img)
{
	memset(img, 0, sizeof(*img));
	img->fd = -1;
}

bool image_open(struct image *img, const char *path, bool readOnly, char *error, unsigned errorSize)
{
	struct stat st;

	image_init(img);
	img->readOnly = readOnly;
	img->fd = open(path, readOnly ? O_RDONLY : O_RDWR);
	if (img->fd < 0 && !readOnly && (errno == EACCES || errno == EROFS || errno == EPERM)) {
		img->fd = open(path, O_RDONLY);
		img->readOnly = true;
	}
	if (img->fd < 0 || fstat(img->fd, &st) < 0) {
		snprintf(error, errorSize, "%s: %s", path, strerror(errno));
		image_close(img);
		return false;
	}
	if (!S_ISREG(st.st_mode)) {
		snprintf(error, errorSize, "%s: not a file", path);
		image_close(img);
		return false;
	}
	if (st.st_size == 0 || st.st_size % IMAGE_SECTOR != 0 || st.st_size / IMAGE_SECTOR > 0x0fffffff) {
		snprintf(error, errorSize, "%s: size of an image has to be a multiple of %d bytes", path, IMAGE_SECTOR);
		image_close(img);
		return false;
	}
	img->sectors = (uint32_t)(st.st_size / IMAGE_SECTOR);
	img->path = strdup(path);

	return true;
}

void image_close(struct image *img)
{
	if (img->fd >= 0) {
		close(img->fd);
	}
	free(img->path);
	image_init(img);
}

bool image_read(const struct image *img, uint32_t sector, uint8_t data[IMAGE_SECTOR])
{
	return img->fd >= 0 && sector < img->sectors &&
		pread(img->fd, data, IMAGE_SECTOR, (off_t)sector * IMAGE_SECTOR) == IMAGE_SECTOR;
}

bool image_write(struct image *img, uint32_t sector, const uint8_t data[IMAGE_SECTOR])
{
	return img->fd >= 0 && !img->readOnly && sector < img->sectors &&
		pwrite(img->fd, data, IMAGE_SECTOR, (off_t)sector * IMAGE_SECTOR) == IMAGE_SECTOR;
}
