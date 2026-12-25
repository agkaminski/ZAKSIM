/* ZAKSIM - panels of the debugger */

#ifndef ZAKSIM_PANELS_H_
#define ZAKSIM_PANELS_H_

#include <functional>
#include <string>

#include "imgui.h"
#include "session.h"

namespace colour {
const ImVec4 dim(.55f, .58f, .63f, 1), changed(1, .45f, .4f, 1), symbol(.95f, .8f, .45f, 1), accent(.45f, .75f, 1, 1),
	good(.4f, .9f, .5f, 1);
}

/* What a view of bytes shows */
enum class Space { logical, physical, vram, floppy0, floppy1, cf, ports };

struct HexView {
	Space space;
	uint32_t cursor = 0;
	int nibble = 0;       /* 1 - the second digit is expected */
	int follow = 0;       /* register, 0 - none */
	uint32_t followed = 0xffffffff, lastFollowed = 0xffffffff;
	uint8_t pending = 0;  /* the first digit */
	bool scroll = false;  /* to the cursor */
	int sector = 0;
	char go[64] = "";

	explicit HexView(Space s) : space(s) {}
};

class Panels {
public:
	explicit Panels(Session &session);

	/* The whole contents of the window */
	void draw();

	/* Show the current instruction */
	void goToPc();

	bool close = false; /* the user wants to hide the debugger */

private:
	struct Window {
		const char *name;
		void (Panels::*draw)();
		bool open;
	};

	Session &s;
	struct debug *d;
	struct machine *m;

	std::vector<Window> windows;
	bool resetLayout = false;
	unsigned settle = 0; /* frames until docked windows can be activated */
	unsigned seenStops = 0;

	/* Disassembly */
	uint16_t top = 0, cursor = 0;
	uint16_t bottom = 0; /* the last visible instruction */
	bool showCursor = true;
	bool physicalColumn = true, bytesColumn = true;
	bool focusGo = false, goWrong = false;
	char goText[64] = "";

	/* Dialog that changes a value */
	std::string editTitle;
	char editText[64] = "";
	uint32_t editMax = 0;
	unsigned editOpen = 0; /* frames to its opening */
	bool editWrong = false;
	std::function<void(uint32_t)> editApply;

	/* Dialog of a breakpoint */
	struct debug_breakpoint draft;
	char draftFrom[64] = "", draftTo[64] = "";
	int draftIndex = -1; /* edited, -1 - a new one */
	bool draftOpen = false;
	std::string draftError;
	int selectedBreakpoint = -1;

	char translateText[64] = "PC";

	HexView logical{Space::logical}, physical{Space::physical}, vram{Space::vram}, disk{Space::floppy1},
		ports{Space::ports};

	/* panels.cpp */
	void menu();
	void toolbar();
	void shortcuts();
	void layout(ImGuiID id, ImVec2 size);
	void command(const char *label, bool enabled, const std::function<void()> &run);
	void goTo(uint16_t addr);
	void showLogical(uint16_t addr);
	void showPhysical(uint32_t addr);
	void toggleBreakpoint(uint16_t addr);
	void enableAll(bool enable);
	int findExecute(uint16_t addr) const;
	uint16_t previous(uint16_t addr) const;
	void edit(const std::string &title, uint32_t value, unsigned digits, const std::function<void(uint32_t)> &apply);
	void editDialog();
	void editBreakpoint(int index);
	void newBreakpoint(enum debug_event event, bool isPhysical, uint32_t from, uint32_t to);
	void breakpointDialog();
	void value(const char *name, uint32_t v, uint32_t old, unsigned digits, float labelWidth,
		const std::function<void(uint32_t)> &apply);
	void disassembly();
	void registers();
	void mmu();
	void stack();
	void callStack();
	void breakpoints();

	/* panels_memory.cpp */
	void logicalMemory() { memory(logical); }
	void physicalMemory() { memory(physical); }
	void videoMemory() { memory(vram); }
	void diskImage();
	void portSpace() { memory(ports); }
	void memory(HexView &v);
	void hex(HexView &v, uint32_t size, uint32_t base);
	uint8_t peek(const HexView &v, uint32_t addr);
	void poke(const HexView &v, uint32_t addr, uint8_t data);
	bool changed(const HexView &v, uint32_t addr) const;

	/* panels_io.cpp */
	void cpuIo();
	void fdc();
	void cf();
	void pio();
	void sound();
	void video();
	void keyboard();
	bool deviceTable(const char *id);
	void port(unsigned addr, const char *name, uint8_t v, const char *format, ...) IM_FMTARGS(5);
	std::string meaning(unsigned reg) const;
};

/* Label in the first column and a text next to it */
void panels_field(const char *name, const char *format, ...) IM_FMTARGS(2);

const char *panels_fileName(const char *path);

#endif /* ZAKSIM_PANELS_H_ */
