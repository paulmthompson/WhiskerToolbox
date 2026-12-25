/**
 * @file RowGatherGeometry.cpp
 * @brief Implementation of tensor row-pipeline gather window resolution.
 */

#include "RowGatherGeometry.hpp"

#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "TransformsV2/core/TransformPipeline.hpp"
#include "TransformsV2/io/PipelineLoader.hpp"

#include <rfl/json.hpp>

#include <algorithm>
#include <cctype>
#include <string>
#include <utility>
#include <variant>

namespace Neuralyzer::Gather {

namespace {

using Neuralyzer::Transforms::V2::PipelineError;
using Neuralyzer::Transforms::V2::PipelineErrorCode;

[[nodiscard]] bool isWhitespaceOnly(std::string_view text) {
    return std::ranges::all_of(text, [](char character) {
        return std::isspace(static_cast<unsigned char>(character)) != 0;
    });
}

[[nodiscard]] std::string errorMessage(rfl::Error const & error) {
    return error.what();
}

[[nodiscard]] std::expected<Neuralyzer::Transforms::V2::TransformPipeline, PipelineError>
loadRowPipeline(std::string_view row_pipeline_json) {
    auto pipeline_result =
            Neuralyzer::Transforms::V2::Examples::loadPipelineFromJson(
                    std::string{row_pipeline_json});
    if (!pipeline_result) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::ParameterParseError,
                .operation_name = "row_pipeline_json",
                .message = "resolveIntervalGatherWindows: failed to load row_pipeline_json: " +
                           errorMessage(pipeline_result.error())});
    }

    return std::move(pipeline_result.value());
}

[[nodiscard]] std::expected<RowPipelineGeometry, PipelineError> requireGeometryOutput(
        DataTypeVariant const & output) {
    if (auto const * intervals = std::get_if<std::shared_ptr<DigitalIntervalSeries>>(&output);
        intervals != nullptr && *intervals) {
        return RowPipelineGeometry{*intervals};
    }

    if (auto const * events = std::get_if<std::shared_ptr<DigitalEventSeries>>(&output);
        events != nullptr && *events) {
        return RowPipelineGeometry{*events};
    }

    return std::unexpected(PipelineError{
            .code = PipelineErrorCode::OutputTypeMismatch,
            .operation_name = "row_pipeline_json",
            .message = "resolveIntervalRowPipelineGeometry: row_pipeline_json must produce "
                       "DigitalIntervalSeries prepared windows or DigitalEventSeries sample times"});
}

[[nodiscard]] std::expected<void, PipelineError> verifyResolvedRowCount(
        std::shared_ptr<DigitalIntervalSeries const> const & windows,
        std::size_t expected_row_count) {
    if (!windows) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::NullContainerOutput,
                .operation_name = "row_pipeline_json",
                .message = "resolveIntervalGatherWindows: resolved row windows must not be null"});
    }

    if (windows->size() != expected_row_count) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::ShapeMismatch,
                .operation_name = "row_pipeline_json",
                .message = "resolveIntervalGatherWindows: resolved row windows changed row count"});
    }
    return {};
}

[[nodiscard]] std::expected<void, PipelineError> verifyResolvedRowCount(
        std::shared_ptr<DigitalEventSeries const> const & sample_times,
        std::size_t expected_row_count) {
    if (!sample_times) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::NullContainerOutput,
                .operation_name = "row_pipeline_json",
                .message = "resolveIntervalRowPipelineGeometry: resolved sample times must not be null"});
    }

    if (sample_times->size() != expected_row_count) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::ShapeMismatch,
                .operation_name = "row_pipeline_json",
                .message = "resolveIntervalRowPipelineGeometry: resolved sample times changed row count"});
    }
    return {};
}

}// namespace

std::expected<bool, PipelineError> isIdentityRowPipelineJson(
        std::string_view row_pipeline_json) {
    if (row_pipeline_json.empty() || isWhitespaceOnly(row_pipeline_json)) {
        return true;
    }

    auto descriptor_result =
            rfl::json::read<Neuralyzer::Transforms::V2::Examples::PipelineDescriptor>(
                    std::string{row_pipeline_json});
    if (!descriptor_result) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::ParameterParseError,
                .operation_name = "row_pipeline_json",
                .message = "isIdentityRowPipelineJson: failed to parse row_pipeline_json: " +
                           errorMessage(descriptor_result.error())});
    }

    auto const & descriptor = descriptor_result.value();
    bool const has_pre_reductions =
            descriptor.pre_reductions.has_value() &&
            !descriptor.pre_reductions.value().empty();
    return descriptor.steps.empty() && !descriptor.range_reduction.has_value() &&
           !has_pre_reductions;
}

std::expected<std::shared_ptr<DigitalIntervalSeries const>, PipelineError>
resolveIntervalGatherWindows(
        std::shared_ptr<DigitalIntervalSeries const> intervals,
        std::string_view row_pipeline_json,
        std::size_t expected_row_count) {
    auto geometry = resolveIntervalRowPipelineGeometry(
            std::move(intervals), row_pipeline_json, expected_row_count);
    if (!geometry.has_value()) {
        return std::unexpected(std::move(geometry.error()));
    }
    if (auto const * windows = std::get_if<std::shared_ptr<DigitalIntervalSeries const>>(&*geometry)) {
        return *windows;
    }

    return std::unexpected(PipelineError{
            .code = PipelineErrorCode::OutputTypeMismatch,
            .operation_name = "row_pipeline_json",
            .message = "resolveIntervalGatherWindows: row_pipeline_json produced DigitalEventSeries sample times; "
                       "use sample-time provider dispatch for this column"});
}

std::expected<RowPipelineGeometry, PipelineError>
resolveIntervalRowPipelineGeometry(
        std::shared_ptr<DigitalIntervalSeries const> intervals,
        std::string_view row_pipeline_json,
        std::size_t expected_row_count) {
    if (!intervals) {
        return std::unexpected(PipelineError{
                .code = PipelineErrorCode::MissingInputSource,
                .operation_name = "row_pipeline_json",
                .message = "resolveIntervalGatherWindows: intervals must not be null"});
    }

    auto is_identity = isIdentityRowPipelineJson(row_pipeline_json);
    if (!is_identity.has_value()) {
        return std::unexpected(std::move(is_identity.error()));
    }
    if (*is_identity) {
        if (auto ok = verifyResolvedRowCount(intervals, expected_row_count); !ok.has_value()) {
            return std::unexpected(std::move(ok.error()));
        }
        return RowPipelineGeometry{intervals};
    }

    auto row_pipeline = loadRowPipeline(row_pipeline_json);
    if (!row_pipeline.has_value()) {
        return std::unexpected(std::move(row_pipeline.error()));
    }

    DataTypeVariant const row_input =
            std::const_pointer_cast<DigitalIntervalSeries>(intervals);
    auto const row_output =
            Neuralyzer::Transforms::V2::executePipeline(row_input, *row_pipeline);
    if (!row_output.has_value()) {
        return std::unexpected(row_output.error());
    }

    auto geometry = requireGeometryOutput(*row_output);
    if (!geometry.has_value()) {
        return std::unexpected(std::move(geometry.error()));
    }

    auto count_ok = std::visit(
            [expected_row_count](auto const & resolved) -> std::expected<void, PipelineError> {
                return verifyResolvedRowCount(resolved, expected_row_count);
            },
            *geometry);
    if (!count_ok.has_value()) {
        return std::unexpected(std::move(count_ok.error()));
    }

    return geometry;
}

}// namespace Neuralyzer::Gather
