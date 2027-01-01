/**
 * @file RegistryCommandFuzzer.cpp
 * @brief Implementation of CommandRegistry auto-discovery, sidecar contract resolution, and fuzzing
 */
#include "oracle_v2/RegistryCommandFuzzer.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "Commands/Core/CommandContext.hpp"
#include "Commands/Core/CommandDescriptor.hpp"
#include "Commands/Core/ICommand.hpp"
#include "Commands/Core/SequenceExecution.hpp"
#include "Commands/MutationGuard.hpp"
#include "Commands/register_core_commands.hpp"
#include "DataManager.hpp"
#include "DataManager/Entity/TimeEntityGroupQueries.hpp"
#include "DataSynthesizer/GeneratorRegistry.hpp"
#include "DataSynthesizer/register_datasynthesizer_commands.hpp"
#include "Entity/EntityGroupManager.hpp"
#include "Entity/EntityInvariantChecker.hpp"
#include "Entity/EntityRegistry.hpp"
#include "TensorDesign/TensorDesignBuilder.hpp"
#include "TensorDesign/TensorDesignSpec.hpp"
#include "TimeController/TimeController.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"
#include "TransformsV2/register_transformsv2_commands.hpp"
#include "oracle_v2/CommandContractGuard.hpp"
#include "oracle_v2/ContainerDigest.hpp"
#include "oracle_v2/MetamorphicLineageVerifier.hpp"
#include "oracle_v2/ScratchPipelineSynthesizer.hpp"
#include "stochastic/FuzzRng.hpp"
#include "stochastic/SchemaParamSynthesizer.hpp"
#include "stochastic/ScratchArtifactPool.hpp"
#include "stochastic/StochasticWorkspaceSeeder.hpp"

#include <rfl/Generic.hpp>
#include <rfl/json.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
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

