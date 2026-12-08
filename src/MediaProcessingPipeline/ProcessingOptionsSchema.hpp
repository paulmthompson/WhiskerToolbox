/**
 * @file ProcessingOptionsSchema.hpp
 * @brief ParameterSchema UI-hint annotators for ImageProcessing option structs.
 *
 * This companion header provides explicit UI annotations for the plain
 * structs defined in ImageProcessing/ProcessingOptions.hpp. Keeping these
 * hints separate avoids adding a ParameterSchema or rfl dependency to the
 * ImageProcessing library.
 */

#ifndef MEDIA_PROCESSING_PIPELINE_PROCESSING_OPTIONS_SCHEMA_HPP
#define MEDIA_PROCESSING_PIPELINE_PROCESSING_OPTIONS_SCHEMA_HPP

#include "ParameterSchema/ParameterSchema.hpp"

namespace Neuralyzer::MediaProcessing {

inline void annotateContrastOptionsSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    auto & alpha = requireField(schema, "alpha");
    alpha.tooltip = "Contrast multiplier (1.0 = no change)";
    alpha.min_value = 0.0;
    alpha.max_value = 10.0;

    auto & beta = requireField(schema, "beta");
    beta.tooltip = "Brightness offset added to each pixel";
    beta.min_value = -255.0;
    beta.max_value = 255.0;

    auto & display_min = requireField(schema, "display_min");
    display_min.tooltip = "Minimum display value (mapped to 0)";
    display_min.min_value = 0.0;
    display_min.max_value = 65535.0;

    auto & display_max = requireField(schema, "display_max");
    display_max.tooltip = "Maximum display value (mapped to 255)";
    display_max.min_value = 0.0;
    display_max.max_value = 65535.0;
}

inline void annotateGammaOptionsSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    auto & gamma = requireField(schema, "gamma");
    gamma.tooltip = "Gamma correction value (1.0 = no change, <1 = brighter, >1 = darker)";
    gamma.min_value = 0.01;
    gamma.max_value = 10.0;
    gamma.is_exclusive_min = true;
}

inline void annotateSharpenOptionsSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    auto & sigma = requireField(schema, "sigma");
    sigma.tooltip = "Sigma parameter for Gaussian sharpening kernel";
    sigma.min_value = 0.1;
    sigma.max_value = 20.0;
    sigma.is_exclusive_min = true;
}

inline void annotateClaheOptionsSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    auto & grid_size = requireField(schema, "grid_size");
    grid_size.tooltip = "Tile grid size for CLAHE (larger = more local contrast)";
    grid_size.min_value = 1.0;
    grid_size.max_value = 64.0;

    auto & clip_limit = requireField(schema, "clip_limit");
    clip_limit.tooltip = "Contrast limit for CLAHE (higher = more contrast enhancement)";
    clip_limit.min_value = 0.1;
    clip_limit.max_value = 100.0;
    clip_limit.is_exclusive_min = true;
}

inline void annotateBilateralOptionsSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    auto & diameter = requireField(schema, "diameter");
    diameter.tooltip = "Diameter of pixel neighborhood for filtering";
    diameter.min_value = 1.0;
    diameter.max_value = 25.0;

    auto & sigma_color = requireField(schema, "sigma_color");
    sigma_color.tooltip = "Filter sigma in the color space (higher = wider color range mixed)";
    sigma_color.min_value = 1.0;
    sigma_color.max_value = 200.0;

    auto & sigma_spatial = requireField(schema, "sigma_spatial");
    sigma_spatial.tooltip = "Filter sigma in the coordinate space (higher = larger area of influence)";
    sigma_spatial.min_value = 1.0;
    sigma_spatial.max_value = 200.0;
}

inline void annotateMedianOptionsSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    auto & kernel_size = requireField(schema, "kernel_size");
    kernel_size.tooltip = "Kernel size for median filter (must be odd, >= 3)";
    kernel_size.min_value = 3.0;
    kernel_size.max_value = 255.0;
}

inline void annotateMagicEraserParamsSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    auto & brush_size = requireField(schema, "brush_size");
    brush_size.tooltip = "Diameter of the eraser brush in pixels";
    brush_size.min_value = 1.0;
    brush_size.max_value = 100.0;

    auto & median_filter_size = requireField(schema, "median_filter_size");
    median_filter_size.tooltip = "Median filter kernel size for erased region (must be odd)";
    median_filter_size.min_value = 3.0;
    median_filter_size.max_value = 101.0;
}

inline void annotateColormapOptionsSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    requireField(schema, "colormap").tooltip = "Colormap to apply to grayscale images";

    auto & alpha = requireField(schema, "alpha");
    alpha.tooltip = "Alpha blending with original image (0.0 = original, 1.0 = full colormap)";
    alpha.min_value = 0.0;
    alpha.max_value = 1.0;

    requireField(schema, "normalize").tooltip =
            "Normalize image values to full range before applying colormap";
}

}// namespace Neuralyzer::MediaProcessing

#endif// MEDIA_PROCESSING_PIPELINE_PROCESSING_OPTIONS_SCHEMA_HPP
