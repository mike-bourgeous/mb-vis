/*
 * Computational utilities for the visualization layer.
 * (C)2020 Mike Bourgeous
 */
#include "vis.h"

// Clamps an angle to the range [-180, 180).  If overage_out is not NULL, the
// amount that had to be subtracted will be stored in *overage_out.  The
// overage output is useful if you need to keep multiple angles in sync when
// one wraps around.
float vis_clamp_angle(float angle, float *overage_out)
{
	float overage = 360.0 * floorf((angle + 180.0) / 360.0);

	if (overage_out != NULL) {
		*overage_out = overage;
	}

	return angle - overage;
}

// Calculates the angle of the given (x, y) coordinate, in degrees from 0.0
// inclusive to 360.0 exclusive.
float atan2_degrees(float y, float x)
{
	float angle = atan2(y, x) * 180.0 / M_PI;

	if (angle < 0) {
		angle += 360.0;
	}
	if (angle >= 360.0) {
		angle -= 360.0;
	}

	return angle;
}

// Converts a linear amplitude to decibels relative to 1.0.  Divide the result
// by 2 if amp is a power rather than a voltage.
float linear_to_db(float amp)
{
	return 20 * log10f(amp);
}

// Converts decibels relative to 1.0 to a linear amplitude.
float db_to_linear(float amp)
{
	return pow(10.0, amp / 20.0);
}

// HSV range is 0..1, RGB range is 0..1.
//
// For hue, NaN is converted to 0, infinities clamped to 0 or 1, and values
// cycled otherwise (so hue 2.5 is the same as hue 0.5).
//
// Copied from fft_experiment/lib/plot/glhtui.rb
// Based on conversion values from Wikipedia
// See https://en.wikipedia.org/wiki/HSL_and_HSV#HSV_to_RGB
void hsv_to_rgb(float h, float s, float v, float *r, float *g, float *b)
{
	if (isnan(h)) {
		h = 0;
	} else if (isinf(h)) {
		if (h < 0) {
			h = 0;
		} else {
			h = 1;
		}
	} else {
		h = fmodf(h, 1.0);
	}

	float c = v * s;
	float m = v - c;

	h *= 6.0;

	float x = c * (1.0f - fabsf(fmodf(h, 2.0f) - 1.0f));

	switch((int)floorf(h)) {
		case 0:
			*r = c + m;
			*g = x + m;
			*b = m;
			break;

		case 1:
			*r = x + m;
			*g = c + m;
			*b = m;
			break;

		case 2:
			*r = m;
			*g = c + m;
			*b = x + m;
			break;

		case 3:
			*r = m;
			*g = x + m;
			*b = c + m;
			break;

		case 4:
			*r = x + m;
			*g = m;
			*b = c + m;
			break;

		default:
			*r = c + m;
			*g = m;
			*b = x + m;
			break;
	}
}

// Returns a random number between min and max.
float random_float(float min, float max)
{
	return min + (max - min) * ((float)rand() / (float)RAND_MAX);
}

// Wraps x to the range from 0 (inclusive) to y (exclusive).
double wrap_float(double x, double y)
{
	double wrapped = fmod(x, y);
	return wrapped < 0 ? wrapped + y : wrapped;
}
