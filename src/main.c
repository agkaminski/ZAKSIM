/* ZAKSIM - command line */

#define _POSIX_C_SOURCE 200809L

#include <getopt.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "debug.h"
#include "machine.h"
#include "state.h"

#ifdef ZAKSIM_GUI
#include "gui.h"
#endif

#define KEY_CYCLES (MACHINE_HZ / 20) /* 50 ms pressed, 50 ms released */
#define MAX_ITEMS 16
#define MAX_EXPECTED 256 /* length of a text */

#define EXIT_TEST_FAILED 3

static struct {
	enum machine_type type;
	enum fdc_chip fdc;
	bool fdcChosen;
	const char *rom;
	const char *font;
	const char *floppy[FDC_DRIVES];
	const char *cf;
	const char *serial[2]; /* RS-232, USB */
	const char *symbols[MAX_ITEMS];
	unsigned symbolsCount;
	const char *breakpoints[MAX_ITEMS];
	unsigned breakpointsCount;
	const char *expected[MAX_ITEMS];
	unsigned expectedCount;
	const char *failures[MAX_ITEMS];
	unsigned failuresCount;
	const char *typed;
	const char *screenshot;
	const char *loadState, *saveState;
	enum keyboard_layout layout;
	double speed;
	double seconds;
	double typeAt;
	int scale;
	bool readOnly;
	bool paused;
	bool mute;
	bool headless;
	bool text;
	bool dump;
	bool stopOnHalt;
	bool randomRam;
	uint64_t seed;
} options = { .speed = 1, .typeAt = 2 };

static volatile sig_atomic_t interrupted;

static uint64_t started; /* cycles at the beginning, not 0 in a loaded state */
static uint64_t nextKey;
static bool keyDown;

static enum { test_running, test_passed, test_failed } result;
static void (*sendByte)(void *ctx, unsigned channel, uint8_t byte);

static void usage(FILE *out)
{
	fputs(
		"Usage: zaksim [options] [EPROM]\n"
		"\n"
		"EPROM is a binary image of up to 16 KiB. Without the window it's required.\n"
		"\n"
		"  --machine NAME      zak180 (default) or zak181\n"
		"  --floppy FILE       insert a floppy disk image into the drive 1 (ZAK180)\n"
		"  --floppy0 FILE      insert a floppy disk image into the drive 0 (ZAK180)\n"
		"  --fdc NAME          floppy disk controller, 82077aa (default) or pc8477b (ZAK180)\n"
		"  --cf FILE           insert a CF card image (ZAK181)\n"
		"  --read-only         don't write to images\n"
		"  --font FILE         image of the font EPROM, up to 8 KiB\n"
		"  --usb CONNECTION    connect the USB serial port (ASCI 1)\n"
		"  --rs232 CONNECTION  connect the RS-232 serial port (ASCI 0)\n"
		"                      none, stdio, tcp:PORT, pty or a path of a serial port\n"
		"  --keyboard 63|68    number of keys of the keyboard (default 63)\n"
		"  --speed N           speed multiplier, 0 - as fast as possible (default 1)\n"
		"  --scale N           initial window scale\n"
		"  --mute              no sound\n"
		"  --debug             open the debugger and wait before the first instruction\n"
		"  --break ADDRESS     add a breakpoint: XXXX - logical, pXXXXX - physical address\n"
		"  --symbols FILE      load symbols (.map, .noi, .sym)\n"
		"  --stop-on-halt      add a breakpoint on HALT with interrupts disabled\n"
		"  --random-ram SEED   random contents of RAM at the start, the same for the same number\n"
		"  --load-state FILE   continue from a saved state, instead of EPROM\n"
		"  --save-state FILE   save the state at the end\n"
		"  --type TEXT         type the text after the start, \\n is Enter\n"
		"  --type-at SECONDS   when to start typing (default 2)\n"
		"  --seconds N         stop after N seconds of the simulated time\n"
		"  --headless          don't open the window, requires --seconds\n"
		"  --text              print the text from the screen at the end\n"
		"  --expect TEXT       end when a serial port sends the text, exit code is 3 if it doesn't\n"
		"  --fail-on TEXT      end with exit code 3 when a serial port sends the text\n"
		"  --dump              print registers, MMU, code and the stack at the end (to stderr)\n"
		"  --screenshot FILE   save the screen at the end (BMP)\n"
		"  --help              show this help\n",
		out);
}

