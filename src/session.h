/* ZAKSIM - state of the simulation shared by windows */

#ifndef ZAKSIM_SESSION_H_
#define ZAKSIM_SESSION_H_

#include <cstdint>
#include <string>
#include <vector>

extern "C" {
#include "debug.h"
}

/* Things that the debugger asks the main window for */
enum class Request { none, loadSymbols, saveMemory };

struct Session {
	struct debug *d;
	struct machine *m;

	bool hasRom = false; /* the computer isn't running without EPROM */
	bool paused = false;
	Request request = Request::none;

	/* State before the last run or step, to show what has changed */
	bool hasBefore = false;
	struct z180 before;
	std::vector<uint8_t> beforeRam, beforeVram;

	/* Incremented when the computer stops, panels go to the current place then */
	unsigned stops = 0;

	explicit Session(struct debug *debug);

	/* Data of the debugger may be compared with the previous state */
	bool showChanges() const { return paused && hasBefore; }
	bool changed(uint32_t physical) const;

	void remember();
	void stopped();

	void resume();
	void pause();
	void stepInto();
	void stepOver();
	void stepOut();
	void runTo(uint16_t addr);
	void reset();

	/* The whole machine was replaced by another one */
	void replaced(const char *reason);
};

#endif /* ZAKSIM_SESSION_H_ */
