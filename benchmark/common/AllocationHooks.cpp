/**
 * @file AllocationHooks.cpp
 * @brief Thread-local global operator new/delete hooks for ScopedAllocationCounter.
 *
 * Linked ONLY into the dedicated benchmark_contracts test binary so global
 * allocator hooks never affect other test suites or production targets.
 * Automatically disabled under AddressSanitizer (which provides its own
 * operator new/delete interceptors).
 */

#include "AllocationCounter.hpp"

#include <cstdlib>
#include <new>

namespace wt_benchmark::detail {

namespace {
thread_local bool g_tracking = false;
thread_local std::size_t g_alloc_count = 0;
thread_local std::size_t g_bytes_allocated = 0;

void recordAllocation(std::size_t bytes) noexcept {
    if (g_tracking) {
        ++g_alloc_count;
        g_bytes_allocated += bytes;
    }
}
}// namespace

void setTrackingEnabled(bool enabled) noexcept {
    g_tracking = enabled;
}

void resetCounters() noexcept {
    g_alloc_count = 0;
    g_bytes_allocated = 0;
}

AllocationStats readCounters() noexcept {
    return AllocationStats{
            .alloc_count = g_alloc_count,
            .bytes_allocated = g_bytes_allocated};
}

}// namespace wt_benchmark::detail

#if !defined(__SANITIZE_ADDRESS__) && !(defined(__has_feature) && __has_feature(address_sanitizer))

namespace {

void * allocateUnaligned(std::size_t size) {
    std::size_t const req = (size == 0) ? 1 : size;
    wt_benchmark::detail::recordAllocation(req);
    void * ptr = std::malloc(req);
    if (!ptr) {
        throw std::bad_alloc();
    }
    return ptr;
}

void * allocateAligned(std::size_t size, std::align_val_t al) {
    auto const alignment = static_cast<std::size_t>(al);
    std::size_t const req = (size == 0) ? alignment : size;
    // std::aligned_alloc requires size to be a multiple of alignment.
    std::size_t const rounded = ((req + alignment - 1) / alignment) * alignment;
    wt_benchmark::detail::recordAllocation(rounded);
    void * ptr = std::aligned_alloc(alignment, rounded);
    if (!ptr) {
        throw std::bad_alloc();
    }
    return ptr;
}

}// namespace

void * operator new(std::size_t size) {
    return allocateUnaligned(size);
}

void * operator new[](std::size_t size) {
    return allocateUnaligned(size);
}

void * operator new(std::size_t size, std::nothrow_t const &) noexcept {
    std::size_t const req = (size == 0) ? 1 : size;
    wt_benchmark::detail::recordAllocation(req);
    return std::malloc(req);
}

void * operator new[](std::size_t size, std::nothrow_t const &) noexcept {
    std::size_t const req = (size == 0) ? 1 : size;
    wt_benchmark::detail::recordAllocation(req);
    return std::malloc(req);
}

void * operator new(std::size_t size, std::align_val_t al) {
    return allocateAligned(size, al);
}

void * operator new[](std::size_t size, std::align_val_t al) {
    return allocateAligned(size, al);
}

void operator delete(void * ptr) noexcept {
    std::free(ptr);
}

void operator delete[](void * ptr) noexcept {
    std::free(ptr);
}

void operator delete(void * ptr, std::size_t) noexcept {
    std::free(ptr);
}

void operator delete[](void * ptr, std::size_t) noexcept {
    std::free(ptr);
}

void operator delete(void * ptr, std::align_val_t) noexcept {
    std::free(ptr);
}

void operator delete[](void * ptr, std::align_val_t) noexcept {
    std::free(ptr);
}

void operator delete(void * ptr, std::size_t, std::align_val_t) noexcept {
    std::free(ptr);
}

void operator delete[](void * ptr, std::size_t, std::align_val_t) noexcept {
    std::free(ptr);
}

#endif