static bool parseNumber(const char *text, double min, double max, double *value)
{
	char *end;

	*value = strtod(text, &end);
	if (*text == '\0' || *end != '\0' || !(*value >= min && *value <= max)) {
		fprintf(stderr, "Invalid number '%s'\n", text);
		return false;
	}

	return true;
}

static bool addItem(const char **items, unsigned *count, const char *item)
{
	if (*count == MAX_ITEMS) {
		fprintf(stderr, "Too many options like '%s'\n", item);
		return false;
	}
	items[(*count)++] = item;

	return true;
}

static bool checkExpected(const char *text)
{
	if (*text == '\0' || strlen(text) > MAX_EXPECTED) {
		fprintf(stderr, "Expected text has to have 1-%d characters\n", MAX_EXPECTED);
		return false;
	}

	return true;
}

/* Returns -1 to continue, exit code otherwise */
static int parseOptions(int argc, char *argv[])
{
	enum { opt_machine = 1, opt_floppy, opt_floppy0, opt_cf, opt_readOnly, opt_font, opt_usb, opt_rs232, opt_keyboard,
		opt_speed, opt_scale, opt_mute, opt_debug, opt_break, opt_symbols, opt_type, opt_typeAt, opt_seconds,
		opt_headless, opt_text, opt_screenshot, opt_help,
		opt_stopOnHalt, opt_randomRam, opt_loadState, opt_saveState, opt_dump,
		opt_expect, opt_failOn, opt_fdc };
	static const struct option list[] = {
		{ "machine", required_argument, NULL, opt_machine },
		{ "floppy", required_argument, NULL, opt_floppy },
		{ "floppy0", required_argument, NULL, opt_floppy0 },
		{ "fdc", required_argument, NULL, opt_fdc },
		{ "cf", required_argument, NULL, opt_cf },
		{ "read-only", no_argument, NULL, opt_readOnly },
		{ "font", required_argument, NULL, opt_font },
		{ "usb", required_argument, NULL, opt_usb },
		{ "rs232", required_argument, NULL, opt_rs232 },
		{ "keyboard", required_argument, NULL, opt_keyboard },
		{ "speed", required_argument, NULL, opt_speed },
		{ "scale", required_argument, NULL, opt_scale },
		{ "mute", no_argument, NULL, opt_mute },
		{ "debug", no_argument, NULL, opt_debug },
		{ "break", required_argument, NULL, opt_break },
		{ "symbols", required_argument, NULL, opt_symbols },
		{ "type", required_argument, NULL, opt_type },
		{ "type-at", required_argument, NULL, opt_typeAt },
		{ "seconds", required_argument, NULL, opt_seconds },
		{ "headless", no_argument, NULL, opt_headless },
		{ "text", no_argument, NULL, opt_text },
		{ "screenshot", required_argument, NULL, opt_screenshot },
		{ "stop-on-halt", no_argument, NULL, opt_stopOnHalt },
		{ "random-ram", required_argument, NULL, opt_randomRam },
		{ "load-state", required_argument, NULL, opt_loadState },
		{ "save-state", required_argument, NULL, opt_saveState },
		{ "expect", required_argument, NULL, opt_expect },
		{ "fail-on", required_argument, NULL, opt_failOn },
		{ "dump", no_argument, NULL, opt_dump },
		{ "help", no_argument, NULL, opt_help },
		{ NULL, 0, NULL, 0 }
	};
	bool ok = true;
	double value;
	int opt;

	while (ok && (opt = getopt_long(argc, argv, "", list, NULL)) != -1) {
		switch (opt) {
			case opt_machine:
				if (strcmp(optarg, "zak180") != 0 && strcmp(optarg, "zak181") != 0) {
					fprintf(stderr, "Unknown computer '%s'\n", optarg);
					return 2;
				}
				options.type = (strcmp(optarg, "zak181") == 0) ? machine_zak181 : machine_zak180;
				break;
			case opt_floppy:
				options.floppy[1] = optarg;
				break;
			case opt_floppy0:
				options.floppy[0] = optarg;
				break;
			case opt_fdc:
				if (strcmp(optarg, "82077aa") != 0 && strcmp(optarg, "pc8477b") != 0) {
					fprintf(stderr, "Unknown floppy disk controller '%s'\n", optarg);
					return 2;
				}
				options.fdc = (strcmp(optarg, "pc8477b") == 0) ? fdc_pc8477b : fdc_82077aa;
				options.fdcChosen = true;
				break;
			case opt_cf:
				options.cf = optarg;
				break;
			case opt_readOnly:
				options.readOnly = true;
				break;
			case opt_font:
				options.font = optarg;
				break;
			case opt_rs232:
				options.serial[0] = optarg;
				break;
			case opt_usb:
				options.serial[1] = optarg;
				break;
			case opt_keyboard:
				if (strcmp(optarg, "63") != 0 && strcmp(optarg, "68") != 0) {
					fprintf(stderr, "Unknown keyboard '%s'\n", optarg);
					return 2;
				}
				options.layout = (strcmp(optarg, "68") == 0) ? keyboard_68 : keyboard_63;
				break;
			case opt_speed:
				ok = parseNumber(optarg, 0, 1000, &options.speed);
				break;
			case opt_scale:
				ok = parseNumber(optarg, 1, 16, &value);
				options.scale = ok ? (int)value : 0;
				break;
			case opt_mute:
				options.mute = true;
				break;
			case opt_debug:
				options.paused = true;
				break;
			case opt_break:
				ok = addItem(options.breakpoints, &options.breakpointsCount, optarg);
				break;
			case opt_symbols:
				ok = addItem(options.symbols, &options.symbolsCount, optarg);
				break;
			case opt_type:
				options.typed = optarg;
				break;
			case opt_typeAt:
				ok = parseNumber(optarg, 0, 1e6, &options.typeAt);
				break;
			case opt_seconds:
				ok = parseNumber(optarg, 0, 1e9, &options.seconds);
				break;
			case opt_headless:
				options.headless = true;
				break;
			case opt_text:
				options.text = true;
				break;
			case opt_screenshot:
				options.screenshot = optarg;
				break;
			case opt_stopOnHalt:
				options.stopOnHalt = true;
				break;
			case opt_randomRam: {
				char *end;

				options.randomRam = true;
				options.seed = strtoull(optarg, &end, 0);
				if (*optarg == '\0' || *end != '\0') {
					fprintf(stderr, "Invalid number '%s'\n", optarg);
					ok = false;
				}
				break;
			}
			case opt_loadState:
				options.loadState = optarg;
				break;
			case opt_saveState:
				options.saveState = optarg;
				break;
			case opt_expect:
				ok = checkExpected(optarg) && addItem(options.expected, &options.expectedCount, optarg);
				break;
			case opt_failOn:
				ok = checkExpected(optarg) && addItem(options.failures, &options.failuresCount, optarg);
				break;
			case opt_dump:
				options.dump = true;
				break;
			case opt_help:
				usage(stdout);
				return 0;
			default:
				usage(stderr);
				return 2;
		}
	}
	if (!ok) {
		return 2;
	}

	if (argc - optind > 1 || (options.headless && argc == optind && options.loadState == NULL)) {
		usage(stderr);
		return 2;
	}
	options.rom = argv[optind];

#ifndef ZAKSIM_GUI
	if (!options.headless) {
		fputs("Built without the window, only --headless is available\n", stderr);
		return 2;
	}
#endif
	if (options.headless && options.seconds == 0) {
		fputs("--headless requires --seconds\n", stderr);
		return 2;
	}
	if (options.headless && options.paused) {
		fputs("--debug requires the window\n", stderr);
		return 2;
	}
	if (options.loadState != NULL) {
		if (options.rom != NULL || options.randomRam) {
			fputs("EPROM and RAM are a part of the state, they can't be used with --load-state\n", stderr);
			return 2;
		}
		if (options.fdcChosen) {
			fputs("The floppy disk controller is a part of the state, --fdc can't be used with --load-state\n", stderr);
			return 2;
		}
	}
	else if (options.type == machine_zak180 && options.cf != NULL) {
		fputs("ZAK180 has no CF card, use --machine zak181\n", stderr);
		return 2;
	}
	else if (options.type == machine_zak181 && (options.floppy[0] != NULL || options.floppy[1] != NULL)) {
		fputs("ZAK181 has no floppy drives, use --cf\n", stderr);
		return 2;
	}
	else if (options.type == machine_zak181 && options.fdcChosen) {
		fputs("ZAK181 has no floppy disk controller\n", stderr);
		return 2;
	}
	if (options.serial[0] != NULL && options.serial[1] != NULL &&
			strcmp(options.serial[0], "stdio") == 0 && strcmp(options.serial[1], "stdio") == 0) {
		fputs("Only one serial port can use stdio\n", stderr);
		return 2;
	}

	return -1;
}

