#ifndef AMPCAT_MEASUREMENT_H
#define AMPCAT_MEASUREMENT_H

#include <stdint.h>

/* Quantize symmetrically. The old casts and integer division both biased
 * small positive currents down, including measurements near zero. */
static inline int32_t current_round(float units)
{
    /* At and above 2^23 a float is already integral. Adding 0.5 there
     * can move an odd ADC result to the next even number. */
    if (units >= 0x1p23f || units <= -0x1p23f) return (int32_t)units;
    return (int32_t)(units + (units >= 0.0f ? 0.5f : -0.5f));
}

static inline int32_t mean_100na(int64_t sum, int32_t count)
{
    return (int32_t)((sum + (sum >= 0 ? count / 2 : -count / 2)) / count);
}

#endif
