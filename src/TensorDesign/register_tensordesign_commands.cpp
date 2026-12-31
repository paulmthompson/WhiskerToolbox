/**
 * @file register_tensordesign_commands.cpp
 * @brief Registers TensorDesign-owned commands with CommandRegistry.
 */
#include "TensorDesign/register_tensordesign_commands.hpp"

#include "Commands/Core/CommandRegistry.hpp"
#include "Commands/Core/Validation.hpp"
#include "TensorDesign/Commands/BuildTensorDesign.hpp"
#include "TensorDesign/Commands/BuildTensorDesignUIHints.hpp"
#include "TensorDesign/TensorDesignBuilder.hpp"
#include "TensorDesign/detail/CompiledRowSource.hpp"
#include "TransformsV2/io/PipelineLoader.hpp"

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <system_error>
#include <unordered_set>
#include <utility>

namespace Neuralyzer::TensorDesign {

namespace {

[[nodiscard]] commands::SubPayloadValidationResult validateDesignSpecStatic(DesignSpec const & spec) {
    commands::SubPayloadValidationResult res;
    if (auto rs_ok = detail::validateRowSourceSpec(spec.row_source); !rs_ok.has_value()) {
        res.errors.push_back(rs_ok.error().message);
    }
    if (spec.columns.empty()) {
        res.errors.emplace_back("DesignSpec must define at least one column");
    }
    std::unordered_set<std::string> seen_names;
    for (auto const & col: spec.columns) {
        if (col.name.empty() || !seen_names.insert(col.name).second) {
            res.errors.push_back("Column names must be non-empty and unique ('" + col.name + "')");
        }
        if (col.window_pipeline.has_value()) {
            if (col.source_key.empty()) {
                res.errors.push_back("Column '" + col.name + "': window_pipeline requires source_key");
            }
            auto const w_loaded = Transforms::V2::Examples::loadPipelineFromDescriptor(
                    *col.window_pipeline, /*allow_empty=*/true);
            if (!w_loaded) {
                res.errors.push_back("Column '" + col.name + "' window_pipeline: " + w_loaded.error().what());
            }
        }
        auto const loaded = Transforms::V2::Examples::loadPipelineFromDescriptor(
                col.pipeline, /*allow_empty=*/true);
        if (!loaded) {
            res.errors.push_back("Column '" + col.name + "' pipeline: " + loaded.error().what());
        }
    }
    res.valid = res.errors.empty();
    if (res.valid) {
        res.output_type = DM_DataType::Tensor;
    }
    return res;
}

[[nodiscard]] commands::SubPayloadValidationResult validateTensorDesignSubPayload(
        commands::SubPayloadSourceKind const source_kind,
        std::string const & payload,
        std::optional<DM_DataType> const /*input_type*/) {
    std::string json_text;
    if (source_kind == commands::SubPayloadSourceKind::FilePath) {
        std::error_code ec;
        if (std::filesystem::is_directory(payload, ec)) {
            return {.valid = false, .errors = {"design_json_path '" + payload + "' is a directory"}};
        }
        std::ifstream file(payload);
        if (!file.is_open()) {
            return {.valid = false, .errors = {"failed to open design_json_path '" + payload + "'"}};
        }
        std::ostringstream buf;
        buf << file.rdbuf();
        json_text = buf.str();
    } else {
        json_text = payload;
    }

    auto const spec = parseAndExpandDesignSpecJson(json_text);
    if (!spec.has_value()) {
        return {.valid = false, .errors = {"failed to parse or expand DesignSpec JSON"}};
    }
    return validateDesignSpecStatic(*spec);
}

}// namespace

void register_tensordesign_commands() {
    auto & reg = commands::CommandRegistry::instance();

    if (!reg.isKnown("BuildTensorDesign")) {
        commands::registerTypedCommand<commands::BuildTensorDesign,
                                       commands::BuildTensorDesignParams>(
                reg,
                "BuildTensorDesign",
                {.name = "BuildTensorDesign",
                 .description =
                         "Assemble a multi-column TensorData from a declarative TensorDesign JSON specification",
                 .category = "tensors",
                 .supports_undo = false,
                 .supported_data_types = {"TensorData"}},
                commands::annotateBuildTensorDesignSchema);
        commands::registerCommandSubPayloadValidator(
                "BuildTensorDesign", validateTensorDesignSubPayload);
    }
}

}// namespace Neuralyzer::TensorDesign
