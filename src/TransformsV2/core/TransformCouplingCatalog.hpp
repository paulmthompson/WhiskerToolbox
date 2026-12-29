/**
 * @file TransformCouplingCatalog.hpp
 * @brief Thread-safe catalog mapping registered `TransformsV2` names and JSON parameters to temporal `CouplingStencil`s.
 *
 * Transform algorithms remain pure value computations (`Out = F(In, Params)`) without embedding
 * provenance or temporal-support hooks inside individual algorithm `.hpp` headers. Pointwise
 * transforms resolve automatically to `PointwiseCoupling{}` with zero registration code, while
 * non-pointwise transforms pass an optional typed `CouplingStencil(Params const &)` callable directly
 * at their `ElementRegistry` registration site—reusing the registry's parameter deserializer with
 * zero duplicate `reflect-cpp` instantiations or secondary central switchboard tables.
 *
 * @note Owns runtime `(transform_name, params_json) -> CouplingStencil` lookup and shared stencil
 *       construction helpers; transform registration lives in `ElementRegistryRegistration.hpp`.
 */
#ifndef NEURALYZER_TRANSFORMS_V2_TRANSFORM_COUPLING_CATALOG_HPP
#define NEURALYZER_TRANSFORMS_V2_TRANSFORM_COUPLING_CATALOG_HPP

#include "Entity/Lineage/CouplingStencil.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>

namespace Neuralyzer::Transforms::V2 {

struct SegmentGapPolicy;

/**
 * @brief Callback extracting a @ref Neuralyzer::Entity::Lineage::CouplingStencil from serialized
 *        step parameters (`params_json`, or `"{}"` when default-configured).
 */
using StencilExtractorFn =
        std::function<Entity::Lineage::CouplingStencil(std::string_view params_json)>;

/**
 * @brief Clamp a degree-of-freedom count `n` into `[1, uint16_t::max()]` for `GlobalMomentCoupling`.
 */
[[nodiscard]] std::uint16_t clampCouplingDofs(std::size_t n) noexcept;

/**
 * @brief Build a gap-policy-aware `WindowStencil` (or `PointwiseCoupling` / `GlobalMomentCoupling`)
 *        for segmented sample-lag transforms (`AnalogDifference`, `SincInterpolation`, `TensorTemporalNeighbors`).
 */
[[nodiscard]] Entity::Lineage::CouplingStencil buildSegmentedWindowStencil(
        std::int64_t past_samples,
        std::int64_t future_samples,
        SegmentGapPolicy const & gap_policy,
        double noise_variance_gain = 1.0) noexcept;

/**
 * @brief Reusable parameter-independent callable returning `IntervalWindowCoupling{0, 0}`.
 */
struct ZeroIntervalWindowStencil {
    template<typename Params>
    [[nodiscard]] Entity::Lineage::CouplingStencil operator()(Params const & /*params*/) const noexcept {
        return Entity::Lineage::IntervalWindowCoupling{
                .pre_offset_ticks = ClockTicks{0},
                .post_offset_ticks = ClockTicks{0}};
    }
};
inline constexpr ZeroIntervalWindowStencil zeroIntervalWindowStencil{};

/**
 * @brief Reusable parameter-independent callable returning `GlobalMomentCoupling{true, 1U}`.
 */
struct GlobalSingleDofStencil {
    template<typename Params>
    [[nodiscard]] Entity::Lineage::CouplingStencil operator()(Params const & /*params*/) const noexcept {
        return Entity::Lineage::GlobalMomentCoupling{
                .couples_all_times = true,
                .estimated_dofs = 1U};
    }
};
inline constexpr GlobalSingleDofStencil globalSingleDofStencil{};

/**
 * @brief Thread-safe catalog resolving temporal neighborhood coupling for `TransformsV2` steps.
 */
class TransformCouplingCatalog {
public:
    /**
     * @brief Access the process-wide catalog populated automatically during `ElementRegistry` registration.
     */
    static TransformCouplingCatalog & instance();

    TransformCouplingCatalog() = default;

    /**
     * @brief Register or override the stencil extractor for @p transform_name.
     */
    void registerExtractor(std::string transform_name, StencilExtractorFn extractor);

    /**
     * @brief Return `true` when @p transform_name has an explicit custom extractor registered.
     */
    [[nodiscard]] bool hasExtractor(std::string_view transform_name) const;

    /**
     * @brief Resolve the temporal @ref Neuralyzer::Entity::Lineage::CouplingStencil for
     *        @p transform_name given @p params_json (`PointwiseCoupling{}` if unregistered).
     */
    [[nodiscard]] Entity::Lineage::CouplingStencil resolveStencil(
            std::string_view transform_name,
            std::string_view params_json = "{}") const;

private:
    struct TransparentStringHash {
        using is_transparent = void;
        [[nodiscard]] std::size_t operator()(std::string_view sv) const noexcept {
            return std::hash<std::string_view>{}(sv);
        }
    };

    mutable std::mutex _mutex;
    std::unordered_map<std::string, StencilExtractorFn, TransparentStringHash, std::equal_to<>>
            _extractors;
};

}// namespace Neuralyzer::Transforms::V2

#endif// NEURALYZER_TRANSFORMS_V2_TRANSFORM_COUPLING_CATALOG_HPP
