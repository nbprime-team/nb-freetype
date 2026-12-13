/* nbshim.c -- the handful of libc routines FreeType calls, for the module.
 *
 * WHY THIS IS NOT A CONVENIENCE: the module is loaded into an application that
 * was linked -nostdlib.  There is no libc to link against, and resolving
 * `memcpy` through the loader is exactly what the module format cannot do.  So
 * the module carries its own, compiled -fno-builtin so the compiler cannot turn
 * these back into calls to themselves.
 *
 * qsort is here because FreeType's psnames module sorts name records; it is a
 * shell sort, which is plenty for the few hundred strings involved and has no
 * recursion (no stack surprises in a 32 KB-ish frame budget).
 */
#include <stddef.h>

typedef unsigned int nb_size;

void *memcpy(void *dst, const void *src, nb_size n)
{
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    while (n >= 8) {
        d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d[3] = s[3];
        d[4] = s[4]; d[5] = s[5]; d[6] = s[6]; d[7] = s[7];
        d += 8; s += 8; n -= 8;
    }
    while (n--) *d++ = *s++;
    return dst;
}

void *memmove(void *dst, const void *src, nb_size n)
{
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    if (d == s || n == 0) return dst;
    if (d < s) return memcpy(dst, src, n);
    d += n; s += n;
    while (n--) *--d = *--s;
    return dst;
}

void *memset(void *dst, int v, nb_size n)
{
    unsigned char *d = (unsigned char *)dst;
    while (n--) *d++ = (unsigned char)v;
    return dst;
}

int memcmp(const void *a, const void *b, nb_size n)
{
    const unsigned char *x = (const unsigned char *)a;
    const unsigned char *y = (const unsigned char *)b;
    while (n--) {
        if (*x != *y) return (int)*x - (int)*y;
        ++x; ++y;
    }
    return 0;
}

nb_size strlen(const char *s)
{
    nb_size n = 0;
    while (s[n]) ++n;
    return n;
}

int strcmp(const char *a, const char *b)
{
    while (*a && *a == *b) { ++a; ++b; }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

int strncmp(const char *a, const char *b, nb_size n)
{
    while (n && *a && *a == *b) { ++a; ++b; --n; }
    if (!n) return 0;
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

char *strcpy(char *d, const char *s)
{
    char *r = d;
    while ((*d++ = *s++) != 0) ;
    return r;
}

char *strstr(const char *hay, const char *needle)
{
    nb_size n = strlen(needle);
    if (!n) return (char *)hay;
    while (*hay) {
        nb_size i = 0;
        while (i < n && hay[i] && hay[i] == needle[i]) ++i;
        if (i == n) return (char *)hay;
        ++hay;
    }
    return 0;
}

void qsort(void *base, nb_size n, nb_size size,
           int (*cmp)(const void *, const void *))
{
    unsigned char *b = (unsigned char *)base;
    nb_size gap, i;

    /* Shell sort with a halving gap: no recursion, O(n^1.5)-ish, stable enough
     * for the name tables and orders of magnitude below FreeType's own work. */
    for (gap = n / 2; gap > 0; gap /= 2) {
        for (i = gap; i < n; ++i) {
            unsigned char tmp[64];
            nb_size j = i;
            unsigned char *cur = b + i * size;
            nb_size k;
            if (size > sizeof tmp) return;      /* never happens; refuse silly */
            for (k = 0; k < size; ++k) tmp[k] = cur[k];
            while (j >= gap && cmp(b + (j - gap) * size, tmp) > 0) {
                unsigned char *from = b + (j - gap) * size;
                unsigned char *to = b + j * size;
                for (k = 0; k < size; ++k) to[k] = from[k];
                j -= gap;
            }
            {
                unsigned char *to = b + j * size;
                for (k = 0; k < size; ++k) to[k] = tmp[k];
            }
        }
    }
}
