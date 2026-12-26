/* ZAKSIM - starts ZAKOS: the bootloader from EPROM, the kernel from a floppy disk and
 * programs in their own memory, checks also the debugger
 *
 * Usage: test_zakos BOOTLOADER KERNEL INIT INIT.INI ZESH HELLO [82077aa|pc8477b] */

#include <stdlib.h>
#include <unistd.h>

#include "debug.h"
#include "fat12.h"
#include "machine.h"
#include "state.h"
#include "test.h"

static struct machine m;
static struct debug d;
static char output[65536];
static size_t outputLength;
static const char *input = "";

/* The kernel disables interrupts for longer than one character at 19200, so it would
 * lose some of them without pauses */
static bool testRx(void *ctx, unsigned channel, uint8_t *byte)
{
	static uint64_t next;

	(void)ctx;
	if (channel != 1 || *input == '\0' || m.cpu.cycles < next) {
		return false;
	}
	next = m.cpu.cycles + MACHINE_HZ / 50;
	*byte = (uint8_t)*input++;
	return true;
}

static void testTx(void *ctx, unsigned channel, uint8_t byte)
{
	(void)ctx;
	if (channel == 1 && outputLength < sizeof(output) - 1) {
		output[outputLength++] = (char)byte;
	}
}

static unsigned loadFile(const char *path, uint8_t *data, unsigned size)
{
	FILE *file = fopen(path, "rb");
	size_t length;

	if (file == NULL) {
		perror(path);
		exit(1);
	}
	length = fread(data, 1, size, file);
	fclose(file);

	return (unsigned)length;
}

static void addFile(struct fat12 *f, unsigned dir, const char *name, const char *path)
{
	static uint8_t data[65536];
	unsigned size = loadFile(path, data, sizeof(data));

	fat12_add(f, dir, name, 0x20, data, size);
}

/* Run until the text is sent to the USB port, the time is in seconds */
static bool expect(const char *text, unsigned limit)
{
	uint64_t end = m.cpu.cycles + (uint64_t)limit * MACHINE_HZ;

	while (m.cpu.cycles < end) {
		if (debug_run(&d, MACHINE_HZ / 100)) {
			fprintf(stderr, "Unexpected: %s\n", d.reason);
			return false;
		}
		if (strstr(output, text) != NULL) {
			return true;
		}
	}
	fprintf(stderr, "No '%s' in:\n%s\n", text, output);
	test_failed = 1;

	return false;
}

static bool onScreen(const char *text)
{
	char line[VGA_COLS + 1];

	for (unsigned i = 0; i < VGA_ROWS; ++i) {
		vga_getLine(&m.vga, i, line);
		if (strstr(line, text) != NULL) {
			return true;
		}
	}

	return false;
}

static char disk[] = "/tmp/zaksim-XXXXXX";

static void test_boot(char *argv[])
{
	static struct fat12 fat;
	char error[256];
	unsigned boot, bin;
	int fd = mkstemp(disk);

	fat12_init(&fat);
	boot = fat12_mkdir(&fat, "BOOT       ");
	bin = fat12_mkdir(&fat, "BIN        ");
	fat12_mkdir(&fat, "DEV        ");
	addFile(&fat, boot, "KERNEL  IMG", argv[2]);
	addFile(&fat, boot, "INIT    ZEX", argv[3]);
	addFile(&fat, boot, "INIT    INI", argv[4]);
	addFile(&fat, bin, "ZESH    ZEX", argv[5]);
	addFile(&fat, bin, "HELLO   ZEX", argv[6]);
	if (fd < 0 || write(fd, fat.data, sizeof(fat.data)) != sizeof(fat.data)) {
		perror(disk);
		exit(1);
	}
	close(fd);

	if (!machine_loadRom(&m, argv[1], error, sizeof(error)) ||
			!fdc_insert(&m.fdc, 1, disk, false, error, sizeof(error))) {
		fprintf(stderr, "%s\n", error);
		exit(1);
	}

	expect("ZAK180 Bootloader rev", 1);
	expect("Loading the kernel image...", 5);
	CHECK_EQ(m.romOn, 0);
	expect("ZAK180 Operating System rev", 30);
	CHECK_EQ(onScreen("ZAK180 Operating System rev") || onScreen("Loading the kernel"), 1);
	expect("media size: 1440 KB", 10);
	expect("rootfs has been mounted", 10);
	expect("Starting INIT", 5);
	expect("argc: 1, argv[0]: ZESH.ZEX", 10); /* a program, that was started by another one */
	CHECK_EQ(onScreen("Starting INIT"), 1);
	expect("alive", 10);

	CHECK_EQ(m.cpu.traps, 0);
}

static void test_shell(void)
{
	/* The shell shows what it got */
	outputLength = 0;
	memset(output, 0, sizeof(output));
	input = "abc123\r";
	expect("abc123\r\nline: abc123", 2);
}

