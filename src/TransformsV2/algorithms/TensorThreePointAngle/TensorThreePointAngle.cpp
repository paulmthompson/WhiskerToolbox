/**
 * @file TensorThreePointAngle.cpp
 * @brief Implementation of the TensorThreePointAngle unary container transform.
 */

#include "TensorThreePointAngle.hpp"

#include "core/ComputeContext.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/storage/AnalogDataStorage.hpp"
#include "AnalogTimeSeries/storage/VectorAnalogDataStorage.hpp"
#include "CoreGeometry/angle.hpp"
#include "CoreGeometry/points.hpp"
#include "ParameterSchema/ParameterSchema.hpp"
#include "Tensors/RowDescriptor.hpp"
#include "Tensors/TensorData.hpp"
#include "Tensors/storage/TensorStorageBase.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/TimeIndexStorage.hpp"

#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Neuralyzer::Transforms::V2::Examples {

namespace {

constexpr std::size_t kCancelCheckStride = 16384U;

[[nodiscard]] bool resolveSixColumns(
        TensorData const & input,
        TensorThreePointAngleParams const & params,
        ComputeContext const & ctx,
        std::array<std::size_t, 6> & out_indices) {
    std::array<std::pair<std::string_view, std::string_view>, 6> const specs = {{
            {"x1_column", params.x1_column},
            {"y1_column", params.y1_column},
            {"x2_column", params.x2_column},
            {"y2_column", params.y2_column},
            {"x3_column", params.x3_column},
            {"y3_column", params.y3_column},
    }};

    auto const & dims = input.dimensions();
    for (std::size_t i = 0; i < specs.size(); ++i) {
        auto const col_opt = dims.findColumn(specs[i].second);
        if (!col_opt.has_value()) {
            ctx.logMessage("TensorThreePointAngle: required column '" +
                           std::string(specs[i].second) + "' (" +
                           std::string(specs[i].first) + ") not found in TensorData");
            return false;
        }
        out_indices[i] = col_opt.value();
    }
    return true;
}

[[nodiscard]] bool computeFromColumnSpans(
        std::array<std::span<float const>, 6> const & cols,
        std::size_t num_rows,
        bool signed_angle,
        float degenerate_eps,
        ComputeContext const & ctx,
        std::vector<float> & out_angles) {
    float const kNaN = std::numeric_limits<float>::quiet_NaN();
    for (std::size_t r = 0; r < num_rows; ++r) {
        if ((r & (kCancelCheckStride - 1U)) == 0U && ctx.shouldCancel()) {
            return false;
        }
        auto const angle = angle_between_three_points(
                Point2D<float>{cols[0][r], cols[1][r]},
                Point2D<float>{cols[2][r], cols[3][r]},
                Point2D<float>{cols[4][r], cols[5][r]},
                signed_angle,
                degenerate_eps);
        out_angles[r] = angle.value_or(kNaN);
    }
    return true;
}

}// namespace

