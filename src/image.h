/* ZAKSIM - image file of a floppy disk or a CF card */

#ifndef ZAKSIM_IMAGE_H_
#define ZAKSIM_IMAGE_H_

#include <stdbool.h>
#include <stdint.h>

#define IMAGE_SECTOR 512

struct image {
	int fd; /* -1 - no image */
	uint32_t sectors;
	bool readOnly;
	char *path;
};

/* An image with fd = -1 */
void image_init(struct image *img);

/* The image becomes read only if the file can't be written. Changes are written to
 * the file at once. On error returns false and a message, the image stays closed. */
bool image_open(struct image *img, const char *path, bool readOnly, char *error, unsigned errorSize);

void image_close(struct image *img);

static inline bool image_isOpen(const struct image *img)
{
	return img->fd >= 0;
}

bool image_read(const struct image *img, uint32_t sector, uint8_t data[IMAGE_SECTOR]);

bool image_write(struct image *img, uint32_t sector, const uint8_t data[IMAGE_SECTOR]);

#endif /* ZAKSIM_IMAGE_H_ */