[[nodiscard]] std::string resolveBuildTensorDesignPrimaryKey(rfl::Generic::Object const * obj) {
    std::string direct = extractJsonStringField(obj, "output_key");
    if (!direct.empty() || obj == nullptr) {
        return direct;
    }
    if (auto const in_obj_val = obj->get("inline_design")) {
        if (auto const * in_obj = std::get_if<rfl::Generic::Object>(&in_obj_val->get())) {
            if (std::string const tk = extractJsonStringField(in_obj, "tensor_key"); !tk.empty()) {
                return tk;
            }
        }
    }
    auto extract_from_json_text = [](std::string const & text) -> std::string {
        if (text.empty()) {
            return {};
        }
        auto const parsed = rfl::json::read<rfl::Generic>(text);
        auto const * sub_obj =
                parsed ? std::get_if<rfl::Generic::Object>(&parsed->get()) : nullptr;
        return extractJsonStringField(sub_obj, "tensor_key");
    };
    if (std::string const inline_str = extractJsonStringField(obj, "inline_design_json");
        !inline_str.empty()) {
        if (std::string const tk = extract_from_json_text(inline_str); !tk.empty()) {
            return tk;
        }
    }
    if (std::string const path = extractJsonStringField(obj, "design_json_path");
        !path.empty()) {
        std::error_code ec;
        if (std::filesystem::is_regular_file(path, ec)) {
            std::ifstream ifs(path);
            std::string const raw(
                    (std::istreambuf_iterator<char>(ifs)),
                    std::istreambuf_iterator<char>());
            return extract_from_json_text(raw);
        }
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
    using Neuralyzer::TestStochastic::collectOwnedDiscreteElements;
    using Neuralyzer::TestStochastic::HostedDataSlot;
    using Neuralyzer::TestStochastic::seedAllWorkspaceFamilies;

    std::uint64_t next_payload_serial = 1ULL;
    std::vector<HostedDataSlot> slots;
    (void) seedAllWorkspaceFamilies(dm, rng, next_payload_serial, slots);

    (void) Neuralyzer::Entity::ensureTimeEntityIds(
            dm, TimeKey("time"), TimeFrameIndex{0}, TimeFrameIndex{2});
    (void) Neuralyzer::Entity::ensureTimeEntityIds(
            dm, TimeKey("fast_clk"), TimeFrameIndex{0}, TimeFrameIndex{3});

    for (char const * fast_key: {"pts_b", "line_b", "ev_b", "ana_sparse"}) {
        EntityId const cid = dm.resolveDataKey(fast_key);
        EntityId const fast_clk_id = dm.resolveTimeKey(TimeKey("fast_clk"));
        if (cid.isValid() && fast_clk_id.isValid()) {
            (void) dm.setTimeKey(cid, fast_clk_id);
        }
    }

    if (auto const ana_keys = dm.getKeys<AnalogTimeSeries>(); !ana_keys.empty()) {
        Neuralyzer::TensorDesign::DesignSpec seed_spec;
        seed_spec.tensor_key = "seed_derived_td";
        seed_spec.output_time_key = "time";
        seed_spec.row_source = {
                .kind = Neuralyzer::TensorDesign::RowSourceKind::TimeFrame,
                .time_key = "time"};
        seed_spec.columns.push_back(Neuralyzer::TensorDesign::ColumnSpec{
                .name = "ana_col",
                .source_key = ana_keys.front()});
        (void) Neuralyzer::TensorDesign::populateDataManager(dm, seed_spec);
    }

    auto * gm = dm.getEntityGroupManager();
    if (gm != nullptr) {
        GroupId const group_a = gm->createGroup("s3_group_a");
        GroupId const group_b = gm->createGroup("s3_group_b");

        for (EntityId const cid: dm.getAllContainerIds()) {
            for (EntityId const eid: collectOwnedDiscreteElements(dm, cid)) {
                if ((rng() & 1ULL) != 0ULL) {
                    gm->addEntityToGroup(
                            ((rng() & 1ULL) != 0ULL) ? group_a : group_b, eid);
                }
            }
        }
    }
}

[[nodiscard]] std::vector<TestStochastic::DynamicGeneratorSpec> buildGeneratorCatalog(
        CommandFuzzCatalog const & catalog) {
    std::vector<TestStochastic::DynamicGeneratorSpec> generator_catalog;
    auto const & gen_reg = Neuralyzer::DataSynthesizer::GeneratorRegistry::instance();
    for (std::string const & gen_name: gen_reg.listAllGenerators()) {
        if (auto meta = gen_reg.getMetadata(gen_name)) {
            TestStochastic::FuzzFieldBindingMap gen_bindings;
            if (auto const * found_b = catalog.findGeneratorBindings(gen_name)) {
                gen_bindings = *found_b;
            }
            generator_catalog.push_back(TestStochastic::DynamicGeneratorSpec{
                    .generator_name = gen_name,
                    .output_type = std::move(meta->output_type),
                    .parameter_schema = std::move(meta->parameter_schema),
                    .field_bindings = std::move(gen_bindings)});
        }
    }
    return generator_catalog;
}

void recordSavedScratchArtifact(
        commands::CommandInfo const & info,
        CommandFuzzSpec const & fuzz_spec,
        commands::ICommand const & executed_cmd,
        DataManager const & dm,
        TestStochastic::ScratchArtifactPool & scratch_pool) {
    for (ParameterFieldDescriptor const & f: info.parameter_schema.fields) {
        auto const it_b = fuzz_spec.field_bindings.find(f.name);
        if (it_b == fuzz_spec.field_bindings.end() ||
            it_b->second.role != TestStochastic::FuzzFieldRole::ScratchFilePath ||
            f.path_field_kind != PathFieldKind::SaveFilePath ||
            it_b->second.related_field.empty()) {
            continue;
        }
        std::string const effective_json = executed_cmd.toJson();
        auto const parsed_exec = rfl::json::read<rfl::Generic>(effective_json);
        auto const * exec_obj =
                parsed_exec ? std::get_if<rfl::Generic::Object>(&parsed_exec->get()) : nullptr;
        std::string const saved_path = extractJsonStringField(exec_obj, f.name);
        std::string const saved_key = extractJsonStringField(exec_obj, it_b->second.related_field);
        std::string const saved_fmt = extractJsonStringField(exec_obj, "format");
        EntityId const saved_cid = dm.resolveDataKey(saved_key);
        if (!saved_path.empty() && saved_cid.isValid()) {
            auto const var = dm.getLatestPayload(saved_cid);
            bool const has_rows = var.has_value() && containerElementCount(*var) > 0U;
            scratch_pool.recordSavedArtifact(
                    saved_path,
                    saved_fmt.empty() ? "csv" : saved_fmt,
                    dm.getType(saved_cid),
                    has_rows);
        }
        break;
    }
}

struct FuzzWorkerResult {
    std::size_t seeds_completed = 0;
    std::size_t swarm_seeds_executed = 0;
    std::size_t total_exec_attempts = 0;
    std::size_t succeeded_exec_count = 0;
    std::size_t failed_atomic_exec_count = 0;
    std::size_t undo_verifications_run = 0;
    std::size_t live_invariant_audits_run = 0;
    std::vector<std::size_t> succeeded_counts;
    std::vector<std::size_t> failed_counts;
    std::vector<std::size_t> undone_counts;
};

struct DedupFailureCollector {
    std::size_t max_unique_failures = 1;
    std::atomic<bool> & stop_requested;
    std::mutex mutex;
    std::map<std::string, std::size_t> seen_keys;
    std::vector<TestStochastic::DeduplicatedSeedFailure> unique_failures;

    void record(
            std::uint64_t const seed,
            std::size_t const step,
            std::string_view const verb,// NOLINT(bugprone-easily-swappable-parameters)
            std::string_view const phase,
            std::string failure_msg,
            std::vector<std::string> swarm_verbs,
            std::vector<std::string> trace) {
        std::string const key =
                TestStochastic::normalizeFailureDedupKey(verb, phase, failure_msg);
        std::scoped_lock const lock(mutex);
        auto const it = seen_keys.find(key);
        if (it != seen_keys.end()) {
            auto & rec = unique_failures[it->second];
            ++rec.duplicate_hits;
            if (seed < rec.first_seed) {
                rec.first_seed = seed;
                rec.failing_step = step;
                rec.failure_report = std::move(failure_msg);
                rec.active_swarm_verbs = std::move(swarm_verbs);
                rec.failing_seed_trace = std::move(trace);
            }
            return;
        }
        if (unique_failures.size() < max_unique_failures) {
            seen_keys.emplace(key, unique_failures.size());
            unique_failures.push_back(TestStochastic::DeduplicatedSeedFailure{
                    .dedup_key = key,
                    .first_seed = seed,
                    .failing_step = step,
                    .duplicate_hits = 1U,
                    .failure_report = std::move(failure_msg),
                    .active_swarm_verbs = std::move(swarm_verbs),
                    .failing_seed_trace = std::move(trace)});
        }
        if (unique_failures.size() >= max_unique_failures) {
            stop_requested.store(true, std::memory_order_relaxed);
        }
    }
};

struct CommandTraceRecord {
    bool is_undo = false;
    std::size_t step = 0U;
    std::string_view command_name;
    std::string params_json;
    bool success = false;
    std::string error_message;
};

[[nodiscard]] std::vector<std::string> formatCommandTrace(
        std::span<CommandTraceRecord const> const records) {
    std::vector<std::string> out;
    out.reserve(records.size());
    for (CommandTraceRecord const & rec: records) {
        if (rec.is_undo) {
            out.push_back(
                    "undo(" + std::string{rec.command_name} + ") -> " +
                    (rec.success ? std::string{"OK"} : ("ERR: " + rec.error_message)));
        } else {
            out.push_back(
                    "step " + std::to_string(rec.step) + ": " + std::string{rec.command_name} +
                    "(" + rec.params_json + ") -> " +
                    (rec.success ? std::string{"OK"} : ("FAIL: " + rec.error_message)));
        }
    }
    return out;
}

[[nodiscard]] bool commandHasSaveFilePathBinding(
        commands::CommandInfo const & info,
        CommandFuzzSpec const * const fuzz_spec) {
    if (fuzz_spec == nullptr) {
        return false;
    }
    return std::ranges::any_of(
            info.parameter_schema.fields, [&](ParameterFieldDescriptor const & f) {
                auto const it_b = fuzz_spec->field_bindings.find(f.name);
                return it_b != fuzz_spec->field_bindings.end() &&
                       it_b->second.role == TestStochastic::FuzzFieldRole::ScratchFilePath &&
                       f.path_field_kind == PathFieldKind::SaveFilePath &&
                       !it_b->second.related_field.empty();
            });
}

struct FuzzSeedContext {
    CommandFuzzConfig const & config;
    commands::CommandRegistry const & registry;
    CommandFuzzCatalog const & catalog;
    std::span<commands::CommandInfo const> enrolled;
    std::span<CommandFuzzSpec const * const> enrolled_specs;
    std::span<std::uint8_t const> destructive_mask;
    std::span<std::uint8_t const> has_save_file_mask;
    std::vector<TestStochastic::DynamicGeneratorSpec> const & generator_catalog;
    DedupFailureCollector & failures;
};

void runFuzzSeed(
        std::uint64_t const seed,
        FuzzSeedContext const & fctx,
        TestStochastic::ScratchArtifactPool & scratch_pool,
        CommandContractGuard & contract_guard,
        IdentitySnapshot & initial_snapshot,
        std::vector<CommandTraceRecord> & seed_trace,
        FuzzWorkerResult & out) {
    using Neuralyzer::TestStochastic::ContractFuzzSynthesisOptions;
    using Neuralyzer::TestStochastic::randomIndex;
    using Neuralyzer::TestStochastic::SchemaParamSynthesizer;

    scratch_pool.resetForNextSeed();
    std::mt19937_64 rng(seed);
    std::vector<std::size_t> const active_cmd_indices = TestStochastic::selectSwarmVerbIndices(
            fctx.enrolled.size(), fctx.destructive_mask, fctx.config.swarm_policy, rng);
    bool const is_swarm_seed = active_cmd_indices.size() < fctx.enrolled.size();
    if (is_swarm_seed) {
        ++out.swarm_seeds_executed;
    }
    auto build_swarm_verbs_for_failure = [&]() {
        std::vector<std::string> names;
        if (is_swarm_seed) {
            names.reserve(active_cmd_indices.size());
            for (std::size_t const idx: active_cmd_indices) {
                names.push_back(fctx.enrolled[idx].name);
            }
        }
        return names;
    };

    std::uint64_t symbol_serial = 1ULL;
    seed_trace.clear();

    ContractFuzzSynthesisOptions synth_opts;
    synth_opts.negative_fault_probability = fctx.config.negative_fault_probability;
    synth_opts.allow_runtime_frame_variables = true;
    synth_opts.available_generators = &fctx.generator_catalog;
    synth_opts.scratch_pool = &scratch_pool;

    std::uniform_real_distribution<double> u01(0.0, 1.0);

    auto fail_seed = [&](std::size_t const step,
                         std::string_view const verb,
                         std::string_view const phase,
                         std::string msg) {
        fctx.failures.record(
                seed,
                step,
                verb,
                phase,
                std::move(msg),
                build_swarm_verbs_for_failure(),
                formatCommandTrace(seed_trace));
    };

    std::shared_ptr<DataManager> dm;
    {
        commands::CommandGuard const seed_guard;
        dm = std::make_shared<DataManager>();
        seedFuzzWorkspace(*dm, rng);
    }

    TimeController time_controller;
    time_controller.setCurrentTime(TimeFrameIndex{8}, dm->getTime(TimeKey("time")));

    TombstoneLedger ledger;
    captureIdentitySnapshotInto(*dm, initial_snapshot);
    if (auto const init_errs = ledger.recordSnapshot(initial_snapshot); !init_errs.empty()) {
        fail_seed(0U, "SeedWorkspace", "init", init_errs.front());
        return;
    }

    contract_guard.reset(ledger);
    commands::CommandContext ctx;
    ctx.data_manager = dm;
    ctx.time_controller = &time_controller;
    ctx.observer = &contract_guard;

    struct UndoEntry {
        std::size_t cmd_idx = 0;
        std::unique_ptr<commands::ICommand> cmd;
        std::string_view cmd_name;
    };
    std::vector<UndoEntry> undo_stack;
    undo_stack.reserve(fctx.config.steps_per_seed);

    auto pop_and_verify_undo = [&](std::size_t const step_num) -> bool {
        UndoEntry top = std::move(undo_stack.back());
        undo_stack.pop_back();

        commands::CommandResult const undo_res = commands::undoCommand(*top.cmd, ctx);
        seed_trace.push_back(CommandTraceRecord{
                .is_undo = true,
                .step = step_num,
                .command_name = top.cmd_name,
                .params_json = {},
                .success = undo_res.success,
                .error_message = undo_res.success ? std::string{} : undo_res.error_message});

        ++out.undo_verifications_run;
        if (undo_res.success) {
            ++out.undone_counts[top.cmd_idx];
        }
        if (!undo_res.success || !contract_guard.ok()) {
            fail_seed(
                    step_num,
                    top.cmd_name,
                    "undo",
                    !contract_guard.ok()
                            ? contract_guard.formatViolations()
                            : ("LIFO undo() failed on '" + std::string{top.cmd_name} +
                               "': " + undo_res.error_message));
            return false;
        }
        return true;
    };

    for (std::size_t step = 0U; step < fctx.config.steps_per_seed; ++step) {
        bool const workspace_empty = dm->getAllContainerIds().empty();
        if (!undo_stack.empty() &&
            (workspace_empty || u01(rng) < fctx.config.mid_stream_undo_probability)) {
            if (!pop_and_verify_undo(step)) {
                return;
            }
            continue;
        }

        std::size_t const cmd_idx =
                active_cmd_indices[randomIndex(rng, active_cmd_indices.size())];
        commands::CommandInfo const & info = fctx.enrolled[cmd_idx];
        CommandFuzzSpec const & fuzz_spec = *fctx.enrolled_specs[cmd_idx];

        std::int64_t const clamped_cur_frame =
                std::clamp<std::int64_t>(time_controller.currentTimeIndex().getValue(), 0, 31);
        std::int64_t const mark_frame =
                (clamped_cur_frame > 0)
                        ? static_cast<std::int64_t>(
                                  rng() % static_cast<std::uint64_t>(clamped_cur_frame + 1))
                        : 0;
        ctx.runtime_variables["current_frame"] = std::to_string(clamped_cur_frame);
        ctx.runtime_variables["mark_frame"] = std::to_string(mark_frame);

        std::string raw_params_json;
        bool injected_negative_fault = false;
        if (info.name == "RunTransformsV2Pipeline") {
            raw_params_json = synthesizeRunTransformsPipelineCommandJson(
                    false, *dm, scratch_pool, rng, symbol_serial,
                    fctx.config.negative_fault_probability);
        } else if (info.name == "RunTransformsV2PipelineAtTime") {
            raw_params_json = synthesizeRunTransformsPipelineCommandJson(
                    true, *dm, scratch_pool, rng, symbol_serial,
                    fctx.config.negative_fault_probability);
        } else if (info.name == "BuildTensorDesign") {
            raw_params_json = synthesizeBuildTensorDesignCommandJson(
                    *dm, scratch_pool, rng, symbol_serial, fctx.config.negative_fault_probability);
        } else if (info.name == "PropagateUncertainty") {
            raw_params_json = synthesizePropagateUncertaintyCommandJson(
                    *dm, rng, symbol_serial, fctx.config.negative_fault_probability);
        } else if (info.name == "ForEachKey") {
            raw_params_json = synthesizeForEachKeyCommandJson(
                    *dm, scratch_pool, rng, symbol_serial, fctx.config.negative_fault_probability);
        } else {
            synth_opts.field_bindings = &fuzz_spec.field_bindings;
            auto const draw = SchemaParamSynthesizer::synthesizeContractFuzz(
                    info.parameter_schema, *dm, rng, symbol_serial, synth_opts);
            raw_params_json = draw.params_json;
            injected_negative_fault = draw.injected_negative_fault;
        }

        auto parsed_generic = rfl::json::read<rfl::Generic>(raw_params_json);
        if (!parsed_generic) {
            fail_seed(
                    step,
                    info.name,
                    "synthesize",
                    "Synthesizer produced invalid JSON for '" + info.name + "': " + raw_params_json);
            return;
        }

        commands::CommandSequenceDescriptor seq;
        seq.commands.push_back(commands::CommandDescriptor{
                .command_name = info.name,
                .parameters = std::move(parsed_generic.value())});

        bool const null_time_controller_fault =
                !injected_negative_fault &&
                fuzz_spec.contract_spec.kind == CommandContractKind::Direct &&
                fuzz_spec.contract_spec.scope_kind == ContractScopeKind::ReadOnly &&
                u01(rng) < fctx.config.negative_fault_probability;
        if (null_time_controller_fault) {
            ctx.time_controller = nullptr;
        }
        commands::SequenceResult seq_res =
                commands::executeSequence(seq, ctx, /*stop_on_error=*/true);
        ctx.time_controller = &time_controller;
        ++out.total_exec_attempts;

        bool const failed_to_instantiate =
                (seq_res.result.success && seq_res.executed_commands.empty()) ||
                (!seq_res.result.success &&
                 seq_res.result.error_message.starts_with("Unknown command '"));
        if (failed_to_instantiate) {
            fail_seed(
                    step,
                    info.name,
                    "instantiate",
                    "executeSequence failed to instantiate '" + info.name + "' from raw JSON: " +
                            raw_params_json + " (" + seq_res.result.error_message + ")");
            return;
        }

        std::unique_ptr<commands::ICommand> executed_cmd;
        if (!seq_res.executed_commands.empty()) {
            executed_cmd = std::move(seq_res.executed_commands.front());
        }

        seed_trace.push_back(CommandTraceRecord{
                .is_undo = false,
                .step = step,
                .command_name = info.name,
                .params_json = std::move(raw_params_json),
                .success = seq_res.result.success,
                .error_message = seq_res.result.success ? std::string{} : seq_res.result.error_message});

        if (!seq_res.result.success) {
            ++out.failed_atomic_exec_count;
            ++out.failed_counts[cmd_idx];
            if (fuzz_spec.contract_spec.kind == CommandContractKind::CompositeMetaCommand) {
                undo_stack.clear();
                contract_guard.clearPendingUndos();
            }
        } else {
            ++out.succeeded_exec_count;
            ++out.succeeded_counts[cmd_idx];
        }

        bool const run_live_audit =
                (step + 1U == fctx.config.steps_per_seed) ||
                (fctx.config.live_invariant_stride > 0U &&
                 ((step + 1U) % fctx.config.live_invariant_stride) == 0U);
        if (run_live_audit) {
            auto const inv = Neuralyzer::Entity::validateEntityInvariants(*dm);
            ++out.live_invariant_audits_run;
            if (!inv.ok()) {
                fail_seed(step, info.name, "exec", "[EntityInvariantChecker] " + inv.violations.front());
                return;
            }
        }

        if (!contract_guard.ok()) {
            fail_seed(step, info.name, "exec", contract_guard.formatViolations());
            return;
        }

        if (seq_res.result.success && info.name == "BuildTensorDesign" &&
            !seq_res.result.affected_keys.empty()) {
            EntityId const td_cid = dm->resolveDataKey(seq_res.result.affected_keys.front());
            if (td_cid.isValid()) {
                auto const meta_rep =
                        verifyTensorDesignMetamorphicLineage(*dm, td_cid, rng, /*max_sampled_rows=*/4U);
                if (!meta_rep.ok) {
                    fail_seed(step, info.name, "metamorphic", meta_rep.formatReport());
                    return;
                }
            }
        }

        if (seq_res.result.success && info.name == "PropagateUncertainty" &&
            !seq_res.result.affected_keys.empty()) {
            if (EntityRegistry const * reg = dm->getEntityRegistry(); reg != nullptr) {
                for (std::string const & out_k: seq_res.result.affected_keys) {
                    EntityId const out_cid = dm->resolveDataKey(out_k);
                    auto const prod = reg->findProducerOp(
                            VersionedEntityId{.id = out_cid, .version = 0U});
                    if (!out_cid.isValid() || !prod.has_value() || prod->steps.empty() ||
                        prod->steps.front().operation_name != "PropagateUncertainty" ||
                        prod->inputs.empty()) {
                        fail_seed(
                                step,
                                info.name,
                                "provenance",
                                "PropagateUncertainty output '" + out_k +
                                        "' missing committed 'PropagateUncertainty' OpNode");
                        return;
                    }
                    VersionedEntityId const target_vid = prod->inputs.front().source;
                    if (reg->isAlive(target_vid.id) &&
                        reg->editVersion(target_vid.id) == target_vid.version) {
                        auto const consumers =
                                reg->findConsumerOps(target_vid, "PropagateUncertainty");
                        bool const found = std::ranges::any_of(
                                consumers, [&](auto const & op) { return op.op_id == prod->op_id; });
                        if (!found) {
                            fail_seed(
                                    step,
                                    info.name,
                                    "provenance",
                                    "EntityRegistry::findConsumerOps failed to index live PropagateUncertainty OpNode on target");
                            return;
                        }
                    }
                }
            }
        }

        if (seq_res.result.success && executed_cmd != nullptr) {
            if (fctx.has_save_file_mask[cmd_idx] != 0U) {
                recordSavedScratchArtifact(info, fuzz_spec, *executed_cmd, *dm, scratch_pool);
            }
            if (executed_cmd->isUndoable()) {
                undo_stack.push_back(UndoEntry{
                        .cmd_idx = cmd_idx,
                        .cmd = std::move(executed_cmd),
                        .cmd_name = info.name});
            } else if (fuzz_spec.contract_spec.kind == CommandContractKind::CompositeMetaCommand) {
                if (!seq_res.result.affected_keys.empty()) {
                    undo_stack.clear();
                    contract_guard.clearPendingUndos();
                }
            } else if (fuzz_spec.contract_spec.scope_kind != ContractScopeKind::ReadOnly) {
                undo_stack.clear();
                contract_guard.clearPendingUndos();
            }
        }
    }

    if (fctx.config.drain_undo_at_seed_end) {
        std::size_t drain_step = fctx.config.steps_per_seed;
        while (!undo_stack.empty()) {
            if (!pop_and_verify_undo(drain_step++)) {
                return;
            }
        }
        auto const final_inv = Neuralyzer::Entity::validateEntityInvariants(*dm);
        ++out.live_invariant_audits_run;
        if (!final_inv.ok()) {
            fail_seed(
                    drain_step,
                    "PostUndoDrain",
                    "undo",
                    "[EntityInvariantChecker post-undo drain] " + final_inv.violations.front());
            return;
        }
    }

    ++out.seeds_completed;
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

std::vector<std::string> findUnenrolledRegistryCommands(
        commands::CommandRegistry const & registry,
        CommandFuzzCatalog const & catalog) {
    std::vector<std::string> missing;
    for (commands::CommandInfo const & info: registry.availableCommands()) {
        if (catalog.findCommand(info.name) == nullptr) {
            missing.push_back(info.name);
        }
    }
    std::ranges::sort(missing);
    return missing;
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
                if (!spec.secondary_output_key_field.empty()) {
                    require_schema_field(
                            spec.secondary_output_key_field, "secondary_output_key_field");
                }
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
        std::string_view const command_name,
        std::string const & params_json,
        IdentitySnapshot const & before,
        CommandFuzzCatalog const & catalog) {
    ResolvedCommandContract out;
    CommandFuzzSpec const * fuzz_spec = catalog.findCommand(command_name);
    if (fuzz_spec == nullptr) {
        out.exec_scope = ContractTargetScope::readOnly(std::string{command_name});
        out.undo_scope = ContractTargetScope::readOnly("Undo(" + std::string{command_name} + ")");
        return out;
    }

    CommandContractSpec const & spec = fuzz_spec->contract_spec;
    auto const parsed = rfl::json::read<rfl::Generic>(params_json.empty() ? "{}" : params_json);
    rfl::Generic::Object const * obj =
            parsed ? std::get_if<rfl::Generic::Object>(&parsed->get()) : nullptr;

    std::string primary_val = extractJsonStringField(obj, spec.primary_key_field);
    if (primary_val.empty() && command_name == "BuildTensorDesign") {
        primary_val = resolveBuildTensorDesignPrimaryKey(obj);
    }
    std::string secondary_output_val =
            extractJsonStringField(obj, spec.secondary_output_key_field);
    if (primary_val.empty() && !secondary_output_val.empty()) {
        primary_val = std::move(secondary_output_val);
        secondary_output_val.clear();
    }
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
            bool apply_exists_override = true;
            if (spec.coalesce_only_when_primary_mergeable) {
                auto const it_existing = before.containers_by_key.find(primary_val);
                DM_DataType const existing_dt =
                        (it_existing != before.containers_by_key.end())
                                ? it_existing->second.data_type
                                : DM_DataType::Unknown;
                apply_exists_override =
                        (existing_dt == DM_DataType::Points ||
                         existing_dt == DM_DataType::Line ||
                         existing_dt == DM_DataType::Mask);
            }
            if (apply_exists_override) {
                out.exec_contract = *spec.contract_if_primary_exists;
            }
        }

        out.undo_contract = spec.undo_contract.value_or(spec.contract);
        if (!primary_exists && spec.undo_contract_if_primary_missing.has_value()) {
            out.undo_contract = *spec.undo_contract_if_primary_missing;
        } else if (primary_exists && spec.undo_contract_if_primary_exists.has_value()) {
            out.undo_contract = *spec.undo_contract_if_primary_exists;
        }

        // Refine per-container / per-flag contracts that are stricter than CoalesceOrBranch:
        // - CopyByEntityIds and CopyByTimeRange are PureMint/MonotonicTombstone on
        //   Points/Line/Mask/DigitalEvent, and only CoalesceOrBranch on DigitalInterval
        //   (Disjoint coalescing/absorption).
        // - SetDigitalEventAtTime is PureMint/MonotonicTombstone for present=true and
        //   MonotonicTombstone/PureMint for present=false.
        if (command_name == "CopyByEntityIds" || command_name == "CopyByTimeRange") {
            auto const it_dst = before.containers_by_key.find(primary_val);
            if (it_dst != before.containers_by_key.end() &&
                it_dst->second.data_type == DM_DataType::DigitalInterval) {
                out.exec_contract = IdentityContract::CoalesceOrBranch;
                out.undo_contract = IdentityContract::CoalesceOrBranch;
            }
        } else if (command_name == "SetDigitalEventAtTime" && obj != nullptr) {
            bool present = true;
            if (auto const res = obj->get("present"); res.has_value()) {
                if (auto const * b = std::get_if<bool>(&res->get()); b != nullptr) {
                    present = *b;
                }
            }
            if (!present) {
                out.exec_contract = IdentityContract::MonotonicTombstone;
                out.undo_contract = IdentityContract::PureMint;
            }
        }
    }

    std::string const exec_label{command_name};
    std::string const undo_label = "Undo(" + exec_label + ")";
    switch (effective_scope) {
        case ContractScopeKind::ReadOnly:
            out.exec_scope = ContractTargetScope::readOnly(exec_label);
            out.undo_scope = ContractTargetScope::readOnly(undo_label);
            break;
        case ContractScopeKind::SingleContainer:
            out.exec_scope = ContractTargetScope::forTarget(primary_val, exec_label);
            out.exec_scope.allow_primary_container_removal = spec.allow_primary_container_removal;
            out.undo_scope = ContractTargetScope::forTarget(primary_val, undo_label);
            if (!primary_exists && out.undo_contract == IdentityContract::MonotonicTombstone) {
                out.undo_scope.allow_primary_container_removal = true;
            }
            break;
        case ContractScopeKind::SingleClock:
            out.exec_scope = ContractTargetScope::forClock(primary_val, exec_label);
            out.undo_scope = ContractTargetScope::forClock(primary_val, undo_label);
            if (!primary_exists && out.undo_contract == IdentityContract::MonotonicTombstone) {
                out.undo_scope.allow_primary_container_removal = true;
            }
            break;
        case ContractScopeKind::ContainerRename:
            out.exec_scope =
                    ContractTargetScope::forContainerRename(primary_val, secondary_val, exec_label);
            out.undo_scope =
                    ContractTargetScope::forContainerRename(secondary_val, primary_val, undo_label);
            break;
        case ContractScopeKind::ClockRename:
            out.exec_scope =
                    ContractTargetScope::forClockRename(primary_val, secondary_val, exec_label);
            out.undo_scope =
                    ContractTargetScope::forClockRename(secondary_val, primary_val, undo_label);
            break;
        case ContractScopeKind::ClockRebind: {
            out.exec_scope =
                    ContractTargetScope::forClockRebind(primary_val, secondary_val, exec_label);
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
                    ContractTargetScope::forTransfer(primary_val, secondary_val, exec_label);
            out.undo_scope =
                    ContractTargetScope::forTransfer(secondary_val, primary_val, undo_label);
            break;
        case ContractScopeKind::CopyPair:
            out.exec_scope = ContractTargetScope::forCopy(primary_val, secondary_val, exec_label);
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
                    ContractTargetScope::forDerived(primary_val, std::move(upstreams), exec_label);
            if (!secondary_output_val.empty() && secondary_output_val != primary_val) {
                out.exec_scope.secondary_output_key = std::move(secondary_output_val);
            }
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
    auto const t_start = std::chrono::steady_clock::now();

    registerAllEnrolledCommandLibraries();

    {
        commands::CommandGuard const warm_guard;
        DataManager const warm_dm;
        (void) warm_dm;
    }

    auto const generator_catalog = buildGeneratorCatalog(catalog);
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
    std::vector<std::uint8_t> destructive_mask;
    destructive_mask.reserve(enrolled.size());
    std::vector<std::uint8_t> has_save_file_mask;
    has_save_file_mask.reserve(enrolled.size());
    for (commands::CommandInfo const & info: enrolled) {
        CommandFuzzSpec const * spec = catalog.findCommand(info.name);
        enrolled_specs.push_back(spec);
        destructive_mask.push_back(spec != nullptr && spec->is_destructive ? 1U : 0U);
        has_save_file_mask.push_back(commandHasSaveFilePathBinding(info, spec) ? 1U : 0U);
    }

    std::size_t num_workers = config.max_threads;
    if (num_workers == 0U) {
        unsigned int const hw = std::thread::hardware_concurrency();
        num_workers = (hw > 1U) ? std::min<std::size_t>(hw, 8U) : 1U;
    }
    num_workers = std::min<std::size_t>(num_workers, config.num_seeds);

    std::vector<FuzzWorkerResult> worker_results(num_workers);
    for (FuzzWorkerResult & wr: worker_results) {
        wr.succeeded_counts.assign(enrolled.size(), 0U);
        wr.failed_counts.assign(enrolled.size(), 0U);
        wr.undone_counts.assign(enrolled.size(), 0U);
    }

    std::atomic<bool> stop_requested{false};
    DedupFailureCollector failure_collector{
            .max_unique_failures = std::max<std::size_t>(1U, config.max_unique_failures),
            .stop_requested = stop_requested};
    FuzzSeedContext const seed_ctx{
            .config = config,
            .registry = registry,
            .catalog = catalog,
            .enrolled = enrolled,
            .enrolled_specs = enrolled_specs,
            .destructive_mask = destructive_mask,
            .has_save_file_mask = has_save_file_mask,
            .generator_catalog = generator_catalog,
            .failures = failure_collector};

    std::atomic<std::size_t> next_seed_idx{0U};
    constexpr std::size_t kWorkStealBatchSize = 8U;

    auto run_worker = [&](std::size_t const worker_idx) {
        FuzzWorkerResult & out = worker_results[worker_idx];
        TestStochastic::ScratchArtifactPool scratch_pool(
                "worker_" + std::to_string(worker_idx));
        CommandContractGuard contract_guard(catalog, registry);
        IdentitySnapshot initial_snapshot;
        std::vector<CommandTraceRecord> seed_trace;
        seed_trace.reserve(config.steps_per_seed);
        while (!stop_requested.load(std::memory_order_relaxed)) {
            std::size_t const batch_begin =
                    next_seed_idx.fetch_add(kWorkStealBatchSize, std::memory_order_relaxed);
            if (batch_begin >= config.num_seeds) {
                break;
            }
            std::size_t const batch_end = std::min(config.num_seeds, batch_begin + kWorkStealBatchSize);
            for (std::size_t s_idx = batch_begin; s_idx < batch_end; ++s_idx) {
                if (stop_requested.load(std::memory_order_relaxed)) {
                    return;
                }
                std::uint64_t const seed = config.base_seed + static_cast<std::uint64_t>(s_idx);
                try {
                    runFuzzSeed(
                            seed,
                            seed_ctx,
                            scratch_pool,
                            contract_guard,
                            initial_snapshot,
                            seed_trace,
                            out);
                } catch (std::exception const & ex) {
                    failure_collector.record(
                            seed,
                            seed_trace.size(),
                            "RegistryCommandFuzzer",
                            "exception",
                            std::string{"[UncaughtException] "} + ex.what(),
                            {},
                            formatCommandTrace(seed_trace));
                }
            }
        }
    };

    if (num_workers <= 1U) {
        run_worker(0U);
    } else {
        std::vector<std::thread> pool;
        pool.reserve(num_workers);
        for (std::size_t w = 0U; w < num_workers; ++w) {
            pool.emplace_back(run_worker, w);
        }
        for (std::thread & t: pool) {
            t.join();
        }
    }

    for (FuzzWorkerResult & wr: worker_results) {
        final_report.seeds_completed += wr.seeds_completed;
        final_report.swarm_seeds_executed += wr.swarm_seeds_executed;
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
    }

    if (!failure_collector.unique_failures.empty()) {
        auto & shared_unique_failures = failure_collector.unique_failures;
        std::ranges::sort(
                shared_unique_failures,
                [](TestStochastic::DeduplicatedSeedFailure const & a,
                   TestStochastic::DeduplicatedSeedFailure const & b) {
                    return a.first_seed < b.first_seed;
                });
        final_report.ok = false;
        final_report.failing_seed = shared_unique_failures.front().first_seed;
        final_report.failing_step = shared_unique_failures.front().failing_step;
        final_report.failure_report = shared_unique_failures.front().failure_report;
        final_report.failing_seed_trace = shared_unique_failures.front().failing_seed_trace;
        final_report.failing_seed_swarm_commands =
                shared_unique_failures.front().active_swarm_verbs;
        final_report.unique_failures = std::move(shared_unique_failures);
    }

    auto const t_end = std::chrono::steady_clock::now();
    final_report.elapsed_ms =
            std::chrono::duration<double, std::milli>(t_end - t_start).count();
    return final_report;
}

}// namespace Neuralyzer::Entity::OracleV2
