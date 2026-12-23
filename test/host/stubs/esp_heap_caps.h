#pragma once

#include <cstdlib>

#define MALLOC_CAP_DMA (1 << 0)
#define MALLOC_CAP_INTERNAL (1 << 1)
#define MALLOC_CAP_8BIT (1 << 2)
#define MALLOC_CAP_SPIRAM (1 << 3)

// How many blocks the code under test asked for, so a test can check that something allocates nothing.
inline int g_heap_caps_mallocs = 0;

inline void *heap_caps_malloc(size_t size, unsigned caps)
{
    (void)caps;
    g_heap_caps_mallocs++;
    return malloc(size);
}

inline void heap_caps_free(void *p)
{
    free(p);
}
