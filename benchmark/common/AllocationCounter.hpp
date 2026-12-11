/**
 * @file AllocationCounter.hpp
 * @brief Hardware-independent heap allocation and element transfer counters for complexity contract tests.
 *
 * Provides two deterministic mechanisms to catch O(N) -> O(N^2) memory and copy
 * regressions in Catch2 unit tests with 0% wall-clock jitter:
 *
 *  1. ScopedAllocationCounter: Hooks global operator new/delete on the calling
 *     thread (when AddressSanitizer is not active) to count exact heap
 *     allocations and total bytes allocated.
 *  2. CountedValue: A lightweight movable/copyable payload for templated
 *     containers (e.g. OwningRaggedStorage<CountedValue>) that deterministically
 *     counts constructions, copies, and moves on all platforms and sanitizers.
 */

#ifndef WHISKERTOOLBOX_BENCHMARK_ALLOCATION_COUNTER_HPP
#define WHISKERTOOLBOX_BENCHMARK_ALLOCATION_COUNTER_HPP

#include <cstddef>
#include <cstdint>

namespace wt_benchmark {

#if defined(__SANITIZE_ADDRESS__)
inline constexpr bool kAllocationCountingSupported = false;
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
inline constexpr bool kAllocationCountingSupported = false;
#else
inline constexpr bool kAllocationCountingSupported = true;
#endif
#else
inline constexpr bool kAllocationCountingSupported = true;
#endif

/// Snapshot of heap allocation activity recorded by ScopedAllocationCounter.
struct AllocationStats {
    std::size_t alloc_count{0};
    std::size_t bytes_allocated{0};
};

namespace detail {
/// Enable or disable thread-local allocation tracking (defined in AllocationHooks.cpp).
void setTrackingEnabled(bool enabled) noexcept;
/// Reset thread-local allocation counters to zero.
void resetCounters() noexcept;
/// Read current thread-local allocation counters.
[[nodiscard]] AllocationStats readCounters() noexcept;
}// namespace detail

/**
 * @brief RAII scope that counts heap allocations and bytes on the current thread.
 *
 * Only allocations executed between construction and stop()/destruction are
 * counted, excluding Catch2 macros and test harness setup.
 */
class ScopedAllocationCounter {
public:
    ScopedAllocationCounter() noexcept {
        detail::resetCounters();
        detail::setTrackingEnabled(true);
    }

    ~ScopedAllocationCounter() noexcept {
        detail::setTrackingEnabled(false);
    }

    ScopedAllocationCounter(ScopedAllocationCounter const &) = delete;
    ScopedAllocationCounter & operator=(ScopedAllocationCounter const &) = delete;
    ScopedAllocationCounter(ScopedAllocationCounter &&) = delete;
    ScopedAllocationCounter & operator=(ScopedAllocationCounter &&) = delete;

    /// Stop counting and return the recorded AllocationStats.
    [[nodiscard]] AllocationStats stop() noexcept {
        detail::setTrackingEnabled(false);
        return detail::readCounters();
    }
};

/**
 * @brief Run @p fn under a ScopedAllocationCounter and return its AllocationStats.
 *
 * The return value of @p fn is kept alive until after counting stops so that
 * container destruction is not mixed into the measurement.
 */
template<typename Fn>
[[nodiscard]] AllocationStats measureAllocations(Fn && fn) {
    ScopedAllocationCounter counter;
    auto keep_alive = fn();
    auto const stats = counter.stop();
    (void) keep_alive;
    return stats;
}

/**
 * @brief Payload type for templated containers that deterministically counts copies and moves.
 *
 * Works identically under Debug, Release, and AddressSanitizer builds.
 */
struct CountedValue {
    std::int64_t payload{0};

    static inline std::size_t constructions{0};
    static inline std::size_t copies{0};
    static inline std::size_t moves{0};

    static void resetCounts() noexcept {
        constructions = 0;
        copies = 0;
        moves = 0;
    }

    [[nodiscard]] static std::size_t totalTransfers() noexcept {
        return copies + moves;
    }

    CountedValue() noexcept { ++constructions; }
    explicit CountedValue(std::int64_t v) noexcept
        : payload(v) { ++constructions; }

    CountedValue(CountedValue const & other) noexcept
        : payload(other.payload) { ++copies; }

    CountedValue & operator=(CountedValue const & other) noexcept {
        payload = other.payload;
        ++copies;
        return *this;
    }

    CountedValue(CountedValue && other) noexcept
        : payload(other.payload) { ++moves; }

    CountedValue & operator=(CountedValue && other) noexcept {
        payload = other.payload;
        ++moves;
        return *this;
    }

    ~CountedValue() = default;
};

}// namespace wt_benchmark

#endif// WHISKERTOOLBOX_BENCHMARK_ALLOCATION_COUNTER_HPP
