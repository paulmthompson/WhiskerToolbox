/**
 * @file TransformCouplingCatalog.hpp
 * @brief External sidecar registry mapping registered TransformsV2 names and JSON parameters to temporal `CouplingStencil`s.
 *
 * Transform algorithms remain pure value computations (`Out = F(In, Params)`) without embedding
 * provenance or temporal-support hooks inside individual algorithm headers. `TransformCouplingCatalog`
 * centralizes the mapping from `(transform_name, params_json)` to `Entity::Lineage::CouplingStencil`
 * (defaulting to `PointwiseCoupling{}` when a transform operates strictly within a single timestamp).
 *
 * @note Decoupled sidecar: adding or updating a coupling extractor requires zero edits to
 *       `ElementRegistry`, `TransformMetadata`, or `Entity` headers.
 */
#ifndef NEURALYZER_TRANSFORMS_V2_TRANSFORM_COUPLING_CATALOG_HPP
#define NEURALYZER_TRANSFORMS_V2_TRANSFORM_COUPLING_CATALOG_HPP

#include "Entity/Lineage/CouplingStencil.hpp"

#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>

namespace Neuralyzer::Transforms::V2 {

/**
 * @brief Callback extracting a @ref Neuralyzer::Entity::Lineage::CouplingStencil from serialized
 *        step parameters (`params_json`, or `"{}"` when default-configured).
 */
using StencilExtractorFn =
        std::function<Entity::Lineage::CouplingStencil(std::string_view params_json)>;

/**
 * @brief Thread-safe sidecar catalog resolving temporal neighborhood coupling for `TransformsV2` steps.
 */
class TransformCouplingCatalog {
public:
    /**
     * @brief Access the process-wide catalog pre-populated with built-in `TransformsV2` extractors.
     */
    static TransformCouplingCatalog & instance();

    TransformCouplingCatalog();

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

    void _registerBuiltInExtractors();

    mutable std::mutex _mutex;
    std::unordered_map<std::string, StencilExtractorFn, TransparentStringHash, std::equal_to<>>
            _extractors;
};

}// namespace Neuralyzer::Transforms::V2

#endif// NEURALYZER_TRANSFORMS_V2_TRANSFORM_COUPLING_CATALOG_HPP
