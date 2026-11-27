/**
 * @file rng.c
 * @brief xorshift64* (Vigna) rapide, sans état global (fourni, infra).
 */
#include "util/rng.h"

#include <stddef.h>

void rng_seed(rng_t *rng, uint64_t seed)
{
    if (rng == NULL) {
        return;
    }
    /* SplitMix64 pour disperser des graines proches (0, 1, 2...). */
    uint64_t z = seed + 0x9E3779B97F4A7C15ull;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    z ^= z >> 31;
    rng->state = z != 0 ? z : 0x2545F4914F6CDD1Dull;
}

uint32_t rng_next(rng_t *rng)
{
    uint64_t x = rng->state;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    rng->state = x;
    return (uint32_t)((x * 0x2545F4914F6CDD1Dull) >> 32);
}

uint32_t rng_range(rng_t *rng, uint32_t min, uint32_t max)
{
    if (min >= max) {
        return min;
    }
    uint64_t span = (uint64_t)max - (uint64_t)min + 1u;
    return min + (uint32_t)((uint64_t)rng_next(rng) % span);
}

double rng_unit(rng_t *rng)
{
    return (double)rng_next(rng) / 4294967296.0;
}
