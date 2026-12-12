/* Euclidean pattern engine: Bjorklund / most-even distribution.
 *
 * Port of euclid/app/lib/euclidean.ts's generateEuclideanPattern(),
 * which wraps euclidean-rhythms@3.1.1 getPattern(). Bit s of a mask is
 * step s (bit 0 = step 0), matching the npm string order.
 *
 * Platform-independent, float-free (integer only), no allocation.
 */
#pragma once
#include <stdint.h>

#define EU_MAX_STEPS 32            /* n up to 32; mask is uint32_t */

/* Build the pattern for k pulses over n steps, then rotate LEFT by
 * rotation % n: result[s] = pattern[(s + rotation) % n].
 * Returns 0 on success, <0 on invalid (n == 0 or n > EU_MAX_STEPS).
 * Wrapper semantics match euclidean.ts:
 *   k <= 0  -> zero mask
 *   k >= n  -> all n bits set
 */
int eu_pattern(uint32_t *mask, uint8_t n, uint8_t k, uint8_t rotation);

/* 1 if (n,k) is a sensible Euclidean pair: 1 <= n <= EU_MAX_STEPS and
 * k <= n. k == n is valid (all ones); k > n is accepted by
 * eu_pattern() as the wrapper's all-ones case but is not valid
 * notation. */
int eu_is_valid(uint8_t n, uint8_t k);
