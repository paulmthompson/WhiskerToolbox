/**
 * @file ContainerMappingDerivation.hpp
 * @brief Fallback flat-index provenance mapping derivation for single-input container transforms
 *
 * When a registered container transform does not populate an explicit `MappingDescriptor` into
 * `ComputeContext::output_mapping`, `deriveContainerTransformMapping` inspects the input and output
 * `DataTypeVariant` payloads to synthesize the narrowest valid `Entity::Lineage::MappingDescriptor`.
 * Ragged-to-`AnalogTimeSeries` frame reductions emit an exact `AffineBijection1To1` (sorted
 * single-item frames), `TimeGroupedMapping` RLE summary (sorted multi-item frames), or chronological
 * `PiecewiseRunMap` (unsorted ragged storage blocks); equal-cardinality pairs fall back to identity
 * `AffineBijection1To1`, and general shape-changing transforms fall back to `TimeGroupedMapping`.
 *
 * @note Internal `TransformsV2` helper shared between `TransformPipeline` and `DataManagerIntegration`;
 *       pure index composition and stencil algebra live in `Entity::Lineage`.
 */
#ifndef NEURALYZER_V2_DETAIL_CONTAINER_MAPPING_DERIVATION_HPP
#define NEURALYZER_V2_DETAIL_CONTAINER_MAPPING_DERIVATION_HPP

#include "DataManager/DataManagerTypes.hpp"
#include "Entity/Lineage/IndexMappings.hpp"

namespace Neuralyzer::Transforms::V2 {

/**
 * @brief Derive the fallback flat-index provenance mapping for a single-input container transform step
 *        that did not emit an explicit `ComputeContext::output_mapping`.
 */
[[nodiscard]] Neuralyzer::Entity::Lineage::MappingDescriptor deriveContainerTransformMapping(
        DataTypeVariant const & input,
        DataTypeVariant const & output);

}// namespace Neuralyzer::Transforms::V2

#endif// NEURALYZER_V2_DETAIL_CONTAINER_MAPPING_DERIVATION_HPP
