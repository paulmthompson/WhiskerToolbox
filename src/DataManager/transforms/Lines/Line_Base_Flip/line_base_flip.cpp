#include "line_base_flip.hpp"

#include "CoreGeometry/line_geometry.hpp"
#include "Lines/Line_Data.hpp"
#include "transforms/utils/variant_type_check.hpp"

#include <cmath>
#include <optional>

bool LineBaseFlipTransform::canApply(DataTypeVariant const & dataVariant) const {
    return canApplyToType<LineData>(dataVariant);
}

DataTypeVariant LineBaseFlipTransform::execute(DataTypeVariant const & dataVariant,
                                               TransformParametersBase const * transformParameters) {
    // Default progress callback that does nothing
    auto defaultCallback = [](int) {};
    return execute(dataVariant, transformParameters, defaultCallback);
}

DataTypeVariant LineBaseFlipTransform::execute(DataTypeVariant const & dataVariant,
                                               TransformParametersBase const * transformParameters,
                                               ProgressCallback progressCallback) {
    if (!canApply(dataVariant)) {
        return dataVariant;
    }

    auto const & input_line_data = std::get<std::shared_ptr<LineData>>(dataVariant);
    if (!input_line_data) {
        return dataVariant;
    }

    // Cast parameters
    auto const * params = dynamic_cast<LineBaseFlipParameters const *>(transformParameters);
    if (!params) {
        return dataVariant;
    }

    size_t const total_times = input_line_data->getTimeCount();
    if (total_times == 0) {
        auto output_line_data = std::make_shared<LineData>();
        output_line_data->setImageSize(input_line_data->getImageSize());
        progressCallback(100);
        return output_line_data;
    }

    progressCallback(0);

    auto builder = LineData::builder();
    builder.reserve(input_line_data->getTotalEntryCount());

    size_t processed_times = 0;
    std::optional<TimeFrameIndex> last_time;
    for (auto const elem: input_line_data->elements()) {
        auto const time = elem.time();
        if (last_time.has_value() && time != *last_time) {
            processed_times++;
            int const progress = static_cast<int>(
                    std::round(static_cast<double>(processed_times) / static_cast<double>(total_times) * 100.0));
            progressCallback(progress);
        }
        last_time = time;

        auto const & line = elem.data();
        if (line.empty()) {
            continue;
        }

        Line2D processed_line;
        if (is_distal_end_closer(line, params->reference_point)) {
            processed_line = reverse_line(line);
        } else {
            processed_line = line;
        }

        if (!processed_line.empty()) {
            builder.append(time, std::move(processed_line));
        }
    }

    auto output_line_data = std::move(builder).build();
    output_line_data->setImageSize(input_line_data->getImageSize());

    progressCallback(100);
    return output_line_data;
}
