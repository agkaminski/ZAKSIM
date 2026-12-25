/* ZAKSIM - state of the simulation shared by windows */

#include "session.h"

#include <cstdio>

Session::Session(struct debug *debug) : d(debug), m(debug->m), before(), beforeRam(MACHINE_RAM_SIZE),
	beforeVram(sizeof(m->vga.mem))
{
}

void Session::remember()
{
	before = m->cpu;
	beforeRam.assign(m->ram, m->ram + sizeof(m->ram));
	beforeVram.assign(m->vga.mem, m->vga.mem + sizeof(m->vga.mem));
	hasBefore = true;
}

bool Session::changed(uint32_t physical) const
{
	if (!showChanges()) {
		return false;
	}
	physical &= MACHINE_RAM_SIZE - 1;
	if (physical >= m->vramBase) {
		return m->vga.mem[physical - m->vramBase] != beforeVram[physical - m->vramBase];
	}
	if (m->romOn && physical < MACHINE_ROM_SIZE) {
		return false;
	}

	return m->ram[physical] != beforeRam[physical];
}

void Session::stopped()
{
	paused = true;
	++stops;
}

void Session::resume()
{
	if (paused) {
		remember();
	}
	debug_continue(d);
	paused = false;
}

void Session::pause()
{
	if (!paused) {
		debug_continue(d); /* forget about the unfinished step */
		snprintf(d->reason, sizeof(d->reason), "by the user");
		stopped();
	}
}

void Session::stepInto()
{
	if (paused && hasRom) {
		remember();
		debug_stepInto(d);
		stopped();
	}
}

void Session::stepOver()
{
	if (paused && hasRom) {
		remember();
		if (debug_stepOver(d)) {
			stopped();
		}
		else {
			paused = false;
		}
	}
}

void Session::stepOut()
{
	if (paused && hasRom) {
		remember();
		debug_stepOut(d);
		paused = false;
	}
}

void Session::runTo(uint16_t addr)
{
	if (paused && hasRom) {
		remember();
		debug_runTo(d, addr);
		paused = false;
	}
}

void Session::reset()
{
	if (paused) {
		remember();
	}
	machine_reset(m);
	if (paused) {
		snprintf(d->reason, sizeof(d->reason), "reset");
		stopped();
	}
}

void Session::replaced(const char *reason)
{
	hasRom = true;
	hasBefore = false;
	if (paused) {
		snprintf(d->reason, sizeof(d->reason), "%s", reason);
		stopped();
	}
	else {
		debug_continue(d);
	}
}