static bool setUp(struct machine *m, struct debug *debug)
{
	char error[512];
	bool ok = true;

	if (options.randomRam) {
		machine_randomize(m, options.seed);
	}
	if (options.loadState != NULL) {
		const struct state_disks disks = {
			.floppy = { options.floppy[0], options.floppy[1] },
			.cf = options.cf,
			.readOnly = options.readOnly
		};

		ok = state_load(m, options.loadState, false, &disks, error, sizeof(error));
	}
	if (options.rom != NULL) {
		ok = machine_loadRom(m, options.rom, error, sizeof(error));
	}
	if (ok && options.font != NULL) {
		ok = machine_loadFont(m, options.font, error, sizeof(error));
	}
	for (unsigned i = 0; ok && options.loadState == NULL && i < FDC_DRIVES; ++i) {
		if (options.floppy[i] != NULL) {
			ok = fdc_insert(&m->fdc, i, options.floppy[i], options.readOnly, error, sizeof(error));
		}
	}
	if (ok && options.loadState == NULL && options.cf != NULL) {
		ok = cf_insert(&m->cf, options.cf, options.readOnly, error, sizeof(error));
	}
	for (unsigned i = 0; ok && i < options.symbolsCount; ++i) {
		ok = debug_loadSymbols(debug, options.symbols[i], error, sizeof(error));
	}
	for (unsigned i = 0; ok && i < options.breakpointsCount; ++i) {
		ok = debug_parseBreakpoint(debug, options.breakpoints[i]);
		if (!ok) {
			snprintf(error, sizeof(error), "Invalid address of a breakpoint '%s'", options.breakpoints[i]);
		}
	}
	if (ok && options.stopOnHalt) {
		ok = debug_add(debug, debug_halt, false, 0, 0) != NULL;
		snprintf(error, sizeof(error), "Too many breakpoints");
	}
	if (!ok) {
		fprintf(stderr, "%s\n", error);
		return false;
	}

	return serial_open(&m->line[0], "rs232", options.serial[0]) &&
		serial_open(&m->line[1], "usb", options.serial[1]);
}

