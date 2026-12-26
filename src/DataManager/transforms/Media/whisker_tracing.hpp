#ifndef REFACTORED_WHISKER_TRACING_HPP
#define REFACTORED_WHISKER_TRACING_HPP

#include "transforms/data_transforms.hpp"

#include "CoreGeometry/ImageSize.hpp"
#include "Lines/Line_Data.hpp"
#include "Media/Media_Data.hpp"
#include "TimeFrame/ClockTicks.hpp"

#include <memory>
#include <string>
#include <typeindex>
#include <vector>

// Forward declaration
namespace whisker {
class WhiskerTracker;
struct Line2D;
}// namespace whisker

class MaskData;

/**
 * @brief Converts mask data at a physical clock tick to a binary mask image sized to the media frame.
 * @param mask_data Mask container to query (may be nullptr, returning an all-zero buffer).
 * @param time Physical clock tick resolved against @p mask_data's own TimeFrame.
 * @param image_size Target media dimensions (width x height) for the output binary buffer.
 * @return Row-major binary buffer of size width * height (0 or 255).
 */
std::vector<uint8_t> convert_mask_to_binary(MaskData const * mask_data,
                                            ClockTicks time,
                                            ImageSize const & image_size);

/**
 * @brief Parameters for whisker tracing operation
 */
struct WhiskerTracingParameters : public TransformParametersBase {
    bool use_processed_data = true;
    int clip_length = 0;
    float whisker_length_threshold = 50.0f;
    int batch_size = 100;
    bool use_parallel_processing = true;
    bool use_mask_data = false;
    std::shared_ptr<MaskData> mask_data;
    std::shared_ptr<whisker::WhiskerTracker> tracker;
    size_t queue_size = 20;
    // Note: producer_threads is no longer needed as the pipeline uses a single producer
};

/**
 * @brief Whisker tracing operation that detects whiskers in media data
 */
class WhiskerTracingOperation final : public TransformOperation {
public:
    [[nodiscard]] std::string getName() const override;
    [[nodiscard]] std::type_index getTargetInputTypeIndex() const override;
    [[nodiscard]] bool canApply(DataTypeVariant const & dataVariant) const override;
    [[nodiscard]] std::unique_ptr<TransformParametersBase> getDefaultParameters() const override;

    DataTypeVariant execute(DataTypeVariant const & dataVariant,
                            TransformParametersBase const * transformParameters) override;

    DataTypeVariant execute(DataTypeVariant const & dataVariant,
                            TransformParametersBase const * transformParameters,
                            ProgressCallback progressCallback) override;

private:
    static Line2D convert_to_Line2D(whisker::Line2D const & whisker_line);
    static void clip_whisker(Line2D & line, int clip_length);

    std::vector<Line2D> trace_single_image(whisker::WhiskerTracker & whisker_tracker,
                                           std::vector<uint8_t> const & image_data,
                                           ImageSize const & image_size,
                                           int clip_length,
                                           MaskData const * mask_data = nullptr,
                                           ClockTicks time = ClockTicks{0});

    std::vector<std::vector<Line2D>> trace_multiple_images(
            whisker::WhiskerTracker & whisker_tracker,
            std::vector<std::vector<uint8_t>> const & images,
            ImageSize const & image_size,
            int clip_length,
            MaskData const * mask_data = nullptr,
            std::vector<ClockTicks> const & times = {});
};

#endif// REFACTORED_WHISKER_TRACING_HPP
