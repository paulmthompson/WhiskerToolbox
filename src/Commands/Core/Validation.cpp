/**
 * @file Validation.cpp
 * @brief Implementation of pre-execution command sequence validation
 */

#include "Validation.hpp"

#include "CommandContext.hpp"
#include "CommandDescriptor.hpp"
#include "CommandFactory.hpp"
#include "CopyByTimeRange.hpp"
#include "CreateDerivedTimeFrame.hpp"
#include "CreateLinearTimeFrame.hpp"
#include "CreateMaxValueTimeFrame.hpp"
#include "DataObjects/DigitalTimeSeries/AddInterval.hpp"
#include "DeclareTimeFrame.hpp"
#include "ForEachKey.hpp"
#include "Identity/DeleteByEntityIds.hpp"
#include "Identity/DeleteData.hpp"
#include "Identity/MoveByEntityIds.hpp"
#include "Identity/RenameData.hpp"
#include "Identity/RenameTimeFrame.hpp"
#include "Identity/SetTimeFrame.hpp"
#include "MoveByTimeRange.hpp"
#include "VariableSubstitution.hpp"

#include "DataManager/DataManager.hpp"

#include <rfl/DefaultIfMissing.hpp>
#include <rfl/json.hpp>

#include <unordered_map>
#include <utility>

