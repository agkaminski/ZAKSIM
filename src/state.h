/* ZAKSIM - saved state of the machine */

#ifndef ZAKSIM_STATE_H_
#define ZAKSIM_STATE_H_

#include <stdbool.h>

#include "machine.h"

/* Everything except the contents of disks, connections of serial ports and breakpoints.
 * Only the same version of the simulator can load it. */
bool state_save(struct machine *m, const char *path, char *error, unsigned errorSize);

/* Disks to be used instead of the ones that were in the machine, NULL - the same files */
struct state_disks {
	const char *floppy[FDC_DRIVES];
	const char *cf;
	bool readOnly;
};

/* On error the machine isn't changed. The type is changed too, unless keepType is set. */
bool state_load(struct machine *m, const char *path, bool keepType, const struct state_disks *disks, char *error, unsigned errorSize);

#endif /* ZAKSIM_STATE_H_ */
