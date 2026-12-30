/**
 * @file RowSourceExtractor.cpp
 * @brief Implementation of `TimeFrame` and `DataTypeVariant` row-axis extraction
 */
#include "TensorDesign/RowSourceExtractor.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Media/Media_Data.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/TimeIndexStorage.hpp"
#include "TypeTraits/DataTypeTraits.hpp"

#include <optional>
#include <ranges>
#include <type_traits>
#include <utility>
#include <variant>

namespace Neuralyzer::TensorDesign {

namespace {

using Transforms::V2::BatchVariant;
using Transforms::V2::PipelineError;
using Transforms::V2::PipelineErrorCode;
using Transforms::V2::RowInputDescriptor;

}// namespace

std::expected<ExtractedRowAxis, PipelineError> extractTimeFrameRows(
        std::shared_ptr<TimeFrame> const & tf) {
    if (!tf || tf->getTotalFrameCount() <= 0) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::MissingInputSource,
                .message = "TimeFrame row source is missing or empty"});
    }
    auto const n = static_cast<std::size_t>(tf->getTotalFrameCount());
    std::vector<ClockTicks> ticks;
    ticks.reserve(n);
    for (std::size_t r = 0U; r < n; ++r) {
        ticks.push_back(tf->getTimeAtIndex(TimeFrameIndex{static_cast<std::int64_t>(r)}));
    }
    return ExtractedRowAxis{
            .values = BatchVariant{std::move(ticks)},
            .entity_ids = nullptr,
            .row_descriptor = RowDescriptor::fromTimeIndices(
                    TimeIndexStorageFactory::createDenseFromZero(n), tf),
            .input_descriptor = {
                    .entity_kind = std::nullopt,
                    .dereferenced_value_type = typeid(ClockTicks)},
            .num_rows = n};
}

std::expected<ExtractedRowAxis, PipelineError> extractContainerRows(DataTypeVariant const & payload) {
    return std::visit(
            [](auto const & ptr) -> std::expected<ExtractedRowAxis, PipelineError> {
                using T = std::remove_reference_t<decltype(*ptr)>;
                if (!ptr) {
                    return std::unexpected(PipelineError{
                            .code = PipelineErrorCode::MissingInputSource,
                            .message = "Row source container pointer is null"});
                }
                if constexpr (TypeTraits::EntityTrackedContainer<T>) {
                    auto const collect = [&](auto && range)
                            -> std::expected<ExtractedRowAxis, PipelineError> {
                        using ValT = std::remove_cvref_t<decltype((*std::ranges::begin(range)).value())>;
                        std::vector<ValT> vals;
                        std::vector<EntityId> ids;
                        bool all_valid = true;
                        for (auto const & entry: range) {
                            vals.push_back(entry.value());
                            all_valid = all_valid && entry.id().isValid();
                            ids.push_back(entry.id());
                        }
                        if (vals.empty()) {
                            return std::unexpected(PipelineError{
                                    .code = PipelineErrorCode::ShapeMismatch,
                                    .message = "Row source container is empty"});
                        }
                        RowInputDescriptor const base =
                                Transforms::V2::rowInputDescriptorForContainer(typeid(T))
                                        .value_or(RowInputDescriptor{});
                        std::size_t const n = vals.size();
                        if (all_valid) {
                            auto shared_ids =
                                    std::make_shared<std::vector<EntityId> const>(std::move(ids));
                            return ExtractedRowAxis{
                                    .values = BatchVariant{std::move(vals)},
                                    .entity_ids = shared_ids,
                                    .row_descriptor = RowDescriptor::fromEntityIds(
                                            shared_ids, ptr->getTimeFrame()),
                                    .input_descriptor = base,
                                    .num_rows = n};
                        }
                        return ExtractedRowAxis{
                                .values = BatchVariant{std::move(vals)},
                                .entity_ids = nullptr,
                                .row_descriptor = RowDescriptor::ordinal(n),
                                .input_descriptor = {
                                        .entity_kind = std::nullopt,
                                        .dereferenced_value_type = base.dereferenced_value_type},
                                .num_rows = n};
                    };
                    if constexpr (requires { ptr->elementsView(); }) {
                        return collect(ptr->elementsView());
                    } else {
                        return collect(ptr->view());
                    }
                } else if constexpr (std::is_same_v<T, AnalogTimeSeries>) {
                    std::size_t const n = ptr->getNumSamples();
                    auto const ts = ptr->getTimeStorage();
                    auto const tf = ptr->getTimeFrame();
                    if (n == 0U || !ts || ts->size() < n) {
                        return std::unexpected(PipelineError{
                                .code = PipelineErrorCode::ShapeMismatch,
                                .message = "AnalogTimeSeries row source is empty"});
                    }
                    int const frames = tf ? tf->getTotalFrameCount() : 0;
                    std::vector<ClockTicks> ticks;
                    ticks.reserve(n);
                    for (std::size_t r = 0U; r < n; ++r) {
                        TimeFrameIndex const tfi = ts->getTimeFrameIndexAt(r);
                        ticks.push_back((frames > 0 && tfi.getValue() >= 0 && tfi.getValue() < frames)
                                                ? tf->getTimeAtIndex(tfi)
                                                : ClockTicks{tfi.getValue()});
                    }
                    return ExtractedRowAxis{
                            .values = BatchVariant{std::move(ticks)},
                            .entity_ids = nullptr,
                            .row_descriptor = RowDescriptor::fromTimeIndices(ts, tf),
                            .input_descriptor = {
                                    .entity_kind = std::nullopt,
                                    .dereferenced_value_type = typeid(ClockTicks)},
                            .num_rows = n};
                } else {
                    return std::unexpected(PipelineError{
                            .code = PipelineErrorCode::InputTypeMismatch,
                            .message = "Unsupported DataContainer row source"});
                }
            },
            payload);
}

}// namespace Neuralyzer::TensorDesign
