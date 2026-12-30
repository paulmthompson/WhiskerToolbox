/**
 * @file ContainerMappingDerivation.cpp
 * @brief Implementation of fallback flat-index provenance mapping derivation for container transforms
 */
#include "TransformsV2/detail/ContainerMappingDerivation.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "DataManager/utils/DataTypeIndexBridge.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Points/Point_Data.hpp"
#include "TransformsV2/detail/ExtractElement.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>
#include <variant>
#include <vector>

namespace Neuralyzer::Transforms::V2 {

Neuralyzer::Entity::Lineage::MappingDescriptor deriveContainerTransformMapping(
        DataTypeVariant const & input,
        DataTypeVariant const & output) {
    using namespace Neuralyzer::Entity::Lineage;

    if (auto const * out_analog_ptr = std::get_if<std::shared_ptr<AnalogTimeSeries>>(&output);
        out_analog_ptr != nullptr && *out_analog_ptr != nullptr) {
        auto const & out_analog = **out_analog_ptr;

        struct FrameBlock {
            TimeFrameIndex time{0};
            std::size_t src_flat_start{0U};
            std::uint32_t src_count{0U};
        };

        auto build_ragged_to_analog = [&](auto const & ragged_input) -> MappingDescriptor {
            std::vector<FrameBlock> blocks;
            bool strictly_sorted = true;
            std::size_t src_flat_cursor = 0U;
            for (auto const & elem: ragged_input.elements()) {
                TimeFrameIndex const t = extractTime(elem);
                if (blocks.empty() || t != blocks.back().time) {
                    if (!blocks.empty() && t <= blocks.back().time) {
                        strictly_sorted = false;
                    }
                    blocks.push_back(FrameBlock{
                            .time = t,
                            .src_flat_start = src_flat_cursor,
                            .src_count = 1U});
                } else {
                    ++blocks.back().src_count;
                }
                ++src_flat_cursor;
            }

            std::size_t const out_count = out_analog.getNumSamples();
            if (blocks.size() != out_count) {
                return TimeGroupedMapping{
                        .kind = TimeGroupKind::AllToOneByTime,
                        .retained_src_frame_rle = {}};
            }

            if (!strictly_sorted) {
                std::ranges::stable_sort(blocks, {}, &FrameBlock::time);
            }

            auto const & out_time_storage = out_analog.getTimeStorage();
            if (!out_time_storage) {
                return TimeGroupedMapping{
                        .kind = TimeGroupKind::AllToOneByTime,
                        .retained_src_frame_rle = {}};
            }
            for (std::size_t dst_idx = 0U; dst_idx < out_count; ++dst_idx) {
                if (out_time_storage->getTimeFrameIndexAt(dst_idx) != blocks[dst_idx].time) {
                    return TimeGroupedMapping{
                            .kind = TimeGroupKind::AllToOneByTime,
                            .retained_src_frame_rle = {}};
                }
            }

            if (strictly_sorted) {
                if (src_flat_cursor == out_count) {
                    return AffineBijection1To1{.element_count = out_count, .src_offset = 0};
                }
                std::vector<std::pair<TimeFrameIndex, std::uint32_t>> rle_counts;
                rle_counts.reserve(blocks.size());
                for (auto const & blk: blocks) {
                    rle_counts.emplace_back(blk.time, blk.src_count);
                }
                return TimeGroupedMapping{
                        .kind = TimeGroupKind::AllToOneByTime,
                        .retained_src_frame_rle =
                                TimeGroupedMapping::encodeFrameCountsRle(rle_counts)};
            }

            std::vector<std::pair<std::size_t, std::size_t>> dst_src_pairs;
            dst_src_pairs.reserve(src_flat_cursor);
            for (std::size_t dst_idx = 0U; dst_idx < blocks.size(); ++dst_idx) {
                auto const & blk = blocks[dst_idx];
                for (std::uint32_t k = 0U; k < blk.src_count; ++k) {
                    dst_src_pairs.emplace_back(
                            dst_idx,
                            blk.src_flat_start + static_cast<std::size_t>(k));
                }
            }
            return PiecewiseRunMap::fromIndexPairs(dst_src_pairs);
        };

        if (auto const * pts = std::get_if<std::shared_ptr<PointData>>(&input);
            pts != nullptr && *pts != nullptr) {
            return build_ragged_to_analog(**pts);
        }
        if (auto const * lines = std::get_if<std::shared_ptr<LineData>>(&input);
            lines != nullptr && *lines != nullptr) {
            return build_ragged_to_analog(**lines);
        }
        if (auto const * masks = std::get_if<std::shared_ptr<MaskData>>(&input);
            masks != nullptr && *masks != nullptr) {
            return build_ragged_to_analog(**masks);
        }
        if (auto const * ragged_analog = std::get_if<std::shared_ptr<RaggedAnalogTimeSeries>>(&input);
            ragged_analog != nullptr && *ragged_analog != nullptr) {
            return build_ragged_to_analog(**ragged_analog);
        }
    }

    auto const in_count = Neuralyzer::TypeTraits::variantElementCount(input);
    auto const out_count = Neuralyzer::TypeTraits::variantElementCount(output);
    if (in_count.has_value() && out_count.has_value() && *in_count == *out_count) {
        return AffineBijection1To1{.element_count = *out_count};
    }
    return TimeGroupedMapping{
            .kind = TimeGroupKind::AllToOneByTime,
            .retained_src_frame_rle = {}};
}

}// namespace Neuralyzer::Transforms::V2
