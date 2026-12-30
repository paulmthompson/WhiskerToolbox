/**
 * @file BuildTensorDesign.cpp
 * @brief Implementation of BuildTensorDesign command.
 */
#include "TensorDesign/Commands/BuildTensorDesign.hpp"

#include "Commands/Core/CommandContext.hpp"
#include "Commands/Core/VariableSubstitution.hpp"
#include "DataManager/DataManager.hpp"
#include "TensorDesign/CompiledTensorDesignPlan.hpp"
#include "TensorDesign/TensorDesignBuilder.hpp"
#include "Tensors/TensorData.hpp"

#include <rfl/json.hpp>

#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace commands {

namespace {

constexpr std::string_view kCommandName = "BuildTensorDesign";

}// namespace

BuildTensorDesign::BuildTensorDesign(BuildTensorDesignParams params)
    : _params(std::move(params)) {}

std::string BuildTensorDesign::commandName() const {
    return std::string(kCommandName);
}

std::string BuildTensorDesign::toJson() const {
    return rfl::json::write(_params);
}

CommandResult BuildTensorDesign::execute(CommandContext const & ctx) {
    if (!ctx.data_manager) {
        return CommandResult::error(
                std::string(kCommandName) + " requires CommandContext::data_manager");
    }

    bool const has_path =
            _params.design_json_path.has_value() && !_params.design_json_path->empty();
    bool const has_inline_str =
            _params.inline_design_json.has_value() && !_params.inline_design_json->empty();
    bool const has_inline_obj = _params.inline_design.has_value();
    int const source_count =
            static_cast<int>(has_path) + static_cast<int>(has_inline_str) + static_cast<int>(has_inline_obj);
    if (source_count != 1) {
        return CommandResult::error(
                std::string(kCommandName) +
                ": specify exactly one of 'design_json_path', 'inline_design', or 'inline_design_json'");
    }

    std::string design_json;
    if (has_path) {
        std::string const & path = _params.design_json_path.value();
        std::error_code ec;
        if (std::filesystem::is_directory(path, ec)) {
            return CommandResult::error(
                    std::string(kCommandName) + ": failed to open design_json_path '" +
                    path + "' (path is a directory)");
        }
        std::ifstream file(path);
        if (!file.is_open()) {
            return CommandResult::error(
                    std::string(kCommandName) + ": failed to open design_json_path '" +
                    path + "'");
        }
        std::ostringstream buffer;
        buffer << file.rdbuf();
        if (!file.good() && !file.eof()) {
            return CommandResult::error(
                    std::string(kCommandName) + ": failed to read design_json_path '" +
                    path + "'");
        }
        design_json = buffer.str();
    } else if (_params.inline_design.has_value()) {
        design_json = normalizeJsonNumbers(rfl::json::write(*_params.inline_design));
    } else if (_params.inline_design_json.has_value()) {
        design_json = _params.inline_design_json.value();
    }

    auto spec_opt = Neuralyzer::TensorDesign::parseAndExpandDesignSpecJson(design_json);
    if (!spec_opt.has_value()) {
        return CommandResult::error(
                std::string(kCommandName) + ": failed to parse TensorDesign JSON specification");
    }
    auto spec = std::move(*spec_opt);

    if (!_params.output_key.empty()) {
        spec.tensor_key = _params.output_key;
    }
    if (spec.tensor_key.empty()) {
        return CommandResult::error(
                std::string(kCommandName) +
                ": destination key is empty (set 'output_key' or JSON 'tensor_key')");
    }

    if (_params.output_time_key.has_value() && !_params.output_time_key->empty()) {
        spec.output_time_key = _params.output_time_key.value();
    }

    auto const time_key = Neuralyzer::TensorDesign::resolveOutputTimeKey(*ctx.data_manager, spec);
    if (!time_key.has_value()) {
        return CommandResult::error(
                std::string(kCommandName) +
                ": could not resolve a valid output TimeKey for '" + spec.tensor_key + "'");
    }

    auto const plan = Neuralyzer::TensorDesign::CompiledTensorDesignPlan::compile(
            *ctx.data_manager, spec);
    if (!plan.has_value()) {
        return CommandResult::error(
                std::string(kCommandName) + ": failed to build TensorData for '" +
                spec.tensor_key + "': " +
                Neuralyzer::Transforms::V2::formatPipelineError(plan.error()));
    }

    auto built_res = _params.materialize ? plan->materialize(*ctx.data_manager)
                                         : plan->buildLazy(*ctx.data_manager);
    if (!built_res.has_value()) {
        return CommandResult::error(
                std::string(kCommandName) + ": failed to build TensorData for '" +
                spec.tensor_key + "': " +
                Neuralyzer::Transforms::V2::formatPipelineError(built_res.error()));
    }

    auto tensor_ptr = std::make_shared<TensorData>(std::move(*built_res));

    if (!Neuralyzer::TensorDesign::registerDesignedTensor(
                *ctx.data_manager, std::move(tensor_ptr), spec, *time_key)) {
        return CommandResult::error(
                std::string(kCommandName) + ": failed to register TensorData '" +
                spec.tensor_key + "' in DataManager");
    }

    return CommandResult::ok({spec.tensor_key});
}

}// namespace commands