namespace commands {

std::vector<std::string> findUnresolvedVariables(std::string const & input) {
    std::vector<std::string> unresolved;
    std::string::size_type pos = 0;

    while ((pos = input.find("${", pos)) != std::string::npos) {
        auto const end_pos = input.find('}', pos + 2);
        if (end_pos == std::string::npos) {
            break;
        }
        unresolved.push_back(input.substr(pos + 2, end_pos - pos - 2));
        pos = end_pos + 1;
    }

    return unresolved;
}

namespace {

/// Validate data keys and type compatibility for MoveByTimeRange / CopyByTimeRange
void validateMoveOrCopyKeys(
        std::string const & source_key,
        std::string const & destination_key,
        std::string const & prefix,
        DataManager & dm,
        ValidationResult & result) {

    auto src = dm.getDataVariant(source_key);
    auto dst = dm.getDataVariant(destination_key);

    // Check 4: Data key existence
    if (!src) {
        result.warnings.push_back(
                prefix + ": source key '" + source_key +
                "' not found in DataManager");
    }
    if (!dst) {
        result.warnings.push_back(
                prefix + ": destination key '" + destination_key +
                "' not found in DataManager");
    }

    // Check 5: Type compatibility
    if (src && dst && src->index() != dst->index()) {
        result.errors.push_back(
                prefix + ": source and destination have incompatible types");
        result.valid = false;
    }
}

}// namespace

ValidationResult validateSequence(
        CommandSequenceDescriptor const & seq,
        CommandContext const & ctx) {

    ValidationResult result;

    for (size_t i = 0; i < seq.commands.size(); ++i) {
        auto const & desc = seq.commands[i];
        auto const index_str = std::to_string(i);

        // Apply variable substitution to command name
        auto resolved_name = desc.command_name;
        if (seq.variables) {
            resolved_name =
                    substituteVariables(resolved_name, *seq.variables);
        }
        if (!ctx.runtime_variables.empty()) {
            resolved_name =
                    substituteVariables(resolved_name, ctx.runtime_variables);
        }

        std::string prefix = "Command ";
        prefix += index_str;
        prefix += " ('";
        prefix += resolved_name;
        prefix += "')";

        // Check 1: Structural — command name is recognized by the factory
        if (!isKnownCommandName(resolved_name)) {
            result.errors.push_back(
                    prefix + ": unknown command name");
            result.valid = false;
            continue;
        }

        // Apply variable substitution to parameters
        std::string resolved_json;
        bool has_unresolved = false;

        if (desc.parameters) {
            resolved_json = rfl::json::write(*desc.parameters);
            if (seq.variables) {
                resolved_json =
                        substituteVariables(resolved_json, *seq.variables);
            }
            if (!ctx.runtime_variables.empty()) {
                resolved_json =
                        substituteVariables(resolved_json, ctx.runtime_variables);
            }

            // Check 3: Variable resolution
            // For ForEachKey, the iteration variable is defined within its own
            // params — extract it before checking for unresolved references.
            std::string foreach_variable;
            if (resolved_name == "ForEachKey") {
                auto fe =
                        rfl::json::read<ForEachKeyParams, rfl::DefaultIfMissing>(resolved_json);
                if (fe) {
                    foreach_variable = fe.value().variable;
                }
            }

            auto const unresolved = findUnresolvedVariables(resolved_json);
            for (auto const & var: unresolved) {
                if (var == foreach_variable) {
                    continue;// ForEachKey's own iteration variable
                }
                has_unresolved = true;
                std::string msg = prefix;
                msg += ": unresolved variable '${";
                msg += var;
                msg += "}'";
                result.errors.push_back(std::move(msg));
                result.valid = false;
            }

            auto parsed = rfl::json::read<rfl::Generic>(resolved_json);
            if (!parsed) {
                result.errors.push_back(
                        prefix +
                        ": failed to parse substituted parameters as JSON");
                result.valid = false;
                continue;
            }
        }

        // Check 2: Deserialization & field constraint validation — skip if unresolved
        //          variables would cause false negatives (the ${...} string won't match expected types)
        if (has_unresolved) {
            continue;
        }

        std::string const params_to_validate = resolved_json.empty() ? "{}" : resolved_json;
        if (auto param_error = validateCommandParameters(resolved_name, params_to_validate)) {
            result.errors.push_back(prefix + ": " + *param_error);
            result.valid = false;
            continue;
        }

        if (resolved_name == "MoveByEntityIds") {
            auto p = rfl::json::read<MoveByEntityIdsParams, rfl::DefaultIfMissing>(
                    params_to_validate);
            if (p && !p.value().entity_ids.has_value() && !p.value().group_id.has_value()) {
                result.errors.push_back(
                        prefix + ": must specify entity_ids and/or group_id");
                result.valid = false;
                continue;
            }
        } else if (resolved_name == "DeleteByEntityIds") {
            auto p = rfl::json::read<DeleteByEntityIdsParams, rfl::DefaultIfMissing>(
                    params_to_validate);
            if (p && !p.value().entity_ids.has_value() && !p.value().group_id.has_value()) {
                result.errors.push_back(
                        prefix + ": must specify entity_ids and/or group_id");
                result.valid = false;
                continue;
            }
        } else if (resolved_name == "DeclareTimeFrame") {
            auto p = rfl::json::read<DeclareTimeFrameParams, rfl::DefaultIfMissing>(
                    params_to_validate);
            if (p && p.value().time_key.empty()) {
                result.errors.push_back(prefix + ": requires a non-empty time_key");
                result.valid = false;
                continue;
            }
        } else if (resolved_name == "CreateLinearTimeFrame") {
            auto p = rfl::json::read<CreateLinearTimeFrameParams, rfl::DefaultIfMissing>(
                    params_to_validate);
            if (p) {
                if (p.value().output_time_key.empty()) {
                    result.errors.push_back(prefix + ": requires a non-empty output_time_key");
                    result.valid = false;
                    continue;
                }
                if (p.value().count <= 0 || p.value().step_ticks <= 0) {
                    result.errors.push_back(
                            prefix + ": count and step_ticks must both be strictly positive");
                    result.valid = false;
                    continue;
                }
            }
        } else if (resolved_name == "CreateDerivedTimeFrame") {
            auto p = rfl::json::read<CreateDerivedTimeFrameParams, rfl::DefaultIfMissing>(
                    params_to_validate);
            if (p) {
                auto const & params = p.value();
                if (params.output_time_key.empty() || params.source_time_key.empty() ||
                    params.source_series_key.empty() || params.source_type.empty()) {
                    result.errors.push_back(
                            prefix +
                            ": requires non-empty output_time_key, source_time_key, source_series_key, and source_type");
                    result.valid = false;
                    continue;
                }
            }
        } else if (resolved_name == "CreateMaxValueTimeFrame") {
            auto p = rfl::json::read<CreateMaxValueTimeFrameParams, rfl::DefaultIfMissing>(
                    params_to_validate);
            if (p) {
                if (p.value().output_time_key.empty() || p.value().source_data_key.empty()) {
                    result.errors.push_back(
                            prefix + ": requires non-empty output_time_key and source_data_key");
                    result.valid = false;
                    continue;
                }
            }
        }

        // Checks 4 & 5: Data key existence and type compatibility
        if (ctx.data_manager) {
            if (resolved_name == "MoveByTimeRange") {
                auto p = rfl::json::read<MoveByTimeRangeParams, rfl::DefaultIfMissing>(resolved_json);
                if (p) {
                    auto const & params = p.value();
                    validateMoveOrCopyKeys(
                            params.source_key, params.destination_key,
                            prefix, *ctx.data_manager, result);
                }
            } else if (resolved_name == "CopyByTimeRange") {
                auto p = rfl::json::read<CopyByTimeRangeParams, rfl::DefaultIfMissing>(resolved_json);
                if (p) {
                    auto const & params = p.value();
                    validateMoveOrCopyKeys(
                            params.source_key, params.destination_key,
                            prefix, *ctx.data_manager, result);
                }
            } else if (resolved_name == "AddInterval") {
                auto p = rfl::json::read<AddIntervalParams, rfl::DefaultIfMissing>(resolved_json);
                if (p) {
                    auto const & params = p.value();
                    if (!params.create_if_missing) {
                        auto data = ctx.data_manager->getDataVariant(
                                params.interval_key);
                        if (!data) {
                            result.warnings.push_back(
                                    prefix + ": interval key '" +
                                    params.interval_key +
                                    "' not found and create_if_missing is false");
                        }
                    }
                }
            } else if (resolved_name == "RenameData") {
                auto p = rfl::json::read<RenameDataParams, rfl::DefaultIfMissing>(
                        params_to_validate);
                if (p) {
                    auto const & params = p.value();
                    if (!ctx.data_manager->hasData(params.old_key)) {
                        result.warnings.push_back(
                                prefix + ": old_key '" + params.old_key +
                                "' not found in DataManager");
                    }
                    if (params.old_key != params.new_key &&
                        ctx.data_manager->hasData(params.new_key)) {
                        result.warnings.push_back(
                                prefix + ": new_key '" + params.new_key +
                                "' already exists in DataManager");
                    }
                }
            } else if (resolved_name == "RenameTimeFrame") {
                auto p = rfl::json::read<RenameTimeFrameParams, rfl::DefaultIfMissing>(
                        params_to_validate);
                if (p) {
                    auto const & params = p.value();
                    if (!ctx.data_manager->hasTime(TimeKey(params.old_time_key))) {
                        result.warnings.push_back(
                                prefix + ": old_time_key '" + params.old_time_key +
                                "' not found in DataManager");
                    }
                    if (params.old_time_key != params.new_time_key &&
                        ctx.data_manager->hasTime(TimeKey(params.new_time_key))) {
                        result.warnings.push_back(
                                prefix + ": new_time_key '" + params.new_time_key +
                                "' already exists in DataManager");
                    }
                }
            } else if (resolved_name == "SetTimeFrame") {
                auto p = rfl::json::read<SetTimeFrameParams, rfl::DefaultIfMissing>(
                        params_to_validate);
                if (p) {
                    auto const & params = p.value();
                    if (!ctx.data_manager->hasData(params.data_key)) {
                        result.warnings.push_back(
                                prefix + ": data_key '" + params.data_key +
                                "' not found in DataManager");
                    }
                    if (!ctx.data_manager->hasTime(TimeKey(params.time_key))) {
                        result.warnings.push_back(
                                prefix + ": time_key '" + params.time_key +
                                "' not found in DataManager");
                    }
                }
            } else if (resolved_name == "DeleteData") {
                auto p = rfl::json::read<DeleteDataParams, rfl::DefaultIfMissing>(
                        params_to_validate);
                if (p) {
                    auto const & params = p.value();
                    if (!ctx.data_manager->hasData(params.data_key)) {
                        result.warnings.push_back(
                                prefix + ": data_key '" + params.data_key +
                                "' not found in DataManager");
                    }
                }
            } else if (resolved_name == "MoveByEntityIds") {
                auto p = rfl::json::read<MoveByEntityIdsParams, rfl::DefaultIfMissing>(
                        params_to_validate);
                if (p) {
                    auto const & params = p.value();
                    validateMoveOrCopyKeys(
                            params.source_key, params.destination_key,
                            prefix, *ctx.data_manager, result);
                    EntityId const src_cid = ctx.data_manager->resolveDataKey(params.source_key);
                    EntityId const dst_cid =
                            ctx.data_manager->resolveDataKey(params.destination_key);
                    if (src_cid.isValid()) {
                        DM_DataType const dt = ctx.data_manager->getType(src_cid);
                        if (dt != DM_DataType::Points && dt != DM_DataType::Line &&
                            dt != DM_DataType::Mask && dt != DM_DataType::DigitalEvent) {
                            result.errors.push_back(
                                    prefix +
                                    ": source data type does not support MoveByEntityIds");
                            result.valid = false;
                        }
                    }
                    if (src_cid.isValid() && dst_cid.isValid() && src_cid != dst_cid &&
                        !params.convert_clock &&
                        ctx.data_manager->getClockId(src_cid) !=
                                ctx.data_manager->getClockId(dst_cid)) {
                        result.warnings.push_back(
                                prefix +
                                ": source and destination have different TimeFrames while convert_clock is false");
                    }
                }
            } else if (resolved_name == "DeleteByEntityIds") {
                auto p = rfl::json::read<DeleteByEntityIdsParams, rfl::DefaultIfMissing>(
                        params_to_validate);
                if (p) {
                    auto const & params = p.value();
                    EntityId const cid = ctx.data_manager->resolveDataKey(params.data_key);
                    if (!cid.isValid()) {
                        result.warnings.push_back(
                                prefix + ": data_key '" + params.data_key +
                                "' not found in DataManager");
                    } else {
                        DM_DataType const dt = ctx.data_manager->getType(cid);
                        if (dt != DM_DataType::Points && dt != DM_DataType::Line &&
                            dt != DM_DataType::Mask && dt != DM_DataType::DigitalEvent &&
                            dt != DM_DataType::DigitalInterval) {
                            result.errors.push_back(
                                    prefix +
                                    ": data type does not support DeleteByEntityIds");
                            result.valid = false;
                        }
                    }
                }
            } else if (resolved_name == "CreateDerivedTimeFrame") {
                auto p = rfl::json::read<CreateDerivedTimeFrameParams, rfl::DefaultIfMissing>(
                        params_to_validate);
                if (p) {
                    auto const & params = p.value();
                    if (!ctx.data_manager->hasTime(TimeKey(params.source_time_key))) {
                        result.warnings.push_back(
                                prefix + ": source_time_key '" + params.source_time_key +
                                "' not found in DataManager");
                    }
                    EntityId const cid = ctx.data_manager->resolveDataKey(params.source_series_key);
                    if (!cid.isValid()) {
                        result.warnings.push_back(
                                prefix + ": source_series_key '" + params.source_series_key +
                                "' not found in DataManager");
                    } else {
                        DM_DataType const dt = ctx.data_manager->getType(cid);
                        bool const wants_interval =
                                (params.source_type == "interval" ||
                                 params.source_type == "interval_series");
                        bool const wants_event =
                                (params.source_type == "event" ||
                                 params.source_type == "event_series");
                        if ((wants_interval && dt != DM_DataType::DigitalInterval) ||
                            (wants_event && dt != DM_DataType::DigitalEvent)) {
                            result.errors.push_back(
                                    prefix + ": source_series_key '" + params.source_series_key +
                                    "' type does not match source_type '" + params.source_type + "'");
                            result.valid = false;
                        }
                    }
                }
            } else if (resolved_name == "CreateMaxValueTimeFrame") {
                auto p = rfl::json::read<CreateMaxValueTimeFrameParams, rfl::DefaultIfMissing>(
                        params_to_validate);
                if (p && !ctx.data_manager->hasData(p.value().source_data_key)) {
                    result.warnings.push_back(
                            prefix + ": source_data_key '" + p.value().source_data_key +
                            "' not found in DataManager");
                }
            }
        }

        // ForEachKey: recursively validate sub-commands
        if (resolved_name == "ForEachKey") {
            auto p = rfl::json::read<ForEachKeyParams, rfl::DefaultIfMissing>(resolved_json);
            if (p) {
                auto const & params = p.value();
                CommandSequenceDescriptor sub_seq;
                sub_seq.commands = params.commands;
                sub_seq.variables = seq.variables;

                // Create a context without DataManager so checks 4–5 are
                // skipped for templated sub-commands, but add the iteration
                // variable as resolved so check 3 passes.
                CommandContext sub_ctx;
                sub_ctx.runtime_variables = ctx.runtime_variables;
                sub_ctx.time_controller = ctx.time_controller;
                sub_ctx.runtime_variables[params.variable] = "__foreach_placeholder__";

                auto sub_result = validateSequence(sub_seq, sub_ctx);
                for (auto const & err: sub_result.errors) {
                    std::string msg = prefix;
                    msg += " → ";
                    msg += err;
                    result.errors.push_back(std::move(msg));
                }
                for (auto const & warn: sub_result.warnings) {
                    std::string msg = prefix;
                    msg += " → ";
                    msg += warn;
                    result.warnings.push_back(std::move(msg));
                }
                if (!sub_result.valid) {
                    result.valid = false;
                }
            }
        }
    }

    return result;
}

namespace {

std::unordered_map<std::string, CommandSubPayloadValidator> & subPayloadValidatorRegistry() {
    static std::unordered_map<std::string, CommandSubPayloadValidator> registry;
    return registry;
}

}// namespace

void registerCommandSubPayloadValidator(
        std::string command_name,
        CommandSubPayloadValidator validator) {
    if (command_name.empty()) {
        return;
    }
    auto & reg = subPayloadValidatorRegistry();
    if (validator) {
        reg.insert_or_assign(std::move(command_name), std::move(validator));
    } else {
        reg.erase(command_name);
    }
}

CommandSubPayloadValidator const * findCommandSubPayloadValidator(
        std::string const & command_name) {
    auto const & reg = subPayloadValidatorRegistry();
    auto const it = reg.find(command_name);
    if (it == reg.end() || !it->second) {
        return nullptr;
    }
    return &it->second;
}

}// namespace commands
