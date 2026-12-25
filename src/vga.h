/* ZAKSIM - text mode VGA card, monochrome (ZAK180) or with colours (ZAK181) */

#ifndef ZAKSIM_VGA_H_
#define ZAKSIM_VGA_H_

#include <stdbool.h>
#include <stdint.h>

#define VGA_WIDTH     640
#define VGA_HEIGHT    480
#define VGA_COLS      80
#define VGA_ROWS      60
#define VGA_STRIDE    128 /* bytes in a row of the memory */
#define VGA_PLANE     0x2000
#define VGA_FONT_SIZE 0x2000

struct vga {
	bool colour;
	uint8_t mem[2 * VGA_PLANE]; /* characters, colours */
	uint8_t font[VGA_FONT_SIZE];

	uint8_t port; /* scroll in bits 0-5 and font bank in bits 6-7 */

	uint32_t clock;
	unsigned line;
	bool irq; /* vertical blanking interrupt */
	uint64_t frames;

	uint8_t pixels[VGA_HEIGHT][VGA_WIDTH]; /* colour: red, green, blue, intensity */
};

void vga_init(struct vga *vga, bool colour);

void vga_reset(struct vga *vga);

/* Finish scan lines drawn in the given number of CPU clock cycles */
void vga_lines(struct vga *vga);

static inline void vga_tick(struct vga *vga, unsigned cycles)
{
	/* A line has 800 pixels at 25.175 MHz and the CPU has 6.144 MHz */
	vga->clock += cycles * 25175u;
	if (vga->clock >= 800u * 6144u) {
		vga_lines(vga);
	}
}

/* 0xRRGGBB */
uint32_t vga_rgb(unsigned colour);

/* Text in a line of the screen, without spaces at the end */
void vga_getLine(const struct vga *vga, unsigned line, char text[VGA_COLS + 1]);

#endif /* ZAKSIM_VGA_H_ */
