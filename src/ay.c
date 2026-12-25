/* ZAKSIM - AY-3-8912 sound generator */

#include <string.h>

#include "ay.h"

/* The clock is 25.175 MHz / 16 and generators need it divided by 8. The CPU clock is
 * 6.144 MHz, so there are 25175 of their steps in 128 * 6144 CPU cycles. */
#define STEP_ADD 25175u
#define STEP_MOD (128u * 6144u)

/* Measured on the real chip, two steps are 3 dB */
static const double ay_volume[16] = {
	0, 0.0137, 0.0205, 0.0291, 0.0423, 0.0618, 0.0847, 0.1369,
	0.1691, 0.2647, 0.3527, 0.4499, 0.5704, 0.6873, 0.8482, 1
};

static const uint8_t ay_masks[16] = {
	0xff, 0x0f, 0xff, 0x0f, 0xff, 0x0f, 0x1f, 0xff, 0x1f, 0x1f, 0x1f, 0xff, 0xff, 0x0f, 0xff, 0xff
};

void ay_reset(struct ay *ay)
{
	memset(ay, 0, sizeof(*ay));
	ay->noiseShift = 1;
	ay->envelopeStep = 15;
}

void ay_select(struct ay *ay, uint8_t reg)
{
	ay->selected = reg;
}

uint8_t ay_portA(const struct ay *ay)
{
	return (ay->reg[7] & 0x40) ? ay->reg[14] : 0xff;
}

uint8_t ay_read(const struct ay *ay)
{
	if (ay->selected > 15) {
		return 0xff; /* the upper bits are the chip select */
	}
	if (ay->selected == 14) {
		return ay_portA(ay);
	}
	if (ay->selected == 15) {
		return (ay->reg[7] & 0x80) ? ay->reg[15] : 0xff; /* AY-3-8912 has no pins of the port B */
	}

	return ay->reg[ay->selected];
}

void ay_write(struct ay *ay, uint8_t data)
{
	if (ay->selected > 15) {
		return;
	}
	ay->reg[ay->selected] = data & ay_masks[ay->selected];
	if (ay->selected == 13) {
		ay->envelope = 0;
		ay->envelopeUp = (data & 0x04) != 0;
		ay->envelopeStep = ay->envelopeUp ? 0 : 15;
		ay->envelopeHold = false;
	}
}

static void ay_envelope(struct ay *ay)
{
	uint8_t shape = ay->reg[13];

	if (ay->envelopeHold) {
		return;
	}
	ay->envelopeStep += ay->envelopeUp ? 1 : -1;
	if (ay->envelopeStep >= 0 && ay->envelopeStep <= 15) {
		return;
	}

	if (!(shape & 0x08)) {
		ay->envelopeStep = 0;
		ay->envelopeHold = true;
	}
	else if (shape & 0x01) {
		/* Hold the last level, or the opposite one with Alternate */
		ay->envelopeStep = (ay->envelopeUp != ((shape & 0x02) != 0)) ? 15 : 0;
		ay->envelopeHold = true;
	}
	else {
		if (shape & 0x02) {
			ay->envelopeUp = !ay->envelopeUp;
		}
		ay->envelopeStep = ay->envelopeUp ? 0 : 15;
	}
}

unsigned ay_amplitude(const struct ay *ay, unsigned channel)
{
	uint8_t volume = ay->reg[8 + channel];

	return (volume & 0x10) ? (unsigned)ay->envelopeStep : volume & 0xfu;
}

static void ay_step(struct ay *ay)
{
	uint8_t mixer = ay->reg[7];
	unsigned period;

	for (unsigned i = 0; i < 3; ++i) {
		period = (ay->reg[2 * i + 1] & 0xfu) << 8 | ay->reg[2 * i];
		if (++ay->tone[i] >= period) {
			ay->tone[i] = 0;
			ay->level[i] = !ay->level[i];
		}
	}

	period = ay->reg[6];
	if (++ay->noise >= period) {
		ay->noise = 0;
		ay->noiseHalf = !ay->noiseHalf;
		if (ay->noiseHalf) {
			ay->noiseShift = ay->noiseShift >> 1 | ((ay->noiseShift ^ ay->noiseShift >> 3) & 1) << 16;
		}
	}

	/* 16 levels of the envelope in 256 clocks for each unit of the period */
	period = 2 * ((unsigned)ay->reg[12] << 8 | ay->reg[11]);
	if (++ay->envelope >= ((period != 0) ? period : 1)) {
		ay->envelope = 0;
		ay_envelope(ay);
	}

	for (unsigned i = 0; i < 3; ++i) {
		bool tone = ay->level[i] || (mixer & (0x01u << i));
		bool noise = (ay->noiseShift & 1) || (mixer & (0x08u << i));

		if (tone && noise) {
			ay->sum += ay_volume[ay_amplitude(ay, i)];
		}
	}
	++ay->sumCount;
}

static void ay_sample(struct ay *ay)
{
	double value = (ay->sumCount != 0) ? ay->sum / (3 * ay->sumCount) : ay->dc;

	ay->sum = 0;
	ay->sumCount = 0;

	/* There is a capacitor on the way to the speaker */
	ay->dc += (value - ay->dc) * 0.002;
	if (ay->count == AY_FIFO) {
		ay->head = (ay->head + 1) % AY_FIFO;
		--ay->count;
	}
	ay->samples[(ay->head + ay->count) % AY_FIFO] = (int16_t)((value - ay->dc) * 32000);
	++ay->count;
}

void ay_run(struct ay *ay, unsigned cycles)
{
	while (cycles != 0) {
		/* Not more than one step or sample at once */
		unsigned part = (cycles > 31) ? 31 : cycles;

		cycles -= part;
		ay->clock += part * STEP_ADD;
		if (ay->clock >= STEP_MOD) {
			ay->clock -= STEP_MOD;
			ay_step(ay);
		}
		ay->sampleClock += part;
		if (ay->sampleClock >= 6144000 / AY_RATE) {
			ay->sampleClock -= 6144000 / AY_RATE;
			ay_sample(ay);
		}
	}
}

size_t ay_samples(struct ay *ay, int16_t *out, size_t max)
{
	size_t count = (ay->count < max) ? ay->count : max;

	for (size_t i = 0; i < count; ++i) {
		out[i] = ay->samples[ay->head];
		ay->head = (ay->head + 1) % AY_FIFO;
	}
	ay->count -= count;

	return count;
}