auto tensorThreePointAngle(
        TensorData const & input,
        TensorThreePointAngleParams const & params,
        ComputeContext const & ctx) -> std::shared_ptr<AnalogTimeSeries> {
    if (input.ndim() != 2) {
        ctx.logMessage("TensorThreePointAngle: input must be 2D, got " +
                       std::to_string(input.ndim()) + "D");
        return nullptr;
    }

    if (!std::isfinite(params.degenerate_eps) || params.degenerate_eps < 0.0f) {
        ctx.logMessage("TensorThreePointAngle: degenerate_eps must be finite and >= 0");
        return nullptr;
    }

    std::array<std::size_t, 6> col_idx{};
    if (!resolveSixColumns(input, params, ctx, col_idx)) {
        return nullptr;
    }

    ctx.reportProgress(0);
    if (ctx.shouldCancel()) {
        return nullptr;
    }

    std::size_t const num_rows = input.numRows();
    std::size_t const num_cols = input.numColumns();

    auto const & row_desc = input.rows();
    auto const row_type = row_desc.type();
    auto time_frame = (row_type == RowType::TimeFrameIndex && row_desc.timeFrame())
                              ? row_desc.timeFrame()
                              : input.getTimeFrame();

    std::shared_ptr<TimeIndexStorage> time_storage;
    bool const has_time_indices = (row_type == RowType::TimeFrameIndex);
    if (has_time_indices) {
        time_storage = row_desc.timeStoragePtr();
        if (!time_storage) {
            ctx.logMessage("TensorThreePointAngle: TimeFrameIndex tensor has null TimeIndexStorage");
            return nullptr;
        }
    } else if (row_type == RowType::Ordinal && !time_frame) {
        time_storage = TimeIndexStorageFactory::createDenseFromZero(num_rows);
    } else {
        ctx.logMessage(
                "TensorThreePointAngle: requires RowType::TimeFrameIndex or untimed RowType::Ordinal; got " +
                std::string(rowTypeToString(row_type)));
        return nullptr;
    }

    std::vector<float> angles(num_rows, std::numeric_limits<float>::quiet_NaN());

    if (num_rows > 0) {
        auto const storage_type = input.storage().getStorageType();
        bool const is_contiguous = input.isContiguous();

        if (storage_type == TensorStorageType::Armadillo && is_contiguous) {
            auto const flat = input.flatData();
            if (flat.size() < num_rows * num_cols) {
                ctx.logMessage("TensorThreePointAngle: Armadillo buffer smaller than expected shape");
                return nullptr;
            }
            std::array<std::span<float const>, 6> const col_spans = {{
                    flat.subspan(col_idx[0] * num_rows, num_rows),
                    flat.subspan(col_idx[1] * num_rows, num_rows),
                    flat.subspan(col_idx[2] * num_rows, num_rows),
                    flat.subspan(col_idx[3] * num_rows, num_rows),
                    flat.subspan(col_idx[4] * num_rows, num_rows),
                    flat.subspan(col_idx[5] * num_rows, num_rows),
            }};
            if (!computeFromColumnSpans(
                        col_spans, num_rows, params.signed_angle, params.degenerate_eps, ctx, angles)) {
                return nullptr;
            }
        } else if (storage_type == TensorStorageType::Dense && is_contiguous) {
            auto const flat = input.flatData();
            if (flat.size() < num_rows * num_cols) {
                ctx.logMessage("TensorThreePointAngle: Dense buffer smaller than expected shape");
                return nullptr;
            }
            float const kNaN = std::numeric_limits<float>::quiet_NaN();
            for (std::size_t r = 0; r < num_rows; ++r) {
                if ((r & (kCancelCheckStride - 1U)) == 0U && ctx.shouldCancel()) {
                    return nullptr;
                }
                std::size_t const row_off = r * num_cols;
                auto const angle = angle_between_three_points(
                        Point2D<float>{flat[row_off + col_idx[0]], flat[row_off + col_idx[1]]},
                        Point2D<float>{flat[row_off + col_idx[2]], flat[row_off + col_idx[3]]},
                        Point2D<float>{flat[row_off + col_idx[4]], flat[row_off + col_idx[5]]},
                        params.signed_angle,
                        params.degenerate_eps);
                angles[r] = angle.value_or(kNaN);
            }
        } else {
            // Materialize each required column once (avoids 6*N virtual dispatch on Lazy/View/LibTorch)
            std::array<std::vector<float>, 6> owned_cols;
            std::array<std::span<float const>, 6> col_spans;
            for (std::size_t i = 0; i < 6; ++i) {
                if (ctx.shouldCancel()) {
                    return nullptr;
                }
                owned_cols[i] = input.getColumn(col_idx[i]);
                if (owned_cols[i].size() != num_rows) {
                    ctx.logMessage("TensorThreePointAngle: column size mismatch while reading tensor");
                    return nullptr;
                }
                col_spans[i] = owned_cols[i];
            }
            if (!computeFromColumnSpans(
                        col_spans, num_rows, params.signed_angle, params.degenerate_eps, ctx, angles)) {
                return nullptr;
            }
        }
    }

    auto analog = AnalogTimeSeries::createFromStorage(
            AnalogDataStorageWrapper(VectorAnalogDataStorage(std::move(angles))),
            std::move(time_storage));

    if (has_time_indices && time_frame) {
        analog->setTimeFrame(std::move(time_frame));
    }

    ctx.reportProgress(100);
    return analog;
}

void annotateTensorThreePointAngleSchema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    requireField(schema, "x1_column").tooltip = "Column name for first endpoint X coordinate";
    requireField(schema, "y1_column").tooltip = "Column name for first endpoint Y coordinate";
    requireField(schema, "x2_column").tooltip = "Column name for shared vertex X coordinate";
    requireField(schema, "y2_column").tooltip = "Column name for shared vertex Y coordinate";
    requireField(schema, "x3_column").tooltip = "Column name for second endpoint X coordinate";
    requireField(schema, "y3_column").tooltip = "Column name for second endpoint Y coordinate";
    requireField(schema, "signed_angle").tooltip =
            "When false, return unsigned angle in [0, 180]; when true, signed rotation in (-180, 180]";
    auto & eps_field = requireField(schema, "degenerate_eps");
    eps_field.tooltip = "Minimum allowed ray length; rows with shorter rays emit NaN";
    eps_field.min_value = 0.0;
}

}// namespace Neuralyzer::Transforms::V2::Examples
