/**
 * @file RegistryCommandFuzzer.cpp
 * @brief Implementation of CommandRegistry auto-discovery, sidecar contract resolution, and fuzzing
 */
#include "oracle_v2/RegistryCommandFuzzer.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "Commands/Core/CommandContext.hpp"
#include "Commands/Core/ICommand.hpp"
#include "Commands/Core/VariableSubstitution.hpp"
#include "Commands/MutationGuard.hpp"
#include "DataManager.hpp"
#include "DataManager/Entity/TimeEntityGroupQueries.hpp"
#include "DataSynthesizer/GeneratorRegistry.hpp"
#include "DataSynthesizer/register_datasynthesizer_commands.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityGroupManager.hpp"
#include "Entity/EntityInvariantChecker.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeController/TimeController.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"
#include "stochastic/FuzzRng.hpp"
#include "stochastic/SchemaParamSynthesizer.hpp"
#include "stochastic/ScratchArtifactPool.hpp"
#include "stochastic/StochasticWorkspaceSeeder.hpp"

#include <rfl/Generic.hpp>
#include <rfl/json.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <memory>
#include <optional>
#include <random>
#include <sstream>
#include <thread>
#include <utility>

namespace Neuralyzer::Entity::OracleV2 {

namespace {

[[nodiscard]] std::string extractJsonStringField(
        rfl::Generic::Object const * obj,
        std::string const & field_name) {
    if (obj == nullptr || field_name.empty()) {
        return {};
    }
    auto const val = obj->get(field_name);
    if (!val) {
        return {};
    }
    if (auto const * s = std::get_if<std::string>(&val->get())) {
        return *s;
    }
    return {};
}

[[nodiscard]] std::vector<std::string> extractJsonStringListOrScalar(
        rfl::Generic::Object const * obj,
        std::string const & field_name) {
    std::vector<std::string> out;
    if (obj == nullptr || field_name.empty()) {
        return out;
    }
    auto const val = obj->get(field_name);
    if (!val) {
        return out;
    }
    if (auto const * s = std::get_if<std::string>(&val->get())) {
        if (!s->empty()) {
            out.push_back(*s);
        }
    } else if (auto const * arr = std::get_if<rfl::Generic::Array>(&val->get())) {
        for (rfl::Generic const & elem: *arr) {
            if (auto const * es = std::get_if<std::string>(&elem.get())) {
                if (!es->empty()) {
                    out.push_back(*es);
                }
            }
        }
    }
    return out;
}

void seedFuzzWorkspace(DataManager & dm, std::mt19937_64 & rng) {
    using Neuralyzer::TestStochastic::HostedDataSlot;
    using Neuralyzer::TestStochastic::seedTwoClockWorkspace;
    using Neuralyzer::TestStochastic::seedWorkspaceFamily;

    auto const clocks = seedTwoClockWorkspace(dm);
    (void) Neuralyzer::Entity::ensureTimeEntityIds(
            dm, TimeKey("time"), TimeFrameIndex{0}, TimeFrameIndex{2});
    (void) Neuralyzer::Entity::ensureTimeEntityIds(
            dm, TimeKey("fast_clk"), TimeFrameIndex{0}, TimeFrameIndex{3});

    std::uint64_t next_payload_serial = 1ULL;
    std::vector<HostedDataSlot> slots;
    constexpr std::array<DM_DataType, 7> kFamilies = {
            DM_DataType::Points,
            DM_DataType::Line,
            DM_DataType::Mask,
            DM_DataType::DigitalEvent,
            DM_DataType::DigitalInterval,
            DM_DataType::Analog,
            DM_DataType::Tensor};
    for (DM_DataType const family: kFamilies) {
        seedWorkspaceFamily(
                dm, family, clocks.primary_clock, rng, next_payload_serial, slots);
    }

    for (char const * fast_key: {"pts_b", "line_b", "ev_b", "ana_sparse"}) {
        EntityId const cid = dm.resolveDataKey(fast_key);
        EntityId const fast_clk_id = dm.resolveTimeKey(TimeKey("fast_clk"));
        if (cid.isValid() && fast_clk_id.isValid()) {
            (void) dm.setTimeKey(cid, fast_clk_id);
        }
    }

    auto * gm = dm.getEntityGroupManager();
    if (gm != nullptr) {
        GroupId const group_a = gm->createGroup("s3_group_a");
        GroupId const group_b = gm->createGroup("s3_group_b");

        auto assign_elements = [&](EntityId cid) {
            if (auto const pts = dm.getData<PointData>(cid)) {
                for (auto const elem: pts->elementsView()) {
                    if ((rng() & 1ULL) != 0ULL) {
                        gm->addEntityToGroup(
                                ((rng() & 1ULL) != 0ULL) ? group_a : group_b, elem.id());
                    }
                }
            } else if (auto const lines = dm.getData<LineData>(cid)) {
                for (auto const elem: lines->elementsView()) {
                    if ((rng() & 1ULL) != 0ULL) {
                        gm->addEntityToGroup(
                                ((rng() & 1ULL) != 0ULL) ? group_a : group_b, elem.id());
                    }
                }
            } else if (auto const masks = dm.getData<MaskData>(cid)) {
                for (auto const elem: masks->elementsView()) {
                    if ((rng() & 1ULL) != 0ULL) {
                        gm->addEntityToGroup(
                                ((rng() & 1ULL) != 0ULL) ? group_a : group_b, elem.id());
                    }
                }
            } else if (auto const ev = dm.getData<DigitalEventSeries>(cid)) {
                for (std::size_t i = 0U; i < ev->size(); ++i) {
                    if ((rng() & 1ULL) != 0ULL) {
                        gm->addEntityToGroup(
                                ((rng() & 1ULL) != 0ULL) ? group_a : group_b,
                                ev->getStoredEntityId(i));
                    }
                }
            } else if (auto const iv = dm.getData<DigitalIntervalSeries>(cid)) {
                for (std::size_t i = 0U; i < iv->size(); ++i) {
                    if ((rng() & 1ULL) != 0ULL) {
                        gm->addEntityToGroup(
                                ((rng() & 1ULL) != 0ULL) ? group_a : group_b,
                                iv->getStoredEntityId(i));
                    }
                }
            }
        };

        for (EntityId const cid: dm.getAllContainerIds()) {
            assign_elements(cid);
        }
    }
}

}// namespace

std::vector<commands::CommandInfo> discoverEnrolledCommands(
        commands::CommandRegistry const & registry,
        CommandFuzzCatalog const & catalog) {
    std::vector<commands::CommandInfo> enrolled;
    for (commands::CommandInfo & info: registry.availableCommands()) {
        if (catalog.findCommand(info.name) != nullptr) {
            enrolled.push_back(std::move(info));
        }
    }
    std::ranges::sort(
            enrolled, [](commands::CommandInfo const & a, commands::CommandInfo const & b) {
                return a.name < b.name;
            });
    return enrolled;
}

std::vector<std::string> validateEnrolledCommandSpecs(
        std::span<commands::CommandInfo const> enrolled_commands,
        CommandFuzzCatalog const & catalog) {
    std::vector<std::string> errors;
    for (commands::CommandInfo const & info: enrolled_commands) {
        CommandFuzzSpec const * fuzz_spec = catalog.findCommand(info.name);
        if (fuzz_spec == nullptr) {
            errors.push_back("Command '" + info.name + "' is missing from CommandFuzzCatalog");
            continue;
        }
        CommandContractSpec const & spec = fuzz_spec->contract_spec;

        auto require_schema_field = [&](std::string const & field_name, char const * role_label) {
            if (field_name.empty()) {
                errors.push_back(
                        "Command '" + info.name + "' CommandFuzzSpec has empty " + role_label);
                return;
            }
            if (info.parameter_schema.field(field_name) == nullptr) {
                errors.push_back(
                        "Command '" + info.name + "' CommandFuzzSpec " + role_label + "='" +
                        field_name + "' does not exist in ParameterSchema");
            }
        };

        // Validate every field_bindings key & sibling references against live ParameterSchema
        for (auto const & [bound_field, binding]: fuzz_spec->field_bindings) {
            require_schema_field(bound_field, "field_bindings.key");
            if (!binding.related_field.empty()) {
                require_schema_field(binding.related_field, "field_bindings.related_field");
            }
            if (!binding.cross_clock_flag_field.empty()) {
                require_schema_field(
                        binding.cross_clock_flag_field, "field_bindings.cross_clock_flag_field");
            }
        }

        if (spec.kind == CommandContractKind::CompositeMetaCommand) {
            continue;
        }

        switch (spec.scope_kind) {
            case ContractScopeKind::ReadOnly:
                break;
            case ContractScopeKind::SingleContainer:
            case ContractScopeKind::SingleClock:
                require_schema_field(spec.primary_key_field, "primary_key_field");
                break;
            case ContractScopeKind::ContainerRename:
            case ContractScopeKind::ClockRename:
            case ContractScopeKind::ClockRebind:
            case ContractScopeKind::TransferPair:
            case ContractScopeKind::CopyPair:
                require_schema_field(spec.primary_key_field, "primary_key_field");
                require_schema_field(spec.secondary_key_field, "secondary_key_field");
                break;
            case ContractScopeKind::DerivedOutput:
                require_schema_field(spec.primary_key_field, "primary_key_field");
                for (std::string const & up: spec.upstream_key_fields) {
                    require_schema_field(up, "upstream_key_fields");
                }
                break;
        }
        if (!spec.dynamic_data_type_field.empty()) {
            require_schema_field(spec.dynamic_data_type_field, "dynamic_data_type_field");
        }
        if (!spec.companion_time_key_field.empty()) {
            require_schema_field(spec.companion_time_key_field, "companion_time_key_field");
        }
        if (!spec.companion_time_mode_field.empty()) {
            require_schema_field(spec.companion_time_mode_field, "companion_time_mode_field");
        }
    }
    return errors;
}

ResolvedCommandContract resolveCommandContract(
        commands::CommandInfo const & info,
        std::string const & params_json,
        IdentitySnapshot const & before,
        CommandFuzzCatalog const & catalog) {
    ResolvedCommandContract out;
    CommandFuzzSpec const * fuzz_spec = catalog.findCommand(info.name);
    if (fuzz_spec == nullptr) {
        out.exec_scope = ContractTargetScope::readOnly(info.name);
        out.undo_scope = ContractTargetScope::readOnly("Undo(" + info.name + ")");
        return out;
    }

    CommandContractSpec const & spec = fuzz_spec->contract_spec;
    auto const parsed = rfl::json::read<rfl::Generic>(params_json.empty() ? "{}" : params_json);
    rfl::Generic::Object const * obj =
            parsed ? std::get_if<rfl::Generic::Object>(&parsed->get()) : nullptr;

    std::string const primary_val = extractJsonStringField(obj, spec.primary_key_field);
    std::string const secondary_val = extractJsonStringField(obj, spec.secondary_key_field);

    ContractScopeKind effective_scope = spec.scope_kind;
    bool const dynamic_is_clock =
            !spec.dynamic_data_type_field.empty() &&
            extractJsonStringField(obj, spec.dynamic_data_type_field) == "TimeFrame";
    if (dynamic_is_clock) {
        effective_scope = ContractScopeKind::SingleClock;
    }

    bool const primary_exists =
            (effective_scope == ContractScopeKind::SingleClock ||
             effective_scope == ContractScopeKind::ClockRename)
                    ? before.clocks_by_key.contains(primary_val)
                    : before.containers_by_key.contains(primary_val);

    if (dynamic_is_clock) {
        out.exec_contract = primary_exists ? IdentityContract::InPlaceValueMutation
                                           : IdentityContract::PureMint;
        out.undo_contract = primary_exists ? IdentityContract::InPlaceValueMutation
                                           : IdentityContract::MonotonicTombstone;
    } else {
        out.exec_contract = spec.contract;
        if (!primary_exists && spec.contract_if_primary_missing.has_value()) {
            out.exec_contract = *spec.contract_if_primary_missing;
        } else if (primary_exists && spec.contract_if_primary_exists.has_value()) {
            out.exec_contract = *spec.contract_if_primary_exists;
        }

        out.undo_contract = spec.undo_contract.value_or(spec.contract);
        if (!primary_exists && spec.undo_contract_if_primary_missing.has_value()) {
            out.undo_contract = *spec.undo_contract_if_primary_missing;
        } else if (primary_exists && spec.undo_contract_if_primary_exists.has_value()) {
            out.undo_contract = *spec.undo_contract_if_primary_exists;
        }
    }

    std::string const undo_label = "Undo(" + info.name + ")";
    switch (effective_scope) {
        case ContractScopeKind::ReadOnly:
            out.exec_scope = ContractTargetScope::readOnly(info.name);
            out.undo_scope = ContractTargetScope::readOnly(undo_label);
            break;
        case ContractScopeKind::SingleContainer:
            out.exec_scope = ContractTargetScope::forTarget(primary_val, info.name);
            out.exec_scope.allow_primary_container_removal = spec.allow_primary_container_removal;
            out.undo_scope = ContractTargetScope::forTarget(primary_val, undo_label);
            if (!primary_exists && out.undo_contract == IdentityContract::MonotonicTombstone) {
                out.undo_scope.allow_primary_container_removal = true;
            }
            break;
        case ContractScopeKind::SingleClock:
            out.exec_scope = ContractTargetScope::forClock(primary_val, info.name);
            out.undo_scope = ContractTargetScope::forClock(primary_val, undo_label);
            if (!primary_exists && out.undo_contract == IdentityContract::MonotonicTombstone) {
                out.undo_scope.allow_primary_container_removal = true;
            }
            break;
        case ContractScopeKind::ContainerRename:
            out.exec_scope =
                    ContractTargetScope::forContainerRename(primary_val, secondary_val, info.name);
            out.undo_scope =
                    ContractTargetScope::forContainerRename(secondary_val, primary_val, undo_label);
            break;
        case ContractScopeKind::ClockRename:
            out.exec_scope =
                    ContractTargetScope::forClockRename(primary_val, secondary_val, info.name);
            out.undo_scope =
                    ContractTargetScope::forClockRename(secondary_val, primary_val, undo_label);
            break;
        case ContractScopeKind::ClockRebind: {
            out.exec_scope =
                    ContractTargetScope::forClockRebind(primary_val, secondary_val, info.name);
            std::string prev_time_key = secondary_val;
            auto const it_c = before.containers_by_key.find(primary_val);
            if (it_c != before.containers_by_key.end()) {
                prev_time_key = it_c->second.time_key;
            }
            out.undo_scope =
                    ContractTargetScope::forClockRebind(primary_val, prev_time_key, undo_label);
            break;
        }
        case ContractScopeKind::TransferPair:
            out.exec_scope =
                    ContractTargetScope::forTransfer(primary_val, secondary_val, info.name);
            out.undo_scope =
                    ContractTargetScope::forTransfer(secondary_val, primary_val, undo_label);
            break;
        case ContractScopeKind::CopyPair:
            out.exec_scope = ContractTargetScope::forCopy(primary_val, secondary_val, info.name);
            out.undo_scope = ContractTargetScope::forTarget(primary_val, undo_label);
            break;
        case ContractScopeKind::DerivedOutput: {
            std::vector<std::string> upstreams;
            for (std::string const & up_field: spec.upstream_key_fields) {
                auto vals = extractJsonStringListOrScalar(obj, up_field);
                for (std::string & v: vals) {
                    upstreams.push_back(std::move(v));
                }
            }
            out.exec_scope =
                    ContractTargetScope::forDerived(primary_val, std::move(upstreams), info.name);
            out.undo_scope = ContractTargetScope::forTarget(primary_val, undo_label);
            if (!primary_exists) {
                out.undo_scope.allow_primary_container_removal = true;
            }
            break;
        }
    }

    if (!spec.companion_time_key_field.empty()) {
        std::string comp_mode = extractJsonStringField(obj, spec.companion_time_mode_field);
        if (comp_mode.empty()) {
            comp_mode = "create_new";
        }
        std::string comp_tk = extractJsonStringField(obj, spec.companion_time_key_field);
        if (comp_tk.empty() && !primary_val.empty()) {
            comp_tk = primary_val + "_time";
        }
        if (comp_mode == "create_new") {
            out.exec_scope.allowed_companion_clock_key = std::move(comp_tk);
            out.exec_scope.allow_companion_clock_overwrite = false;
        } else if (comp_mode == "overwrite") {
            out.exec_scope.allowed_companion_clock_key = std::move(comp_tk);
            out.exec_scope.allow_companion_clock_overwrite = true;
        }
    }

    return out;
}

CommandFuzzReport runRegistryCommandFuzzer(
        CommandFuzzConfig const & config,
        commands::CommandRegistry const & registry,
        CommandFuzzCatalog const & catalog) {
    using Neuralyzer::TestStochastic::ContractFuzzSynthesisOptions;
    using Neuralyzer::TestStochastic::DynamicGeneratorSpec;
    using Neuralyzer::TestStochastic::FuzzFieldRole;
    using Neuralyzer::TestStochastic::randomIndex;
    using Neuralyzer::TestStochastic::SchemaParamSynthesizer;
    using Neuralyzer::TestStochastic::ScratchArtifactPool;

    auto const t_start = std::chrono::steady_clock::now();

    {
        commands::CommandGuard const warm_guard;
        DataManager const warm_dm;
        (void) warm_dm;
    }

    std::vector<DynamicGeneratorSpec> generator_catalog;
    {
        auto const & gen_reg = Neuralyzer::DataSynthesizer::GeneratorRegistry::instance();
        for (std::string const & gen_name: gen_reg.listAllGenerators()) {
            if (auto meta = gen_reg.getMetadata(gen_name)) {
                TestStochastic::FuzzFieldBindingMap gen_bindings;
                if (auto const * found_b = catalog.findGeneratorBindings(gen_name)) {
                    gen_bindings = *found_b;
                }
                generator_catalog.push_back(DynamicGeneratorSpec{
                        .generator_name = gen_name,
                        .output_type = std::move(meta->output_type),
                        .parameter_schema = std::move(meta->parameter_schema),
                        .field_bindings = std::move(gen_bindings)});
            }
        }
    }

    auto const enrolled = discoverEnrolledCommands(registry, catalog);
    CommandFuzzReport final_report;
    final_report.enrolled_command_count = enrolled.size();
    if (enrolled.empty() || config.num_seeds == 0U) {
        return final_report;
    }

    auto const spec_errors = validateEnrolledCommandSpecs(enrolled, catalog);
    if (!spec_errors.empty()) {
        final_report.ok = false;
        final_report.failure_report = spec_errors.front();
        return final_report;
    }

    std::vector<CommandFuzzSpec const *> enrolled_specs;
    enrolled_specs.reserve(enrolled.size());
    for (commands::CommandInfo const & info: enrolled) {
        enrolled_specs.push_back(catalog.findCommand(info.name));
    }

    std::size_t num_workers = config.max_threads;
    if (num_workers == 0U) {
        unsigned int const hw = std::thread::hardware_concurrency();
        num_workers = (hw > 1U) ? std::min<std::size_t>(hw, 8U) : 1U;
    }
    num_workers = std::min<std::size_t>(num_workers, config.num_seeds);

    struct UndoFrame {
        std::unique_ptr<commands::ICommand> cmd;
        std::string cmd_name;
        IdentityContract undo_contract{IdentityContract::IdentityInvariant};
        ContractTargetScope undo_scope{};
    };

    struct WorkerSlice {
        std::size_t worker_idx = 0;
        std::size_t s_begin = 0;
        std::size_t s_end = 0;
    };

    struct WorkerResult {
        bool ok = true;
        std::size_t seeds_completed = 0;
        std::size_t total_exec_attempts = 0;
        std::size_t succeeded_exec_count = 0;
        std::size_t failed_atomic_exec_count = 0;
        std::size_t undo_verifications_run = 0;
        std::size_t live_invariant_audits_run = 0;
        std::vector<std::size_t> succeeded_counts;
        std::vector<std::size_t> failed_counts;
        std::vector<std::size_t> undone_counts;
        std::uint64_t failing_seed = 0;
        std::size_t failing_step = 0;
        std::string failure_report;
        std::vector<std::string> failing_seed_trace;
    };

    std::vector<WorkerResult> worker_results(num_workers);
    for (WorkerResult & wr: worker_results) {
        wr.succeeded_counts.assign(enrolled.size(), 0U);
        wr.failed_counts.assign(enrolled.size(), 0U);
        wr.undone_counts.assign(enrolled.size(), 0U);
    }

    std::atomic<bool> stop_requested{false};

    auto run_worker = [&](WorkerSlice const slice) {
        commands::CommandGuard const thread_command_guard;
        WorkerResult & out = worker_results[slice.worker_idx];

        IdentitySnapshot s_before;
        IdentitySnapshot s_after;
        ContractVerificationReport ver_report;
        std::vector<std::string> seed_trace;

        ContractFuzzSynthesisOptions synth_opts;
        synth_opts.negative_fault_probability = config.negative_fault_probability;
        synth_opts.allow_runtime_frame_variables = true;
        synth_opts.available_generators = &generator_catalog;

        std::uniform_real_distribution<double> u01(0.0, 1.0);

        for (std::size_t s_idx = slice.s_begin; s_idx < slice.s_end; ++s_idx) {
            if (stop_requested.load(std::memory_order_relaxed)) {
                return;
            }

            std::uint64_t const seed = config.base_seed + static_cast<std::uint64_t>(s_idx);
            std::mt19937_64 rng(seed);
            std::uint64_t symbol_serial = 1ULL;
            seed_trace.clear();

            ScratchArtifactPool scratch_pool("seed_" + std::to_string(seed));
            synth_opts.scratch_pool = &scratch_pool;

            auto dm = std::make_shared<DataManager>();
            seedFuzzWorkspace(*dm, rng);

            TimeController time_controller;
            time_controller.setCurrentTime(TimeFrameIndex{8}, dm->getTime(TimeKey("time")));

            commands::CommandContext ctx;
            ctx.data_manager = dm;
            ctx.time_controller = &time_controller;

            TombstoneLedger ledger;
            captureIdentitySnapshotInto(*dm, s_before);
            if (auto const init_ledger_errs = ledger.recordSnapshot(s_before);
                !init_ledger_errs.empty()) {
                stop_requested.store(true, std::memory_order_relaxed);
                out.ok = false;
                out.failing_seed = seed;
                out.failing_step = 0U;
                out.failure_report = init_ledger_errs.front();
                return;
            }

            struct IndexedUndoFrame {
                std::size_t cmd_idx = 0;
                UndoFrame frame;
            };
            std::vector<IndexedUndoFrame> undo_stack;
            undo_stack.reserve(config.steps_per_seed);

            auto pop_and_verify_undo = [&](std::size_t step_num) -> bool {
                IndexedUndoFrame top = std::move(undo_stack.back());
                undo_stack.pop_back();

                commands::CommandResult const undo_res = top.frame.cmd->undo(ctx);
                std::string const trace_line =
                        "undo(" + top.frame.cmd_name + ") -> " +
                        (undo_res.success ? "OK" : ("ERR: " + undo_res.error_message));
                seed_trace.push_back(trace_line);

                if (!undo_res.success) {
                    stop_requested.store(true, std::memory_order_relaxed);
                    out.ok = false;
                    out.failing_seed = seed;
                    out.failing_step = step_num;
                    out.failure_report =
                            "LIFO undo() failed on '" + top.frame.cmd_name +
                            "': " + undo_res.error_message;
                    out.failing_seed_trace = seed_trace;
                    return false;
                }

                captureIdentitySnapshotInto(*dm, s_after);
                verifyContractTransitionInto(
                        top.frame.undo_contract,
                        top.frame.undo_scope,
                        s_before,
                        s_after,
                        ledger,
                        ver_report);
                ++out.undo_verifications_run;
                ++out.undone_counts[top.cmd_idx];

                if (!ver_report.ok()) {
                    stop_requested.store(true, std::memory_order_relaxed);
                    out.ok = false;
                    out.failing_seed = seed;
                    out.failing_step = step_num;
                    out.failure_report = ver_report.formatReport();
                    out.failing_seed_trace = seed_trace;
                    return false;
                }

                std::swap(s_before, s_after);
                return true;
            };

            for (std::size_t step = 0U; step < config.steps_per_seed; ++step) {
                bool const workspace_empty = dm->getAllContainerIds().empty();
                if (!undo_stack.empty() &&
                    (workspace_empty || u01(rng) < config.mid_stream_undo_probability)) {
                    if (!pop_and_verify_undo(step)) {
                        return;
                    }
                    continue;
                }

                std::size_t const cmd_idx = randomIndex(rng, enrolled.size());
                commands::CommandInfo const & info = enrolled[cmd_idx];
                CommandFuzzSpec const & fuzz_spec = *enrolled_specs[cmd_idx];

                std::int64_t const raw_cur_frame = time_controller.currentTimeIndex().getValue();
                std::int64_t const clamped_cur_frame =
                        std::clamp<std::int64_t>(raw_cur_frame, 0, 31);
                std::int64_t const mark_frame =
                        (clamped_cur_frame > 0)
                                ? static_cast<std::int64_t>(
                                          rng() % static_cast<std::uint64_t>(clamped_cur_frame + 1))
                                : 0;
                ctx.runtime_variables["current_frame"] = std::to_string(clamped_cur_frame);
                ctx.runtime_variables["mark_frame"] = std::to_string(mark_frame);

                synth_opts.field_bindings = &fuzz_spec.field_bindings;
                auto const draw = SchemaParamSynthesizer::synthesizeContractFuzz(
                        info.parameter_schema, *dm, rng, symbol_serial, synth_opts);
                std::string const effective_params_json = commands::normalizeJsonNumbers(
                        commands::substituteVariables(draw.params_json, ctx.runtime_variables));

                std::unique_ptr<commands::ICommand> cmd =
                        registry.create(info.name, effective_params_json);
                if (!cmd) {
                    stop_requested.store(true, std::memory_order_relaxed);
                    out.ok = false;
                    out.failing_seed = seed;
                    out.failing_step = step;
                    out.failure_report =
                            "SchemaParamSynthesizer produced unparseable JSON for '" + info.name +
                            "': raw=" + draw.params_json + " substituted=" + effective_params_json;
                    out.failing_seed_trace = seed_trace;
                    return;
                }

                ResolvedCommandContract resolved =
                        resolveCommandContract(info, effective_params_json, s_before, catalog);

                commands::CommandContext step_ctx = ctx;
                if (!draw.injected_negative_fault &&
                    fuzz_spec.contract_spec.scope_kind == ContractScopeKind::ReadOnly &&
                    u01(rng) < config.negative_fault_probability) {
                    step_ctx.time_controller = nullptr;
                }

                commands::CommandResult const exec_res = cmd->execute(step_ctx);
                ++out.total_exec_attempts;

                {
                    std::ostringstream oss;
                    oss << "step " << step << ": " << info.name << "(" << effective_params_json
                        << ") -> "
                        << (exec_res.success ? "OK" : ("FAIL: " + exec_res.error_message));
                    seed_trace.push_back(oss.str());
                }

                captureIdentitySnapshotInto(*dm, s_after);

                if (!exec_res.success) {
                    ++out.failed_atomic_exec_count;
                    ++out.failed_counts[cmd_idx];
                    ContractTargetScope const fail_scope =
                            ContractTargetScope::readOnly("FailedAtomic(" + info.name + ")");
                    verifyContractTransitionInto(
                            IdentityContract::IdentityInvariant,
                            fail_scope,
                            s_before,
                            s_after,
                            ledger,
                            ver_report);
                } else {
                    ++out.succeeded_exec_count;
                    ++out.succeeded_counts[cmd_idx];
                    verifyContractTransitionInto(
                            resolved.exec_contract,
                            resolved.exec_scope,
                            s_before,
                            s_after,
                            ledger,
                            ver_report);
                }

                bool const run_live_audit =
                        (step + 1U == config.steps_per_seed) ||
                        (config.live_invariant_stride > 0U &&
                         ((step + 1U) % config.live_invariant_stride) == 0U);
                if (run_live_audit) {
                    auto const inv = Neuralyzer::Entity::validateEntityInvariants(*dm);
                    ++out.live_invariant_audits_run;
                    if (!inv.ok()) {
                        for (std::string const & v: inv.violations) {
                            ver_report.violations.push_back("[EntityInvariantChecker] " + v);
                        }
                    }
                }

                if (!ver_report.ok()) {
                    stop_requested.store(true, std::memory_order_relaxed);
                    out.ok = false;
                    out.failing_seed = seed;
                    out.failing_step = step;
                    out.failure_report = ver_report.formatReport();
                    out.failing_seed_trace = seed_trace;
                    return;
                }

                std::swap(s_before, s_after);

                if (exec_res.success) {
                    for (ParameterFieldDescriptor const & f: info.parameter_schema.fields) {
                        auto const it_b = fuzz_spec.field_bindings.find(f.name);
                        if (it_b != fuzz_spec.field_bindings.end() &&
                            it_b->second.role == FuzzFieldRole::ScratchFilePath &&
                            f.path_field_kind == PathFieldKind::SaveFilePath &&
                            !it_b->second.related_field.empty()) {
                            auto const parsed_exec =
                                    rfl::json::read<rfl::Generic>(effective_params_json);
                            auto const * exec_obj =
                                    parsed_exec
                                            ? std::get_if<rfl::Generic::Object>(&parsed_exec->get())
                                            : nullptr;
                            std::string const saved_path = extractJsonStringField(exec_obj, f.name);
                            std::string const saved_key =
                                    extractJsonStringField(exec_obj, it_b->second.related_field);
                            std::string const saved_fmt =
                                    extractJsonStringField(exec_obj, "format");
                            auto const it_saved = s_after.containers_by_key.find(saved_key);
                            if (!saved_path.empty() && it_saved != s_after.containers_by_key.end()) {
                                bool has_rows = it_saved->second.element_count > 0U;
                                if (!has_rows) {
                                    if (auto const ana = dm->getData<AnalogTimeSeries>(saved_key)) {
                                        has_rows = ana->getNumSamples() > 0U;
                                    } else if (auto const ten = dm->getData<TensorData>(saved_key)) {
                                        has_rows = ten->numRows() > 0U;
                                    }
                                }
                                scratch_pool.recordSavedArtifact(
                                        saved_path,
                                        saved_fmt.empty() ? "csv" : saved_fmt,
                                        it_saved->second.data_type,
                                        has_rows);
                            }
                            break;
                        }
                    }

                    if (info.supports_undo && cmd->isUndoable()) {
                        undo_stack.push_back(IndexedUndoFrame{
                                .cmd_idx = cmd_idx,
                                .frame = UndoFrame{
                                        .cmd = std::move(cmd),
                                        .cmd_name = info.name,
                                        .undo_contract = resolved.undo_contract,
                                        .undo_scope = std::move(resolved.undo_scope)}});
                    } else if (fuzz_spec.contract_spec.scope_kind != ContractScopeKind::ReadOnly) {
                        undo_stack.clear();
                    }
                }
            }

            if (config.drain_undo_at_seed_end) {
                std::size_t drain_step = config.steps_per_seed;
                while (!undo_stack.empty()) {
                    if (!pop_and_verify_undo(drain_step++)) {
                        return;
                    }
                }
                auto const final_inv = Neuralyzer::Entity::validateEntityInvariants(*dm);
                ++out.live_invariant_audits_run;
                if (!final_inv.ok()) {
                    stop_requested.store(true, std::memory_order_relaxed);
                    out.ok = false;
                    out.failing_seed = seed;
                    out.failing_step = drain_step;
                    out.failure_report =
                            "[EntityInvariantChecker post-undo drain] " +
                            final_inv.violations.front();
                    out.failing_seed_trace = seed_trace;
                    return;
                }
            }

            ++out.seeds_completed;
        }
    };

    if (num_workers <= 1U) {
        run_worker(WorkerSlice{.worker_idx = 0U, .s_begin = 0U, .s_end = config.num_seeds});
    } else {
        std::vector<std::thread> pool;
        pool.reserve(num_workers);
        std::size_t const chunk = (config.num_seeds + num_workers - 1U) / num_workers;
        for (std::size_t w = 0U; w < num_workers; ++w) {
            std::size_t const s_begin = w * chunk;
            std::size_t const s_end = std::min(config.num_seeds, s_begin + chunk);
            if (s_begin >= s_end) {
                break;
            }
            pool.emplace_back(
                    run_worker,
                    WorkerSlice{.worker_idx = w, .s_begin = s_begin, .s_end = s_end});
        }
        for (std::thread & t: pool) {
            t.join();
        }
    }

    for (WorkerResult & wr: worker_results) {
        final_report.seeds_completed += wr.seeds_completed;
        final_report.total_exec_attempts += wr.total_exec_attempts;
        final_report.succeeded_exec_count += wr.succeeded_exec_count;
        final_report.failed_atomic_exec_count += wr.failed_atomic_exec_count;
        final_report.undo_verifications_run += wr.undo_verifications_run;
        final_report.live_invariant_audits_run += wr.live_invariant_audits_run;
        for (std::size_t i = 0U; i < enrolled.size(); ++i) {
            if (wr.succeeded_counts[i] > 0U) {
                final_report.succeeded_by_command[enrolled[i].name] += wr.succeeded_counts[i];
            }
            if (wr.failed_counts[i] > 0U) {
                final_report.failed_atomic_by_command[enrolled[i].name] += wr.failed_counts[i];
            }
            if (wr.undone_counts[i] > 0U) {
                final_report.undone_by_command[enrolled[i].name] += wr.undone_counts[i];
            }
        }
        if (!wr.ok && final_report.ok) {
            final_report.ok = false;
            final_report.failing_seed = wr.failing_seed;
            final_report.failing_step = wr.failing_step;
            final_report.failure_report = std::move(wr.failure_report);
            final_report.failing_seed_trace = std::move(wr.failing_seed_trace);
        }
    }

    auto const t_end = std::chrono::steady_clock::now();
    final_report.elapsed_ms =
            std::chrono::duration<double, std::milli>(t_end - t_start).count();
    return final_report;
}

}// namespace Neuralyzer::Entity::OracleV2