static void typeNext(struct machine *m)
{
	unsigned key;
	bool shift;
	const char *next = options.typed;
	char c;

	if (next == NULL || *next == '\0' || m->cpu.cycles < nextKey) {
		return;
	}
	c = *next++;
	nextKey = m->cpu.cycles + KEY_CYCLES;

	if (c == '\\' && *next == 'n') {
		c = '\n';
		++next;
	}
	if (keyboard_fromAscii(c, &key, &shift)) {
		if (shift) {
			keyboard_key(&m->keyboard, 0xe1, !keyDown);
		}
		keyboard_key(&m->keyboard, key, !keyDown);
	}
	if (keyDown) {
		options.typed = next;
	}
	keyDown = !keyDown;
}

static bool endsWith(const char *data, size_t length, const char *const *texts, unsigned count)
{
	for (unsigned i = 0; i < count; ++i) {
		size_t size = strlen(texts[i]);

		if (size <= length && memcmp(data + length - size, texts[i], size) == 0) {
			return true;
		}
	}

	return false;
}

/* Everything sent by the computer goes through this function if there is a text to look for */
static void watchByte(void *ctx, unsigned channel, uint8_t byte)
{
	static char data[2][4 * MAX_EXPECTED];
	static size_t length[2];
	char *line = data[channel];

	sendByte(ctx, channel, byte);
	if (length[channel] == sizeof(data[0])) {
		length[channel] = MAX_EXPECTED;
		memmove(line, line + sizeof(data[0]) - MAX_EXPECTED, MAX_EXPECTED);
	}
	line[length[channel]++] = (char)byte;

	if (result == test_running) {
		if (endsWith(line, length[channel], options.failures, options.failuresCount)) {
			result = test_failed;
		}
		else if (endsWith(line, length[channel], options.expected, options.expectedCount)) {
			result = test_passed;
		}
	}
}

