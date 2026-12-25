/* ZAKSIM - Z80 PIO parallel port
 *
 * Strobe inputs aren't connected to anything in the computer, so in modes 0-2 there
 * is nothing that could request an interrupt. */

#include "pio.h"

#define INT_ENABLE 0x80
#define INT_AND    0x40
#define INT_HIGH   0x20
#define INT_MASK   0x10

void pio_reset(struct pio *pio)
{
	for (unsigned i = 0; i < 2; ++i) {
		pio->port[i] = (struct pio_port){
			.mode = 1,
			.direction = 0xff,
			.mask = 0xff,
			.external = pio->port[i].external
		};
	}
	pio->armed = false;
}

void pio_init(struct pio *pio)
{
	pio->port[0].external = 0xff;
	pio->port[1].external = 0xff;
	pio_reset(pio);
}

uint8_t pio_pins(const struct pio *pio, unsigned port)
{
	const struct pio_port *p = &pio->port[port];

	switch (p->mode) {
		case 0:
			return p->output;
		case 3:
			return (uint8_t)((p->output & ~p->direction) | (p->external & p->direction));
		default:
			/* Outputs in mode 2 are enabled only by the strobe */
			return p->external;
	}
}

/* An interrupt is requested when the condition becomes true */
static void pio_update(struct pio *pio, unsigned port)
{
	struct pio_port *p = &pio->port[port];
	uint8_t monitored = (uint8_t)~p->mask;
	uint8_t active;
	bool match;

	if (p->mode != 3) {
		p->match = false;
		return;
	}
	active = pio_pins(pio, port);
	if (!(p->control & INT_HIGH)) {
		active = (uint8_t)~active;
	}
	active &= monitored;
	match = (p->control & INT_AND) ? (active == monitored && monitored != 0) : (active != 0);
	if (match && !p->match && (p->control & INT_ENABLE) && p->expected != pio_mask) {
		p->pending = true;
	}
	p->match = match;
}

void pio_setExternal(struct pio *pio, unsigned port, uint8_t levels)
{
	pio->port[port].external = levels;
	pio_update(pio, port);
}

uint8_t pio_read(const struct pio *pio, unsigned addr)
{
	const struct pio_port *p = &pio->port[addr & 1];

	if (addr & 2) {
		return 0xff; /* control registers can't be read, nothing drives the bus */
	}

	return (p->mode == 0) ? p->output : pio_pins(pio, addr & 1);
}

static void pio_control(struct pio *pio, struct pio_port *p, uint8_t data)
{
	if (p->expected == pio_direction) {
		p->direction = data;
		p->expected = pio_any;
	}
	else if (p->expected == pio_mask) {
		p->mask = data;
		p->expected = pio_any;
		p->match = false;
	}
	else if (!(data & 1)) {
		p->vector = data;
	}
	else if ((data & 0xf) == 0xf) {
		p->mode = data >> 6;
		if (p->mode == 3) {
			p->expected = pio_direction;
		}
	}
	else if ((data & 0xf) == 0x7) {
		p->control = data & 0xf0;
		if (data & INT_MASK) {
			p->expected = pio_mask;
			p->pending = false;
		}
		pio->armed = false;
	}
	else if ((data & 0xf) == 0x3) {
		p->control = (uint8_t)((p->control & ~INT_ENABLE) | (data & INT_ENABLE));
		pio->armed = false;
	}
}

void pio_write(struct pio *pio, unsigned addr, uint8_t data)
{
	struct pio_port *p = &pio->port[addr & 1];

	if (addr & 2) {
		pio_control(pio, p, data);
	}
	else {
		p->output = data;
	}
	pio_update(pio, addr & 1);
}

static bool pio_requests(const struct pio_port *p)
{
	return p->pending && (p->control & INT_ENABLE);
}

bool pio_int(const struct pio *pio)
{
	const struct pio_port *a = &pio->port[0], *b = &pio->port[1];

	if (!pio->armed || a->inService) {
		return false;
	}

	return pio_requests(a) || (pio_requests(b) && !b->inService);
}

uint8_t pio_acknowledge(struct pio *pio)
{
	struct pio_port *p = pio_requests(&pio->port[0]) ? &pio->port[0] : &pio->port[1];

	if (!pio_int(pio)) {
		return 0xff;
	}
	p->pending = false;
	p->inService = true;

	return p->vector;
}

void pio_reti(struct pio *pio)
{
	if (pio->port[0].inService) {
		pio->port[0].inService = false;
	}
	else {
		pio->port[1].inService = false;
	}
}