static void test_debugger(void)
{
	struct debug_breakpoint *b;
	uint64_t start;
	uint16_t pc, sp;
	bool stopped = false;

	/* The kernel accesses the VRAM and is interrupted by timer 0 */
	b = debug_add(&d, debug_interrupt, false, z180_irqPrt0, z180_irqPrt0);
	stopped = debug_run(&d, MACHINE_HZ);
	CHECK_EQ(stopped, 1);
	CHECK_EQ(b->hits, 1);
	CHECK_EQ(m.cpu.ief1, 0);
	pc = m.cpu.pc;
	debug_remove(&d, 0);

	/* The same place is the beginning of the handler, on the next tick */
	b = debug_add(&d, debug_execute, true, z180_translate(&m.cpu, pc), z180_translate(&m.cpu, pc));
	start = m.cpu.cycles;
	debug_continue(&d);
	CHECK_EQ(debug_run(&d, MACHINE_HZ), 1);
	CHECK_EQ(m.cpu.pc, pc);
	CHECK_EQ(m.cpu.cycles > start, 1);
	debug_remove(&d, 0);

	/* Step over a call returns to the next instruction with the same stack */
	for (unsigned i = 0; i < 10000; ++i) {
		struct disasm code;

		debug_disasm(&d, m.cpu.pc, &code);
		if (code.bytes[0] == 0xcd && !m.cpu.halted) {
			pc = (uint16_t)(m.cpu.pc + 3);
			sp = m.cpu.sp;
			CHECK_EQ(debug_stepOver(&d), 0);
			CHECK_EQ(debug_run(&d, 10 * MACHINE_HZ), 1);
			CHECK_EQ(m.cpu.pc, pc);
			CHECK_EQ(m.cpu.sp, sp);
			break;
		}
		debug_stepInto(&d);
	}

	/* The kernel shows "alive" every 10 seconds with DMA or LDIR */
	b = debug_add(&d, debug_memoryWrite, true, m.vramBase, MACHINE_RAM_SIZE - 1);
	debug_continue(&d);
	stopped = false;
	for (unsigned i = 0; i < 1200 && !stopped; ++i) {
		stopped = debug_run(&d, MACHINE_HZ / 100);
	}
	CHECK_EQ(stopped, 1);
	CHECK_EQ(d.accessAddress >= m.vramBase, 1);
	debug_remove(&d, 0);
	CHECK_EQ(m.cpu.bus.watch == NULL, 1);
}

static void runTo(uint64_t cycles)
{
	while (m.cpu.cycles < cycles) {
		z180_step(&m.cpu);
	}
	machine_sync(&m);
}

static void test_state(void)
{
	static struct machine first;
	char path[] = "/tmp/zaksim-XXXXXX", error[256] = "";
	struct state_disks disks = { { NULL, disk }, NULL, false };
	uint64_t end;

	close(mkstemp(path));

	/* The same future after loading, whatever has happened in the meantime */
	CHECK_EQ(state_save(&m, path, error, sizeof(error)), 1);
	end = m.cpu.cycles + 11 * (uint64_t)MACHINE_HZ;
	runTo(end);
	memcpy(&first, &m, sizeof(m));
	machine_reset(&m);
	machine_randomize(&m, 2);
	runTo(m.cpu.cycles + MACHINE_HZ);

	CHECK_EQ(state_load(&m, path, true, &disks, error, sizeof(error)), 1);
	CHECK_EQ(m.debug == &d, 1);
	runTo(end);
	CHECK_EQ(m.cpu.cycles, first.cpu.cycles);
	CHECK_EQ(m.cpu.pc, first.cpu.pc);
	CHECK_EQ(memcmp(m.ram, first.ram, sizeof(m.ram)), 0);
	CHECK_EQ(memcmp(&m.vga, &first.vga, sizeof(m.vga)), 0);
	CHECK_EQ(memcmp(&m.ay, &first.ay, sizeof(m.ay)), 0);
	CHECK_EQ(m.fdc.now, first.fdc.now);
	CHECK_EQ(memcmp(m.cpu.r, first.cpu.r, sizeof(m.cpu.r)), 0);

	/* Files that can't be loaded don't change anything */
	m.type = machine_zak181;
	CHECK_EQ(state_load(&m, path, true, &disks, error, sizeof(error)), 0);
	m.type = machine_zak180;
	disks.cf = disk;
	CHECK_EQ(state_load(&m, path, true, &disks, error, sizeof(error)), 0);
	CHECK_EQ(state_load(&m, disk, true, NULL, error, sizeof(error)), 0);
	CHECK_EQ(truncate(path, 100000), 0);
	CHECK_EQ(state_load(&m, path, true, NULL, error, sizeof(error)), 0);
	CHECK_EQ(m.cpu.cycles, first.cpu.cycles);
	CHECK_EQ(image_isOpen(&m.fdc.drive[1].image), 1);
	unlink(path);
}

int main(int argc, char *argv[])
{
	if (argc != 7 && argc != 8) {
		fprintf(stderr, "Usage: test_zakos BOOTLOADER KERNEL INIT INIT.INI ZESH HELLO [82077aa|pc8477b]\n");
		return 2;
	}

	machine_init(&m, machine_zak180, keyboard_63);
	m.fdc.chip = (argc == 8 && strcmp(argv[7], "pc8477b") == 0) ? fdc_pc8477b : fdc_82077aa;
	m.cpu.bus.rx = testRx;
	m.cpu.bus.tx = testTx;
	debug_init(&d, &m);

	machine_randomize(&m, 1); /* the system can't depend on zeros in RAM */
	test_boot(argv);
	test_state();
	test_shell();
	test_debugger();

	debug_destroy(&d);
	machine_destroy(&m);

	unlink(disk);

	return test_failed;
}
