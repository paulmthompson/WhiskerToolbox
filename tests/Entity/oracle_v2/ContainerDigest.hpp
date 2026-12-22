/**
 * @file ContainerDigest.hpp
 * @brief Shared bit-exact container/element hashing, element counts, and `ClockTicks` window extraction.
 *
 * Centralizes type-erased `DataTypeVariant` inspection primitives used across test verifiers:
 * a zero-allocation 64-bit streaming digest (`BitDigest64` using SplitMix64 + FNV-1a over raw
 * `std::bit_cast<std::uint32_t>(float)` bits), per-element 8-byte digests (`hashElementsBitExact`)
 * that avoid deep-copying geometries under AddressSanitizer, whole-container digests, element
 * counts, and physical `ClockTicksWindow` extraction.
 *
 * @note Test-only inspection utility under `tests/Entity/oracle_v2/`; never mutates containers,
 *       `DataManager`, or `EntityRegistry`.
 */
#ifndef NEURALYZER_TESTS_ENTITY_ORACLE_V2_CONTAINER_DIGEST_HPP
#define NEURALYZER_TESTS_ENTITY_ORACLE_V2_CONTAINER_DIGEST_HPP

#include "CoreGeometry/lines.hpp"
#include "CoreGeometry/masks.hpp"
#include "CoreGeometry/points.hpp"
#include "DataManagerTypes.hpp"
#include "Entity/Lineage/CouplingStencil.hpp"
#include "TimeFrame/ClockTicks.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"

#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

class TimeFrame;

namespace Neuralyzer::Entity::OracleV2 {

/**
 * @brief Zero-allocation 64-bit bit-exact streaming digest (FNV-1a + SplitMix64 avalanche).
 */
class BitDigest64 {
public:
    void mixU64(std::uint64_t v) noexcept {
        v ^= v >> 30U;
        v *= 0xBF58'476D'1CE4'E5B9ULL;
        v ^= v >> 27U;
        v *= 0x94D0'49BB'1331'11EBULL;
        v ^= v >> 31U;

        m_state ^= v;
        m_state *= 0x0000'0100'0000'01B3ULL;
    }

    void mixI64(std::int64_t v) noexcept {
        mixU64(static_cast<std::uint64_t>(v));
    }

    /// Mix raw IEEE-754 float bit pattern (distinguishes -0.0f from +0.0f and distinct NaNs).
    void mixF32Bits(float v) noexcept {
        mixU64(static_cast<std::uint64_t>(std::bit_cast<std::uint32_t>(v)));
    }

    /// Mix float bits after canonicalizing -0.0f -> +0.0f and all NaNs to one sentinel pattern.
    void mixF32Canonical(float v) noexcept {
        if (std::isnan(v)) {
            mixU64(0x7FC0'0000ULL);
            return;
        }
        if (v == 0.0f) {
            mixU64(0ULL);
            return;
        }
        mixF32Bits(v);
    }

    void mixBool(bool v) noexcept {
        mixU64(v ? 0x9E37'79B9'7F4A'7C15ULL : 0x517C'C1B7'2722'0A95ULL);
    }

    void mixString(std::string_view sv) noexcept {
        mixU64(sv.size());
        for (char const ch: sv) {
            m_state ^= static_cast<std::uint8_t>(ch);
            m_state *= 0x0000'0100'0000'01B3ULL;
        }
    }

    void mixPoint(Point2D<float> const & pt, bool canonical_floats = false) noexcept {
        if (canonical_floats) {
            mixF32Canonical(pt.x);
            mixF32Canonical(pt.y);
        } else {
            mixF32Bits(pt.x);
            mixF32Bits(pt.y);
        }
    }

    void mixLine(Line2D const & line, bool canonical_floats = false) noexcept {
        mixU64(line.size());
        for (auto const & pt: line) {
            mixPoint(pt, canonical_floats);
        }
    }

    void mixMask(Mask2D const & mask) noexcept {
        mixU64(mask.size());
        for (auto const & px: mask.points()) {
            mixU64(px.x);
            mixU64(px.y);
        }
    }

    [[nodiscard]] std::uint64_t value() const noexcept { return m_state; }

private:
    std::uint64_t m_state{0xCBF2'9CE4'8422'2325ULL};
};

/**
 * @brief Convert internal @p idx to physical `ClockTicks` via @p clock (linearly extrapolating at
 *        clock boundaries and falling back to 1 tick/frame when @p clock is null or empty).
 */
[[nodiscard]] ClockTicks frameIndexToClockTicks(
        TimeFrameIndex idx,
        TimeFrame const * clock) noexcept;

/**
 * @brief Return the number of elements/samples/rows stored in @p container (`0` if null or media).
 */
[[nodiscard]] std::size_t containerElementCount(DataTypeVariant const & container);

/**
 * @brief Compute one 64-bit bit-exact digest per element in container iteration order
 *        (`8 B`/element; canonicalizes `-0.0f` and `NaN` for deterministic replay equality).
 */
[[nodiscard]] std::vector<std::uint64_t> hashElementsBitExact(DataTypeVariant const & container);

/**
 * @brief Compute a single whole-container bit-exact 64-bit digest across all elements and metadata.
 */
[[nodiscard]] std::uint64_t hashContainerBitExact(DataTypeVariant const & container);

/**
 * @brief Extract per-element physical `ClockTicksWindow` `[start, end]` intervals in container
 *        iteration order using @p clock.
 */
[[nodiscard]] std::vector<Lineage::ClockTicksWindow> extractElementClockTicksWindows(
        DataTypeVariant const & container,
        TimeFrame const * clock);

}// namespace Neuralyzer::Entity::OracleV2

#endif// NEURALYZER_TESTS_ENTITY_ORACLE_V2_CONTAINER_DIGEST_HPP
