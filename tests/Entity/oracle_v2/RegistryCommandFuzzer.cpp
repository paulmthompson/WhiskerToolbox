/**
 * @file RegistryCommandFuzzer.cpp
 * @brief Implementation of CommandRegistry auto-discovery, declarative contract resolution, and fuzzing
 */
#include "oracle_v2/RegistryCommandFuzzer.hpp"

#include "Commands/Core/CommandContext.hpp"
#include "Commands/Core/ICommand.hpp"
#include "Commands/Core/VariableSubstitution.hpp"
#include "Commands/MutationGuard.hpp"
#include "DataManager.hpp"
#include "DataManager/Entity/TimeEntityGroupQueries.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityGroupManager.hpp"
#include "Entity/EntityInvariantChecker.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Points/Point_Data.hpp"
#include "TimeController/TimeController.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"
#include "stochastic/FuzzRng.hpp"
#include "stochastic/SchemaParamSynthesizer.hpp"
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
    // Register a couple of TimeEntities on both clocks so RenameTimeFrame audits TimeEntity ownership!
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

    // Bind half of the "_b" sibling containers onto "fast_clk" so cross-clock SetTimeFrame and
    // cross-clock MoveByEntityIds (both convert_clock=true and convert_clock=false fault) are exercised!
    for (char const * fast_key: {"pts_b", "line_b", "ev_b", "ana_sparse"}) {
        EntityId const cid = dm.resolveDataKey(fast_key);
        EntityId const fast_clk_id = dm.resolveTimeKey(TimeKey("fast_clk"));
        if (cid.isValid() && fast_clk_id.isValid()) {
            (void) dm.setTimeKey(cid, fast_clk_id);
        }
    }

    // Seed two EntityGroupManager groups populated with a random subset of discrete elements
    auto * gm = dm.getEntityGroupManager();
    if (gm != nullptr) {
        GroupId const group_a = gm->createGroup("s3_group_a");
        GroupId const group_b = gm->createGroup("s3_group_b");

        auto assign_elements = [&](EntityId cid) {
            if (auto const pts = dm.getData<PointData>(cid)) {
                for (auto const elem: pts->elementsView()) {
                    if ((rng() & 1ULL) != 0ULL) {
                        gm->addEntityToGroup(((rng() & 1ULL) != 0ULL) ? group_a : group_b, elem.id());
                    }
                }
            } else if (auto const lines = dm.getData<LineData>(cid)) {
                for (auto const elem: lines->elementsView()) {
                    if ((rng() & 1ULL) != 0ULL) {
                        gm->addEntityToGroup(((rng() & 1ULL) != 0ULL) ? group_a : group_b, elem.id());
                    }
                }
            } else if (auto const masks = dm.getData<MaskData>(cid)) {
                for (auto const elem: masks->elementsView()) {
                    if ((rng() & 1ULL) != 0ULL) {
                        gm->addEntityToGroup(((rng() & 1ULL) != 0ULL) ? group_a : group_b, elem.id());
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
        commands::CommandRegistry const & registry) {
    std::vector<commands::CommandInfo> enrolled;
    for (commands::CommandInfo & info: registry.availableCommands()) {
        if (info.contract_spec.has_value()) {
            enrolled.push_back(std::move(info));
        }
    }
    std::ranges::sort(enrolled, [](commands::CommandInfo const & a, commands::CommandInfo const & b) {
        return a.name < b.name;
    });
    return enrolled;
}

std::vector<std::string> validateEnrolledCommandSpecs(
        std::span<commands::CommandInfo const> enrolled_commands) {
    using commands::CommandContractKind;
    using commands::ContractScopeKind;

    std::vector<std::string> errors;
    for (commands::CommandInfo const & info: enrolled_commands) {
        if (!info.contract_spec.has_value()) {
            errors.push_back("Command '" + info.name + "' is missing contract_spec");
            continue;
        }
        commands::CommandContractSpec const & spec = *info.contract_spec;
        if (spec.kind == CommandContractKind::CompositeMetaCommand) {
            continue;
        }

        auto require_schema_field = [&](std::string const & field_name, char const * role_label) {
            if (field_name.empty()) {
                errors.push_back(
                        "Command '" + info.name + "' contract_spec has empty " + role_label);
                return;
            }
            if (info.parameter_schema.field(field_name) == nullptr) {
                errors.push_back(
                        "Command '" + info.name + "' contract_spec " + role_label + "='" +
                        field_name + "' does not exist in ParameterSchema");
            }
        };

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
    }
    return errors;
}

ResolvedCommandContract resolveCommandContract(
        commands::CommandInfo const & info,
        std::string const & params_json,
        IdentitySnapshot const & before) {
    using commands::ContractScopeKind;

    ResolvedCommandContract out;
    if (!info.contract_spec.has_value()) {
        out.exec_scope = ContractTargetScope::readOnly(info.name);
        out.undo_scope = ContractTargetScope::readOnly("Undo(" + info.name + ")");
        return out;
    }

    commands::CommandContractSpec const & spec = *info.contract_spec;
    auto const parsed = rfl::json::read<rfl::Generic>(params_json.empty() ? "{}" : params_json);
    rfl::Generic::Object const * obj =
            parsed ? std::get_if<rfl::Generic::Object>(&parsed->get()) : nullptr;

    std::string const primary_val = extractJsonStringField(obj, spec.primary_key_field);
    std::string const secondary_val = extractJsonStringField(obj, spec.secondary_key_field);

    bool const primary_exists =
            (spec.scope_kind == ContractScopeKind::SingleClock ||
             spec.scope_kind == ContractScopeKind::ClockRename)
                    ? before.clocks_by_key.contains(primary_val)
                    : before.containers_by_key.contains(primary_val);

    out.exec_contract = spec.contract;
    if (!primary_exists && spec.contract_if_primary_missing.has_value()) {
        out.exec_contract = *spec.contract_if_primary_missing;
    } else if (primary_exists && spec.contract_if_primary_exists.has_value()) {
        out.exec_contract = *spec.contract_if_primary_exists;
    }
    out.undo_contract = spec.undo_contract.value_or(spec.contract);

    std::string const undo_label = "Undo(" + info.name + ")";
    switch (spec.scope_kind) {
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

    return out;
}

CommandFuzzReport runRegistryCommandFuzzer(
        CommandFuzzConfig const & config,
        commands::CommandRegistry const & registry) {
    using Neuralyzer::TestStochastic::ContractFuzzSynthesisOptions;
    using Neuralyzer::TestStochastic::randomIndex;
    using Neuralyzer::TestStochastic::SchemaParamSynthesizer;

    auto const t_start = std::chrono::steady_clock::now();

    // Warm up DataManager once on the calling thread so static format-loader registration
    // completes before worker threads spawn concurrently.
    {
        commands::CommandGuard const warm_guard;
        DataManager const warm_dm;
        (void) warm_dm;
    }

    auto const enrolled = discoverEnrolledCommands(registry);
    CommandFuzzReport final_report;
    final_report.enrolled_command_count = enrolled.size();
    if (enrolled.empty() || config.num_seeds == 0U) {
        return final_report;
    }

    auto const spec_errors = validateEnrolledCommandSpecs(enrolled);
    if (!spec_errors.empty()) {
        final_report.ok = false;
        final_report.failure_report = spec_errors.front();
        return final_report;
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

        std::uniform_real_distribution<double> u01(0.0, 1.0);

        for (std::size_t s_idx = slice.s_begin; s_idx < slice.s_end; ++s_idx) {
            if (stop_requested.load(std::memory_order_relaxed)) {
                return;
            }

            std::uint64_t const seed = config.base_seed + static_cast<std::uint64_t>(s_idx);
            std::mt19937_64 rng(seed);
            std::uint64_t symbol_serial = 1ULL;
            seed_trace.clear();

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
                        resolveCommandContract(info, effective_params_json, s_before);

                commands::CommandContext step_ctx = ctx;
                if (!draw.injected_negative_fault &&
                    info.contract_spec->scope_kind == commands::ContractScopeKind::ReadOnly &&
                    u01(rng) < config.negative_fault_probability) {
                    // Exercise missing-controller failure atomicity on navigation commands (e.g. AdvanceFrame)
                    step_ctx.time_controller = nullptr;
                }

                commands::CommandResult const exec_res = cmd->execute(step_ctx);
                ++out.total_exec_attempts;

                {
                    std::ostringstream oss;
                    oss << "step " << step << ": " << info.name << "(" << effective_params_json
                        << ") -> " << (exec_res.success ? "OK" : ("FAIL: " + exec_res.error_message));
                    seed_trace.push_back(oss.str());
                }

                captureIdentitySnapshotInto(*dm, s_after);

                if (!exec_res.success) {
                    // Universal Failure-Atomicity Law: !result.success ==> Bucket 0: IdentityInvariant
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
                    if (info.supports_undo && cmd->isUndoable()) {
                        undo_stack.push_back(IndexedUndoFrame{
                                .cmd_idx = cmd_idx,
                                .frame = UndoFrame{
                                        .cmd = std::move(cmd),
                                        .cmd_name = info.name,
                                        .undo_contract = resolved.undo_contract,
                                        .undo_scope = std::move(resolved.undo_scope)}});
                    } else if (info.contract_spec->scope_kind !=
                               commands::ContractScopeKind::ReadOnly) {
                        // A non-undoable workspace mutation establishes a new undo checkpoint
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
                            "[Post-Undo-Drain EntityInvariantChecker] " +
                            final_inv.violations.front();
                    out.failing_seed_trace = seed_trace;
                    return;
                }
            }

            ++out.seeds_completed;
        }
    };

    if (num_workers == 1U) {
        run_worker(WorkerSlice{.worker_idx = 0U, .s_begin = 0U, .s_end = config.num_seeds});
    } else {
        std::vector<std::thread> threads;
        threads.reserve(num_workers);
        for (std::size_t w = 0U; w < num_workers; ++w) {
            std::size_t const s_begin = (w * config.num_seeds) / num_workers;
            std::size_t const s_end = ((w + 1U) * config.num_seeds) / num_workers;
            threads.emplace_back(
                    run_worker,
                    WorkerSlice{.worker_idx = w, .s_begin = s_begin, .s_end = s_end});
        }
        for (std::thread & th: threads) {
            th.join();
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
            std::string const & name = enrolled[i].name;
            if (wr.succeeded_counts[i] > 0U) {
                final_report.succeeded_by_command[name] += wr.succeeded_counts[i];
            }
            if (wr.failed_counts[i] > 0U) {
                final_report.failed_atomic_by_command[name] += wr.failed_counts[i];
            }
            if (wr.undone_counts[i] > 0U) {
                final_report.undone_by_command[name] += wr.undone_counts[i];
            }
        }

        if (!wr.ok && (final_report.ok || wr.failing_seed < final_report.failing_seed)) {
            final_report.ok = false;
            final_report.failing_seed = wr.failing_seed;
            final_report.failing_step = wr.failing_step;
            final_report.failure_report = std::move(wr.failure_report);
            final_report.failing_seed_trace = std::move(wr.failing_seed_trace);
        }
    }

    auto const t_end = std::chrono::steady_clock::now();
    final_report.elapsed_ms = std::chrono::duration<double, std::milli>(t_end - t_start).count();
    return final_report;
}

}// namespace Neuralyzer::Entity::OracleV2
