#include "line_clip.hpp"

#include "CoreGeometry/line_geometry.hpp"
#include "Lines/Line_Data.hpp"
#include "TimeFrame/ClockTicks.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "transforms/utils/variant_type_check.hpp"

#include <cmath>
#include <iostream>
#include <optional>
#include <vector>

namespace {

[[nodiscard]] std::optional<ClockTicks> resolveReferenceFrameToClockTicks(
        LineData const * line_data,
        LineData const * reference_line_data,
        int reference_frame) {
    if (reference_frame < 0) {
        return std::nullopt;
    }
    if (auto const line_tf = line_data->getTimeFrame();
        line_tf && line_tf->getTotalFrameCount() > 0) {
        if (reference_frame >= line_tf->getTotalFrameCount()) {
            return std::nullopt;
        }
        return line_tf->getTimeAtIndex(TimeFrameIndex(reference_frame));
    }
    if (auto const ref_tf = reference_line_data->getTimeFrame();
        ref_tf && ref_tf->getTotalFrameCount() > 0) {
        if (reference_frame >= ref_tf->getTotalFrameCount()) {
            return std::nullopt;
        }
        return ref_tf->getTimeAtIndex(TimeFrameIndex(reference_frame));
    }
    return ClockTicks{reference_frame};
}

}// namespace

bool validateLineClipImageSizes(
        LineData const * input_line_data,
        LineData const * reference_line_data) {

    if (!input_line_data || !reference_line_data) {
        return false;
    }

    ImageSize const input_size = input_line_data->getImageSize();
    ImageSize const reference_size = reference_line_data->getImageSize();

    if (!input_size.isDefined()) {
        std::cerr << "LineClip: Input LineData image size is undefined." << std::endl;
        return false;
    }

    if (!reference_size.isDefined()) {
        std::cerr << "LineClip: Reference LineData image size is undefined." << std::endl;
        return false;
    }

    if (input_size != reference_size) {
        std::cerr << "LineClip: Image size mismatch. Input is "
                  << input_size.width << "x" << input_size.height << ", reference is "
                  << reference_size.width << "x" << reference_size.height << "." << std::endl;
        return false;
    }

    return true;
}

///////////////////////////////////////////////////////////////////////////////

std::shared_ptr<LineData> clip_lines(
        LineData const * line_data,
        LineClipParameters const * params) {
    return clip_lines(line_data, params, [](int) {});
}

std::shared_ptr<LineData> clip_lines(
        LineData const * line_data,
        LineClipParameters const * params,
        ProgressCallback const & progressCallback) {

    auto result_line_data = std::make_shared<LineData>();

    if (!line_data || !params || !params->reference_line_data) {
        std::cerr << "LineClip: Invalid input parameters." << std::endl;
        progressCallback(100);
        return result_line_data;
    }

    if (!validateLineClipImageSizes(line_data, params->reference_line_data.get())) {
        progressCallback(100);
        return result_line_data;
    }

    result_line_data->setImageSize(line_data->getImageSize());

    // Resolve reference frame to physical ClockTicks before querying reference_line_data
    auto const ref_ticks = resolveReferenceFrameToClockTicks(
            line_data, params->reference_line_data.get(), params->reference_frame);
    if (!ref_ticks.has_value()) {
        std::cerr << "LineClip: No reference line found at frame " << params->reference_frame << std::endl;
        progressCallback(100);
        return result_line_data;
    }
    auto const reference_lines = params->reference_line_data->getAtTime(*ref_ticks);
    if (reference_lines.empty()) {
        std::cerr << "LineClip: No reference line found at frame " << params->reference_frame << std::endl;
        progressCallback(100);
        return result_line_data;
    }

    // Use the first line from the reference frame
    Line2D const & reference_line = reference_lines[0];

    size_t const total_times = line_data->getTimeCount();
    if (total_times == 0) {
        progressCallback(100);
        return result_line_data;
    }

    progressCallback(0);

    auto builder = LineData::builder();
    builder.reserve(line_data->getTotalEntryCount());

    size_t processed_times = 0;
    std::optional<TimeFrameIndex> last_time;

    for (auto const elem: line_data->elements()) {
        auto const time = elem.time();
        if (last_time.has_value() && time != *last_time) {
            processed_times++;
            int const progress = static_cast<int>(
                    std::round(static_cast<double>(processed_times) / static_cast<double>(total_times) * 100.0));
            progressCallback(progress);
        }
        last_time = time;

        auto const & line = elem.data();
        if (line.size() < 2) {
            continue;// Skip lines that are too short
        }

        // Clip the line using the reference line
        Line2D clipped_line = clip_line_at_intersection(line, reference_line, params->clip_side);

        // Add clipped line to result (only if it has at least 2 points)
        if (clipped_line.size() >= 2) {
            builder.append(time, std::move(clipped_line));
        }
    }

    result_line_data = std::move(builder).build();
    result_line_data->setImageSize(line_data->getImageSize());

    progressCallback(100);
    return result_line_data;
}

///////////////////////////////////////////////////////////////////////////////

std::string LineClipOperation::getName() const {
    return "Clip Line by Reference Line";
}

std::type_index LineClipOperation::getTargetInputTypeIndex() const {
    return typeid(std::shared_ptr<LineData>);
}

bool LineClipOperation::canApply(DataTypeVariant const & dataVariant) const {
    return canApplyToType<LineData>(dataVariant);
}

std::unique_ptr<TransformParametersBase> LineClipOperation::getDefaultParameters() const {
    return std::make_unique<LineClipParameters>();
}

DataTypeVariant LineClipOperation::execute(DataTypeVariant const & dataVariant,
                                           TransformParametersBase const * transformParameters) {
    return execute(dataVariant, transformParameters, [](int) {});
}

DataTypeVariant LineClipOperation::execute(DataTypeVariant const & dataVariant,
                                           TransformParametersBase const * transformParameters,
                                           ProgressCallback progressCallback) {

    auto const * line_data_ptr = std::get_if<std::shared_ptr<LineData>>(&dataVariant);

    if (!line_data_ptr || !(*line_data_ptr)) {
        std::cerr << "LineClipOperation::execute called with incompatible variant type or null data." << std::endl;
        return {};
    }

    LineData const * input_line_data = (*line_data_ptr).get();

    LineClipParameters const * params = nullptr;
    std::unique_ptr<TransformParametersBase> default_params_owner;

    if (transformParameters) {
        params = dynamic_cast<LineClipParameters const *>(transformParameters);
        if (!params) {
            std::cerr << "LineClipOperation::execute: Invalid parameter type. Using defaults." << std::endl;
            default_params_owner = getDefaultParameters();
            params = dynamic_cast<LineClipParameters const *>(default_params_owner.get());
        }
    } else {
        default_params_owner = getDefaultParameters();
        params = dynamic_cast<LineClipParameters const *>(default_params_owner.get());
    }

    if (!params) {
        std::cerr << "LineClipOperation::execute: Failed to get parameters." << std::endl;
        return {};
    }

    std::shared_ptr<LineData> result = clip_lines(input_line_data, params, progressCallback);

    if (!result) {
        std::cerr << "LineClipOperation::execute: 'clip_lines' failed to produce a result." << std::endl;
        return {};
    }

    return result;
}