static bool poll(struct machine *m)
{
	serial_poll(&m->line[0]);
	serial_poll(&m->line[1]);
	typeNext(m);

	return !interrupted && result == test_running &&
		(options.seconds == 0 || (double)(m->cpu.cycles - started) < options.seconds * MACHINE_HZ);
}

static void put32(uint8_t *out, uint32_t value)
{
	for (unsigned i = 0; i < 4; ++i) {
		out[i] = (uint8_t)(value >> (8 * i));
	}
}

static bool saveScreenshot(const struct vga *vga, const char *path)
{
	/* 24 bits per pixel BMP, rows from the bottom to the top */
	uint8_t header[54] = { 'B', 'M' };
	FILE *file = fopen(path, "wb");
	bool ok;

	if (file == NULL) {
		perror(path);
		return false;
	}
	put32(header + 2, sizeof(header) + VGA_WIDTH * VGA_HEIGHT * 3);
	put32(header + 10, sizeof(header));
	put32(header + 14, 40);
	put32(header + 18, VGA_WIDTH);
	put32(header + 22, VGA_HEIGHT);
	put32(header + 26, 1 | 24 << 16);

	ok = fwrite(header, sizeof(header), 1, file) == 1;
	for (int y = VGA_HEIGHT - 1; y >= 0; --y) {
		uint8_t row[VGA_WIDTH * 3 + 1];

		for (unsigned x = 0; x < VGA_WIDTH; ++x) {
			uint32_t rgb = vga_rgb(vga->pixels[y][x]);

			row[3 * x] = (uint8_t)rgb;
			row[3 * x + 1] = (uint8_t)(rgb >> 8);
			row[3 * x + 2] = (uint8_t)(rgb >> 16);
		}
		ok = fwrite(row, VGA_WIDTH * 3, 1, file) == 1 && ok;
	}
	ok = (fclose(file) == 0) && ok;
	if (!ok) {
		perror(path);
	}

	return ok;
}

