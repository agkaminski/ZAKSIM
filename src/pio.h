/* ZAKSIM - Z80 PIO parallel port */

#ifndef ZAKSIM_PIO_H_
#define ZAKSIM_PIO_H_

#include <stdbool.h>
#include <stdint.h>

struct pio_port {
	uint8_t mode;      /* 0 - output, 1 - input, 2 - bidirectional, 3 - control */
	uint8_t output;    /* output register */
	uint8_t direction; /* mode 3, 1 - input */
	uint8_t mask;      /* mode 3, 0 - monitored */
	uint8_t vector;
	uint8_t control;   /* interrupt control word */
	enum { pio_any, pio_direction, pio_mask } expected; /* the next control word */
	bool match;        /* state of the condition in mode 3 */
	bool pending, inService;
	uint8_t external;  /* levels driven by the connected hardware */
};

struct pio {
	struct pio_port port[2];
	bool armed; /* the interrupt logic has seen M1 since it was enabled */
};

/* Everything but levels of external signals */
void pio_reset(struct pio *pio);

/* External signals aren't connected, pull-ups keep them high */
void pio_init(struct pio *pio);

/* Address: bit 0 - port B, bit 1 - control */
uint8_t pio_read(const struct pio *pio, unsigned addr);
void pio_write(struct pio *pio, unsigned addr, uint8_t data);

/* Change levels of external signals */
void pio_setExternal(struct pio *pio, unsigned port, uint8_t levels);

/* Levels on the pins */
uint8_t pio_pins(const struct pio *pio, unsigned port);

/* Active level of INT */
bool pio_int(const struct pio *pio);

uint8_t pio_acknowledge(struct pio *pio);

void pio_reti(struct pio *pio);

#endif /* ZAKSIM_PIO_H_ */
