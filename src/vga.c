/* ZAKSIM - text mode VGA card */

#include <string.h>

#include "vga.h"

#define LINE_CLOCK  (800u * 6144u)
#define TOTAL_LINES 525

void vga_init(struct vga *vga, bool colour)
{
	memset(vga, 0, sizeof(*vga));
	vga->colour = colour;
	memset(vga->font, 0xff, sizeof(vga->font));
	vga->port = 0xff;
}

void vga_reset(struct vga *vga)
{
	/* Counters aren't connected to the reset */
	vga->irq = false;
}

static unsigned vga_row(const struct vga *vga, unsigned row)
{
	return (row + (vga->port & 0x3f)) & 0x3f;
}

static void vga_draw(struct vga *vga, unsigned y)
{
	const uint8_t *chars = vga->mem + vga_row(vga, y / 8) * VGA_STRIDE;
	const uint8_t *colours = chars + VGA_PLANE;
	const uint8_t *font = vga->font + (vga->port >> 6) * 2048u + y % 8;
	uint8_t *out = vga->pixels[y];

	for (unsigned x = 0; x < VGA_COLS; ++x) {
		uint8_t bits = font[chars[x] * 8u];
		uint8_t fg = 0xf, bg = 0;

		if (vga->colour) {
			fg = colours[x] & 0xf;
			bg = colours[x] >> 4;
		}
		for (unsigned i = 0; i < 8; ++i) {
			*out++ = (bits & (0x80u >> i)) ? bg : fg;
		}
	}
}

void vga_lines(struct vga *vga)
{
	while (vga->clock >= LINE_CLOCK) {
		vga->clock -= LINE_CLOCK;
		if (vga->line < VGA_HEIGHT) {
			vga_draw(vga, vga->line);
		}
		++vga->line;
		if (vga->line == VGA_HEIGHT) {
			vga->irq = true;
			++vga->frames;
		}
		else if (vga->line == TOTAL_LINES) {
			vga->line = 0;
		}
	}
}

uint32_t vga_rgb(unsigned colour)
{
	/* Each output is driven through two resistors, by the colour and by the intensity */
	static const uint8_t levels[3] = { 0x00, 0x6e, 0xff };
	unsigned intensity = (colour >> 3) & 1;

	return (uint32_t)levels[(colour & 1) + intensity] << 16 |
		(uint32_t)levels[((colour >> 1) & 1) + intensity] << 8 |
		levels[((colour >> 2) & 1) + intensity];
}

void vga_getLine(const struct vga *vga, unsigned line, char text[VGA_COLS + 1])
{
	const uint8_t *row = vga->mem + vga_row(vga, line) * VGA_STRIDE;
	unsigned length = 0;

	for (unsigned i = 0; i < VGA_COLS; ++i) {
		text[i] = (row[i] >= ' ' && row[i] < 0x7f) ? (char)row[i] : ' ';
		if (text[i] != ' ') {
			length = i + 1;
		}
	}
	text[length] = '\0';
}
