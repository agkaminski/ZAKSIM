/* ZAKSIM - windows: the monitor and the debugger */

#ifndef ZAKSIM_GUI_H_
#define ZAKSIM_GUI_H_

#include <stdbool.h>

#include "debug.h"

/* Called at least every millisecond of the simulated time, returns false to quit */
typedef bool (*gui_poll_t)(struct machine *m);

struct gui_options {
	double speed;  /* 0 - as fast as possible */
	int scale;     /* 0 - choose automatically */
	bool paused;   /* begin in the debugger */
	bool mute;
	bool readOnly; /* for images inserted later */
	const char *rom;       /* NULL - none was loaded */
	const char *serial[2]; /* connections made already, may be NULL */
	gui_poll_t poll;
};

/* Returns after the window is closed, false on error */
bool gui_run(struct debug *debug, const struct gui_options *options);

#endif /* ZAKSIM_GUI_H_ */
