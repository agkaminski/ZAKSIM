/* ZAKSIM - AY-3-8912 sound generator */

#ifndef ZAKSIM_AY_H_
#define ZAKSIM_AY_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define AY_RATE 48000 /* samples per second */
#define AY_FIFO 8192

struct ay {
	uint8_t reg[16];
	uint8_t selected;

	/* Generators, clocked by CLOCK / 8 */
	unsigned tone[3];
	bool level[3];
	unsigned noise, noiseShift;
	bool noiseHalf;
	unsigned envelope;
	int envelopeStep; /* 0-15, counts down or up */
	bool envelopeUp, envelopeHold;

	/* Resampling */
	uint32_t clock;
	uint32_t sampleClock;
	double sum;
	unsigned sumCount;
	double dc;

	int16_t samples[AY_FIFO];
	size_t head, count;
};

void ay_reset(struct ay *ay);

/* Advance by CPU clock cycles */
void ay_run(struct ay *ay, unsigned cycles);

void ay_select(struct ay *ay, uint8_t reg);
uint8_t ay_read(const struct ay *ay);
void ay_write(struct ay *ay, uint8_t data);

/* Levels on pins of the port A. As an input it's pulled up. */
uint8_t ay_portA(const struct ay *ay);

/* Current amplitude of a channel, 0-15 */
unsigned ay_amplitude(const struct ay *ay, unsigned channel);

/* Take ready samples, returns their number. Samples that nobody takes are dropped. */
size_t ay_samples(struct ay *ay, int16_t *out, size_t max);

#endif /* ZAKSIM_AY_H_ */
