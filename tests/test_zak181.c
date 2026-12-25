/* ZAKSIM - runs tests/zak181/demo.bin, a program for ZAK181
 *
 * Usage: test_zak181 DEMO */

#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "machine.h"
#include "test.h"

int main(int argc, char *argv[])
{
	static struct machine m;
	char path[] = "/tmp/zaksim-XXXXXX", error[256], line[VGA_COLS + 1];
	uint8_t sector[512];
	unsigned frames;
	int fd = mkstemp(path);

	if (argc != 2 || fd < 0) {
		return 2;
	}
	memset(sector, 0x3c, sizeof(sector));
	if (write(fd, sector, sizeof(sector)) != sizeof(sector) || ftruncate(fd, 8 * 1024 * 1024) != 0) {
		return 2;
	}
	close(fd);

	machine_init(&m, machine_zak181, keyboard_63);
	if (!machine_loadRom(&m, argv[1], error, sizeof(error)) ||
			!cf_insert(&m.cf, path, false, error, sizeof(error))) {
		fprintf(stderr, "%s\n", error);
		return 1;
	}
	unlink(path);

	for (unsigned i = 0; i < 1000; ++i) {
		machine_run(&m, MACHINE_HZ / 1000);
	}

	CHECK_EQ(m.cpu.traps, 0);
	CHECK_EQ(m.romOn, 0);
	vga_getLine(&m.vga, 2, line);
	CHECK_EQ(strstr(line, "ZAK181 test") != NULL, 1);
	vga_getLine(&m.vga, 30, line);
	CHECK_EQ(strcmp(line, "  CF OK     ZAKSIM CompactFlash"), 0);
	memset(sector, 0, sizeof(sector));
	image_read(&m.cf.image, 1, sector);
	CHECK_EQ(sector[511], 0x3c);

	/* Field with the background 1 and the foreground 2 */
	CHECK_EQ(m.vga.pixels[7 * 8 + 7][(2 + 3 + 1) * 8], 0x1);

	/* Frames are counted by the interrupt */
	vga_getLine(&m.vga, 32, line);
	frames = (unsigned)strtoul(line, NULL, 16);
	CHECK_EQ(frames >= 45 && frames <= 60, 1);

	machine_destroy(&m);

	return test_failed;
}
