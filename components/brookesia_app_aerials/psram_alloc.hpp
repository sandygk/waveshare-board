#pragma once

#include <cstddef>
#include <cstdlib>
#include "esp_heap_caps.h"

namespace esp_brookesia::apps::aerials {

// A std allocator that takes PSRAM (internal RAM only when PSRAM is full). Plain malloc puts every block
// under 4 KB (CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL) in internal RAM, so a list of a few hundred videos built
// from small strings ate about as much internal RAM as Wi-Fi needs while a video plays.
template <typename T>
struct PsramAllocator {
    using value_type = T;

    PsramAllocator() = default;
    template <typename U>
    PsramAllocator(const PsramAllocator<U> &) {}

    T *allocate(size_t n)
    {
        void *p = heap_caps_malloc(n * sizeof(T), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (p == nullptr) {
            p = malloc(n * sizeof(T));
        }
        if (p == nullptr) {
            abort();
        }
        return (T *)p;
    }

    void deallocate(T *p, size_t)
    {
        heap_caps_free(p);
    }
};

template <typename T, typename U>
bool operator==(const PsramAllocator<T> &, const PsramAllocator<U> &)
{
    return true;
}

template <typename T, typename U>
bool operator!=(const PsramAllocator<T> &, const PsramAllocator<U> &)
{
    return false;
}

} // namespace esp_brookesia::apps::aerials