static void printText(const struct vga *vga)
{
	char lines[VGA_ROWS][VGA_COLS + 1];
	unsigned count = 0;

	for (unsigned i = 0; i < VGA_ROWS; ++i) {
		vga_getLine(vga, i, lines[i]);
		if (lines[i][0] != '\0') {
			count = i + 1;
		}
	}
	for (unsigned i = 0; i < count; ++i) {
		puts(lines[i]);
	}
}

/* Returns false if a breakpoint has stopped it */
static bool runHeadless(struct debug *debug)
{
	struct machine *m = debug->m;
	struct timespec start, now;

	clock_gettime(CLOCK_MONOTONIC, &start);
	do {
		if (debug_run(debug, MACHINE_HZ / 1000)) {
			fprintf(stderr, "Stopped after %.6f s: %s, PC = %04X\n",
				(double)m->cpu.cycles / MACHINE_HZ, debug->reason, m->cpu.pc);
			return false;
		}
		if (options.speed != 0) {
			double ahead;

			clock_gettime(CLOCK_MONOTONIC, &now);
			ahead = (double)(m->cpu.cycles - started) / (MACHINE_HZ * options.speed) -
				(double)(now.tv_sec - start.tv_sec) - (double)(now.tv_nsec - start.tv_nsec) / 1e9;
			if (ahead > 0.001) {
				struct timespec delay = { (time_t)ahead, (long)((ahead - (double)(time_t)ahead) * 1e9) };
				nanosleep(&delay, NULL);
			}
		}
	} while (poll(m));

	return true;
}

static void onSignal(int sig)
{
	(void)sig;
	interrupted = 1;
}

int main(int argc, char *argv[])
{
	static struct machine machine;
	static struct debug debug;
	bool ok = true, finished = true;
	int ret = parseOptions(argc, argv);

	if (ret >= 0) {
		return ret;
	}

	machine_init(&machine, options.type, options.layout);
	machine.fdc.chip = options.fdc;
	debug_init(&debug, &machine);
	if (!setUp(&machine, &debug)) {
		debug_destroy(&debug);
		machine_destroy(&machine);
		return 1;
	}

	if (options.expectedCount != 0 || options.failuresCount != 0) {
		sendByte = machine.cpu.bus.tx;
		machine.cpu.bus.tx = watchByte;
	}

	signal(SIGPIPE, SIG_IGN);
	signal(SIGINT, onSignal);
	signal(SIGTERM, onSignal);

	started = machine.cpu.cycles;
	nextKey = started + (uint64_t)(options.typeAt * MACHINE_HZ);

#ifdef ZAKSIM_GUI
	if (!options.headless) {
		const struct gui_options gui = {
			.speed = options.speed,
			.scale = options.scale,
			.paused = options.paused,
			.mute = options.mute,
			.readOnly = options.readOnly,
			.hasRom = options.rom != NULL || options.loadState != NULL,
			.serial = { options.serial[0], options.serial[1] },
			.poll = poll
		};

		ok = gui_run(&debug, &gui);
	}
	else
#endif
	{
		finished = runHeadless(&debug);
	}

	if (options.text) {
		printText(&machine.vga);
	}
	if (options.screenshot != NULL) {
		ok = saveScreenshot(&machine.vga, options.screenshot) && ok;
	}
	if (options.dump) {
		fflush(stdout);
		debug_dump(&debug, stderr);
	}
	if (options.saveState != NULL) {
		char error[512];

		if (!state_save(&machine, options.saveState, error, sizeof(error))) {
			fprintf(stderr, "%s\n", error);
			ok = false;
		}
	}
	debug_destroy(&debug);
	machine_destroy(&machine);

	if (!ok) {
		return 1;
	}
	if (options.expectedCount != 0 && result != test_passed) {
		if (result == test_running) {
			fputs("The expected text hasn't appeared\n", stderr);
		}
		return EXIT_TEST_FAILED;
	}
	if (options.failuresCount != 0 && (result == test_failed || (result == test_running && !finished))) {
		return EXIT_TEST_FAILED;
	}

	return 0;
}
