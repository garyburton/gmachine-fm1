/* Euclidean pattern engine implementation. See euclid.h. */
#include "euclid.h"

static uint32_t eu_low_mask(uint8_t n)
{
    if (n >= 32)
        return 0xFFFFFFFFu;
    return (1u << n) - 1u;
}

int eu_is_valid(uint8_t n, uint8_t k)
{
    return n >= 1 && n <= EU_MAX_STEPS && k <= n;
}

int eu_pattern(uint32_t *mask, uint8_t n, uint8_t k, uint8_t rotation)
{
    /* The npm algorithm builds a list of buckets, each bucket a short
     * bit sequence. A uint32_t holds a whole bucket (n <= 32), so the
     * port below is allocation-free and branch-light. */
    uint32_t e[EU_MAX_STEPS];
    uint32_t l[EU_MAX_STEPS];
    uint8_t elen[EU_MAX_STEPS];
    uint8_t llen[EU_MAX_STEPS];
    uint32_t pat;
    int ne, nl, i, f, j, h, r, s;

    if (!mask)
        return -1;
    if (n == 0 || n > EU_MAX_STEPS) {
        *mask = 0;
        return -1;
    }

    /* Wrapper short-circuits, exactly as euclidean.ts. */
    if (k == 0) {
        *mask = 0;
        return 0;
    }
    if (k >= n) {
        *mask = eu_low_mask(n);
        return 0;
    }

    ne = (int)k;
    nl = (int)n - (int)k;
    for (i = 0; i < ne; i++) {
        e[i] = 1u;
        elen[i] = 1;
    }
    for (i = 0; i < nl; i++) {
        l[i] = 0u;
        llen[i] = 1;
    }

    r = ne;
    i = ne < nl ? ne : nl;
    h = 0;
    while (i > h) {
        if (h == 0)
            h = 1;
        /* e[f] = e[f] concatenated with l[f] */
        for (f = 0; f < i; f++) {
            e[f] |= l[f] << elen[f];
            elen[f] = (uint8_t)(elen[f] + llen[f]);
        }
        if (i == r) {
            /* l = l.slice(i) */
            for (j = 0; j < nl - i; j++) {
                l[j] = l[i + j];
                llen[j] = llen[i + j];
            }
            nl -= i;
        } else {
            /* l = e.slice(i); e = e.slice(0, i) */
            int old_ne = ne;
            for (j = 0; j < old_ne - i; j++) {
                l[j] = e[i + j];
                llen[j] = elen[i + j];
            }
            nl = old_ne - i;
            ne = i;
        }
        r = ne;
        i = ne < nl ? ne : nl;
    }

    pat = 0u;
    s = 0;
    for (i = 0; i < ne; i++) {
        pat |= e[i] << s;
        s += elen[i];
    }
    for (i = 0; i < nl; i++) {
        pat |= l[i] << s;
        s += llen[i];
    }

    /* result[s] = pattern[(s + r) % n] */
    r = (int)(rotation % n);
    if (r) {
        uint32_t out = 0u;
        for (s = 0; s < (int)n; s++) {
            if (pat & (1u << ((s + r) % (int)n)))
                out |= 1u << s;
        }
        pat = out;
    }

    *mask = pat & eu_low_mask(n);
    return 0;
}
