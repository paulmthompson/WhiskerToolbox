/**
 * @file FuzzActionStreamInterpreter.cpp
 * @brief Implementation of framework-agnostic shrinkable ShadowOracle v2 action-stream replay.
 */

#include "oracle_v2/FuzzActionStreamInterpreter.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "Commands/Core/CommandContext.hpp"
#include "Commands/Core/CommandDescriptor.hpp"
#include "Commands/Core/CommandRegistry.hpp"
#include "Commands/Core/ICommand.hpp"
#include "Commands/Core/SequenceExecution.hpp"
#include "Commands/MutationGuard.hpp"
#include "DataManager.hpp"
#include "DataManager/Entity/TimeEntityGroupQueries.hpp"
#include "DataSynthesizer/GeneratorRegistry.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityGroupManager.hpp"
#include "Entity/EntityInvariantChecker.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Points/Point_Data.hpp"
#include "TensorDesign/TensorDesignBuilder.hpp"
#include "TensorDesign/TensorDesignSpec.hpp"
#include "Tensors/RowDescriptor.hpp"
#include "Tensors/TensorData.hpp"
#include "Tensors/storage/TensorStorageWrapper.hpp"
#include "TimeController/TimeController.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"
#include "TransformsV2/Commands/RunTransformsV2Pipeline.hpp"
#include "oracle_v2/CommandContractGuard.hpp"
#include "oracle_v2/CommandFuzzCatalog.hpp"
#include "oracle_v2/ContainerDigest.hpp"
#include "oracle_v2/CowViewIsolationVerifier.hpp"
#include "oracle_v2/DataObjectMethodTable.hpp"
#include "oracle_v2/MetamorphicLineageVerifier.hpp"
#include "oracle_v2/RegistryCommandFuzzer.hpp"
#include "oracle_v2/ScratchPipelineSynthesizer.hpp"
#include "oracle_v2/TransformFuzzCatalog.hpp"
#include "stochastic/FuzzRng.hpp"
#include "stochastic/SchemaParamSynthesizer.hpp"
#include "stochastic/ScratchArtifactPool.hpp"
#include "stochastic/StochasticWorkspaceSeeder.hpp"

#include <rfl/Generic.hpp>
#include <rfl/json.hpp>

#include <algorithm>
#include <array>
#include <memory>
#include <random>
#include <string>
#include <utility>
#include <vector>

namespace Neuralyzer::Entity::OracleV2 {

namespace {

[[nodiscard]] std::vector<TestStochastic::DynamicGeneratorSpec> buildCachedGeneratorCatalog(
        CommandFuzzCatalog const & catalog) {
    std::vector<TestStochastic::DynamicGeneratorSpec> out;
    auto const & gen_reg = DataSynthesizer::GeneratorRegistry::instance();
    for (std::string const & gen_name: gen_reg.listAllGenerators()) {
        if (auto meta = gen_reg.getMetadata(gen_name)) {
            TestStochastic::FuzzFieldBindingMap bindings;
            if (auto const * found = catalog.findGeneratorBindings(gen_name)) {
                bindings = *found;
            }
            out.push_back(TestStochastic::DynamicGeneratorSpec{
                    .generator_name = gen_name,
                    .output_type = std::move(meta->output_type),
                    .parameter_schema = std::move(meta->parameter_schema),
                    .field_bindings = std::move(bindings)});
        }
    }
    return out;
}

[[nodiscard]] bool isSeededFamilyIntact(DataManager & dm, DM_DataType const family) {
    auto has_non_empty_clock = [](auto const & ptr) -> bool {
        auto const tf = ptr->getTimeFrame();
        return tf != nullptr && tf->getTotalFrameCount() > 0;
    };

    switch (family) {
        case DM_DataType::Points: {
            auto const a = dm.getData<PointData>("pts_a");
            auto const b = dm.getData<PointData>("pts_b");
            return a != nullptr && b != nullptr && !a->isView() && !a->isLazy() &&
                   !b->isView() && !b->isLazy() && has_non_empty_clock(a) &&
                   has_non_empty_clock(b);
        }
        case DM_DataType::Line: {
            auto const a = dm.getData<LineData>("line_a");
            auto const b = dm.getData<LineData>("line_b");
            return a != nullptr && b != nullptr && !a->isView() && !a->isLazy() &&
                   !b->isView() && !b->isLazy() && has_non_empty_clock(a) &&
                   has_non_empty_clock(b);
        }
        case DM_DataType::Mask: {
            auto const a = dm.getData<MaskData>("mask_a");
            auto const b = dm.getData<MaskData>("mask_b");
            return a != nullptr && b != nullptr && !a->isView() && !a->isLazy() &&
                   !b->isView() && !b->isLazy() && has_non_empty_clock(a) &&
                   has_non_empty_clock(b);
        }
        case DM_DataType::DigitalEvent: {
            auto const a = dm.getData<DigitalEventSeries>("ev_a");
            auto const b = dm.getData<DigitalEventSeries>("ev_b");
            return a != nullptr && b != nullptr && !a->storesRelativeTimes() && !a->isView() &&
                   !a->isLazy() && !b->storesRelativeTimes() && !b->isView() && !b->isLazy() &&
                   has_non_empty_clock(a) && has_non_empty_clock(b);
        }
        case DM_DataType::DigitalInterval: {
            auto const da = dm.getData<DigitalIntervalSeries>("iv_dis_a");
            auto const db = dm.getData<DigitalIntervalSeries>("iv_dis_b");
            auto const oa = dm.getData<DigitalIntervalSeries>("iv_ovl_a");
            auto const ob = dm.getData<DigitalIntervalSeries>("iv_ovl_b");
            return da != nullptr && db != nullptr && oa != nullptr && ob != nullptr &&
                   !da->isView() && !da->isLazy() && !db->isView() && !db->isLazy() &&
                   !oa->isView() && !oa->isLazy() && !ob->isView() && !ob->isLazy() &&
                   da->layout() == IntervalLayout::Disjoint &&
                   db->layout() == IntervalLayout::Disjoint &&
                   oa->layout() == IntervalLayout::Overlapping &&
                   ob->layout() == IntervalLayout::Overlapping && has_non_empty_clock(da) &&
                   has_non_empty_clock(db) && has_non_empty_clock(oa) && has_non_empty_clock(ob);
        }
        case DM_DataType::Analog: {
            auto const d = dm.getData<AnalogTimeSeries>("ana_dense");
            auto const s = dm.getData<AnalogTimeSeries>("ana_sparse");
            return d != nullptr && s != nullptr &&
                   d->getAnalogTimeSeries().size() == d->getNumSamples() &&
                   s->getAnalogTimeSeries().size() == s->getNumSamples() &&
                   has_non_empty_clock(d) && has_non_empty_clock(s);
        }
        case DM_DataType::Tensor: {
            auto const ord = dm.getData<TensorData>("ten_ord");
            auto const iv = dm.getData<TensorData>("ten_iv");
            auto const tm = dm.getData<TensorData>("ten_time");
            auto const eid = dm.getData<TensorData>("ten_eid");
            auto const lz = dm.getData<TensorData>("ten_lazy");
            return ord != nullptr && iv != nullptr && tm != nullptr && eid != nullptr &&
                   lz != nullptr && ord->ndim() == 2U && iv->ndim() == 2U && tm->ndim() == 2U &&
                   eid->ndim() == 2U && lz->ndim() == 2U && ord->numRows() > 0U &&
                   ord->numColumns() > 0U && iv->numColumns() > 0U && tm->numColumns() > 0U &&
                   eid->numColumns() > 0U && lz->numColumns() > 0U &&
                   ord->rowType() == RowType::Ordinal && iv->rowType() == RowType::Interval &&
                   tm->rowType() == RowType::TimeFrameIndex &&
                   eid->rowType() == RowType::EntityId &&
                   ord->storage().getStorageType() != TensorStorageType::Lazy &&
                   iv->storage().getStorageType() != TensorStorageType::Lazy &&
                   tm->storage().getStorageType() != TensorStorageType::Lazy &&
                   eid->storage().getStorageType() != TensorStorageType::Lazy &&
                   lz->storage().getStorageType() == TensorStorageType::Lazy;
        }
        default:
            return false;
    }
}

void recordSavedScratchArtifactIfApplicable(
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
        if (exec_obj == nullptr) {
            break;
        }
        auto extract_str = [exec_obj](std::string const & field_name) -> std::string {
            if (auto const res = exec_obj->get(field_name)) {
                if (auto const * s = std::get_if<std::string>(&res.value().get())) {
                    return *s;
                }
            }
            return {};
        };
        std::string const saved_path = extract_str(f.name);
        std::string const saved_key = extract_str(it_b->second.related_field);
        std::string const saved_fmt = extract_str("format");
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

template<typename ContainerT>
[[nodiscard]] MethodInvocationOutcome invokeMethodTableAt(
        MethodFuzzSession & session,
        std::string const & key,
        std::uint16_t const selector,
        std::mt19937_64 & rng) {
    auto const table = DataObjectMethodTable<ContainerT>::entries();
    std::size_t const idx = static_cast<std::size_t>(selector) % table.size();
    auto ptr = session.dm->getData<ContainerT>(key);
    return table[idx].invoke(session, key, *ptr, rng);
}

[[nodiscard]] MethodInvocationOutcome dispatchSeededFamilyMethod(
        MethodFuzzSession & session,
        DM_DataType const family,
        std::uint16_t const selector,
        std::mt19937_64 & rng) {
    bool const pick_b = ((selector & 1U) != 0U);
    std::uint16_t const method_sel = static_cast<std::uint16_t>(selector >> 1U);
    switch (family) {
        case DM_DataType::Points:
            return invokeMethodTableAt<PointData>(
                    session, pick_b ? "pts_b" : "pts_a", method_sel, rng);
        case DM_DataType::Line:
            return invokeMethodTableAt<LineData>(
                    session, pick_b ? "line_b" : "line_a", method_sel, rng);
        case DM_DataType::Mask:
            return invokeMethodTableAt<MaskData>(
                    session, pick_b ? "mask_b" : "mask_a", method_sel, rng);
        case DM_DataType::DigitalEvent:
            return invokeMethodTableAt<DigitalEventSeries>(
                    session, pick_b ? "ev_b" : "ev_a", method_sel, rng);
        case DM_DataType::DigitalInterval: {
            static constexpr std::array<char const *, 4> kIvKeys = {
                    "iv_dis_a", "iv_dis_b", "iv_ovl_a", "iv_ovl_b"};
            auto const iv_method_sel = static_cast<std::uint16_t>(selector >> 2U);
            return invokeMethodTableAt<DigitalIntervalSeries>(
                    session, kIvKeys[selector & 3U], iv_method_sel, rng);
        }
        case DM_DataType::Analog:
            return invokeMethodTableAt<AnalogTimeSeries>(
                    session, pick_b ? "ana_sparse" : "ana_dense", method_sel, rng);
        case DM_DataType::Tensor: {
            static constexpr std::array<char const *, 5> kTenKeys = {
                    "ten_ord", "ten_iv", "ten_time", "ten_eid", "ten_lazy"};
            auto const ten_method_sel = static_cast<std::uint16_t>(selector / kTenKeys.size());
            return invokeMethodTableAt<TensorData>(
                    session, kTenKeys[selector % kTenKeys.size()], ten_method_sel, rng);
        }
        default:
            return MethodInvocationOutcome{};
    }
}

[[nodiscard]] ContractVerificationReport makeStepFailure(
        std::size_t const step,
        std::string_view const label,// NOLINT(bugprone-easily-swappable-parameters)
        std::string detail) {
    ContractVerificationReport rep;
    rep.operation_label = "step[" + std::to_string(step) + "] " + std::string{label};
    rep.violations.push_back(std::move(detail));
    return rep;
}

}// namespace

ContractVerificationReport executeFuzzActionStream(
        std::span<FuzzActionDescriptor const> const actions,
        std::uint64_t const workspace_seed) {
    registerAllEnrolledCommandLibraries();

    auto const & cmd_reg = commands::CommandRegistry::instance();
    auto const & catalog = defaultCommandFuzzCatalog();
    static std::vector<TestStochastic::DynamicGeneratorSpec> const kGenerators =
            buildCachedGeneratorCatalog(catalog);
    static std::vector<commands::CommandInfo> const kEnrolled =
            discoverEnrolledCommands(cmd_reg, catalog);
    static std::vector<CommandFuzzSpec const *> const kEnrolledSpecs = [&]() {
        std::vector<CommandFuzzSpec const *> specs;
        specs.reserve(kEnrolled.size());
        for (auto const & info: kEnrolled) {
            specs.push_back(catalog.findCommand(info.name));
        }
        return specs;
    }();
    static std::vector<std::uint8_t> const kHasSaveFile = [&]() {
        std::vector<std::uint8_t> flags(kEnrolled.size(), 0U);
        for (std::size_t i = 0U; i < kEnrolled.size(); ++i) {
            CommandFuzzSpec const * spec = kEnrolledSpecs[i];
            if (spec == nullptr) {
                continue;
            }
            for (ParameterFieldDescriptor const & f: kEnrolled[i].parameter_schema.fields) {
                auto const it_b = spec->field_bindings.find(f.name);
                if (it_b != spec->field_bindings.end() &&
                    it_b->second.role == TestStochastic::FuzzFieldRole::ScratchFilePath &&
                    f.path_field_kind == PathFieldKind::SaveFilePath &&
                    !it_b->second.related_field.empty()) {
                    flags[i] = 1U;
                    break;
                }
            }
        }
        return flags;
    }();

    MethodFuzzSession session;
    std::mt19937_64 ws_rng(workspace_seed);
    std::vector<TestStochastic::HostedDataSlot> initial_slots;
    {
        commands::CommandGuard const seed_guard;
        auto clocks = TestStochastic::seedAllWorkspaceFamilies(
                *session.dm, ws_rng, session.next_payload_serial, initial_slots);
        session.primary_clock = std::move(clocks.primary_clock);
        session.secondary_clock = std::move(clocks.secondary_clock);

        (void) Entity::ensureTimeEntityIds(
                *session.dm, TimeKey("time"), TimeFrameIndex{0}, TimeFrameIndex{2});
        (void) Entity::ensureTimeEntityIds(
                *session.dm, TimeKey("fast_clk"), TimeFrameIndex{0}, TimeFrameIndex{3});

        if (auto const ana_keys = session.dm->getKeys<AnalogTimeSeries>(); !ana_keys.empty()) {
            TensorDesign::DesignSpec seed_spec;
            seed_spec.tensor_key = "seed_derived_td";
            seed_spec.output_time_key = "time";
            seed_spec.row_source = {
                    .kind = TensorDesign::RowSourceKind::TimeFrame,
                    .time_key = "time"};
            seed_spec.columns.push_back(TensorDesign::ColumnSpec{
                    .name = "ana_col",
                    .source_key = ana_keys.front()});
            (void) TensorDesign::populateDataManager(*session.dm, seed_spec);
        }

        if (EntityGroupManager * gm = session.dm->getEntityGroupManager()) {
            session.group_alpha = gm->createGroup("stream_alpha", "Alpha");
            session.group_beta = gm->createGroup("stream_beta", "Beta");
            for (EntityId const cid: session.dm->getAllContainerIds()) {
                for (EntityId const eid:
                     TestStochastic::collectOwnedDiscreteElements(*session.dm, cid)) {
                    if ((ws_rng() & 1ULL) != 0ULL) {
                        gm->addEntityToGroup(
                                ((ws_rng() & 1ULL) != 0ULL) ? session.group_alpha
                                                            : session.group_beta,
                                eid);
                    }
                }
            }
        }
    }

    captureIdentitySnapshotInto(*session.dm, session.current_snapshot);
    if (auto const errs = session.ledger.recordSnapshot(session.current_snapshot); !errs.empty()) {
        return makeStepFailure(0U, "SeedWorkspace", errs.front());
    }

    std::shared_ptr<DataManager> const dm_alias(session.dm.get(), [](DataManager *) {});
    TimeController time_controller;
    time_controller.setCurrentTime(TimeFrameIndex{6}, session.primary_clock);

    CommandContractGuard contract_guard(session.ledger, catalog, cmd_reg);
    commands::CommandContext cmd_ctx;
    cmd_ctx.data_manager = dm_alias;
    cmd_ctx.time_controller = &time_controller;
    cmd_ctx.observer = &contract_guard;

    TestStochastic::ScratchArtifactPool scratch_pool(
            "stream_" + std::to_string(workspace_seed & 0xFFFF'FFFFULL));
    TestStochastic::ContractFuzzSynthesisOptions synth_opts;
    synth_opts.negative_fault_probability = 0.15;
    synth_opts.allow_runtime_frame_variables = true;
    synth_opts.available_generators = &kGenerators;
    synth_opts.scratch_pool = &scratch_pool;

    FrozenCowViewPool cow_pool(8U);
    std::vector<std::unique_ptr<commands::ICommand>> undo_stack;
    std::uint64_t symbol_serial = 1ULL;
    IdentitySnapshot after_snapshot;
    ContractVerificationReport step_report;

    for (std::size_t step = 0U; step < actions.size(); ++step) {
        FuzzActionDescriptor const act = actions[step];
        // Seed strictly from act.param_seed (independent of step index) so shrinking by deleting
        // earlier irrelevant actions preserves downstream parameter draws.
        std::mt19937_64 step_rng(act.param_seed);

        switch (act.kind) {
            case FuzzActionKind::DataObjectMethod: {
                auto const & families = TestStochastic::kSeededWorkspaceFamilies;
                std::optional<DM_DataType> chosen_family;
                for (std::size_t off = 0U; off < families.size(); ++off) {
                    DM_DataType const cand = families[(act.selector + off) % families.size()];
                    if (isSeededFamilyIntact(*session.dm, cand)) {
                        chosen_family = cand;
                        break;
                    }
                }
                if (!chosen_family.has_value()) {
                    break;
                }

                MethodInvocationOutcome outcome;
                {
                    commands::CommandGuard const direct_guard;
                    outcome = dispatchSeededFamilyMethod(
                            session, *chosen_family, act.selector, step_rng);
                }
                captureIdentitySnapshotInto(*session.dm, after_snapshot);
                outcome.scope.operation_label =
                        std::string{outcome.type_name} + "::" + std::string{outcome.method_name};
                verifyContractTransitionInto(
                        outcome.effective_contract,
                        outcome.scope,
                        session.current_snapshot,
                        after_snapshot,
                        session.ledger,
                        step_report);
                if (!step_report.ok()) {
                    return step_report;
                }
                session.current_snapshot = after_snapshot;
                if (outcome.effective_contract != IdentityContract::IdentityInvariant) {
                    undo_stack.clear();
                    contract_guard.clearPendingUndos();
                }
                break;
            }

            case FuzzActionKind::RegisteredCommand: {
                if (kEnrolled.empty()) {
                    break;
                }
                std::size_t const cmd_idx = act.selector % kEnrolled.size();
                commands::CommandInfo const & info = kEnrolled[cmd_idx];
                CommandFuzzSpec const * fuzz_spec = kEnrolledSpecs[cmd_idx];
                if (fuzz_spec == nullptr) {
                    return makeStepFailure(step, info.name, "Missing CommandFuzzSpec");
                }

                std::int64_t const cur_f = std::clamp<std::int64_t>(
                        time_controller.currentTimeIndex().getValue(), 0, 31);
                cmd_ctx.runtime_variables["current_frame"] = std::to_string(cur_f);
                cmd_ctx.runtime_variables["mark_frame"] = std::to_string(
                        (cur_f > 0)
                                ? static_cast<std::int64_t>(
                                          step_rng() % static_cast<std::uint64_t>(cur_f + 1))
                                : 0);

                std::string raw_json;
                if (info.name == "RunTransformsV2Pipeline") {
                    raw_json = synthesizeRunTransformsPipelineCommandJson(
                            false, *session.dm, scratch_pool, step_rng, symbol_serial, 0.15);
                } else if (info.name == "RunTransformsV2PipelineAtTime") {
                    raw_json = synthesizeRunTransformsPipelineCommandJson(
                            true, *session.dm, scratch_pool, step_rng, symbol_serial, 0.15);
                } else if (info.name == "BuildTensorDesign") {
                    raw_json = synthesizeBuildTensorDesignCommandJson(
                            *session.dm, scratch_pool, step_rng, symbol_serial, 0.15);
                } else if (info.name == "PropagateUncertainty") {
                    raw_json = synthesizePropagateUncertaintyCommandJson(
                            *session.dm, step_rng, symbol_serial, 0.15);
                } else if (info.name == "ForEachKey") {
                    raw_json = synthesizeForEachKeyCommandJson(
                            *session.dm, scratch_pool, step_rng, symbol_serial, 0.15);
                } else {
                    synth_opts.field_bindings = &fuzz_spec->field_bindings;
                    raw_json = TestStochastic::SchemaParamSynthesizer::synthesizeContractFuzz(
                                       info.parameter_schema,
                                       *session.dm,
                                       step_rng,
                                       symbol_serial,
                                       synth_opts)
                                       .params_json;
                }

                auto parsed = rfl::json::read<rfl::Generic>(raw_json);
                if (!parsed) {
                    return makeStepFailure(
                            step, info.name, "Synthesized invalid command JSON: " + raw_json);
                }

                commands::CommandSequenceDescriptor seq;
                seq.commands.push_back(commands::CommandDescriptor{
                        .command_name = info.name,
                        .parameters = std::move(parsed.value())});
                auto seq_res = commands::executeSequence(seq, cmd_ctx, /*stop_on_error=*/true);
                bool const failed_to_instantiate =
                        (seq_res.result.success && seq_res.executed_commands.empty()) ||
                        (!seq_res.result.success &&
                         seq_res.result.error_message.starts_with("Unknown command '"));
                if (failed_to_instantiate) {
                    return makeStepFailure(
                            step,
                            info.name,
                            "executeSequence failed to instantiate '" + info.name +
                                    "' from raw JSON: " + raw_json + " (" +
                                    seq_res.result.error_message + ")");
                }
                if (!contract_guard.ok()) {
                    return makeStepFailure(step, info.name, contract_guard.formatViolations());
                }

                if (auto const * guard_after = contract_guard.lastAfterSnapshot()) {
                    session.current_snapshot = *guard_after;
                } else {
                    captureIdentitySnapshotInto(*session.dm, session.current_snapshot);
                }

                if (kHasSaveFile[cmd_idx] != 0U && seq_res.result.success &&
                    !seq_res.executed_commands.empty()) {
                    recordSavedScratchArtifactIfApplicable(
                            info, *fuzz_spec, *seq_res.executed_commands.front(), *session.dm, scratch_pool);
                }

                if (seq_res.result.success && info.name == "BuildTensorDesign" &&
                    !seq_res.result.affected_keys.empty()) {
                    EntityId const td_cid =
                            session.dm->resolveDataKey(seq_res.result.affected_keys.front());
                    if (td_cid.isValid()) {
                        auto const meta = verifyTensorDesignMetamorphicLineage(
                                *session.dm, td_cid, step_rng, 3U);
                        if (!meta.ok) {
                            return makeStepFailure(step, info.name, meta.formatReport());
                        }
                    }
                }

                if (seq_res.result.success && !seq_res.executed_commands.empty()) {
                    auto executed = std::move(seq_res.executed_commands.front());
                    if (executed->isUndoable()) {
                        undo_stack.push_back(std::move(executed));
                    } else if (fuzz_spec->contract_spec.kind ==
                               CommandContractKind::CompositeMetaCommand) {
                        if (!seq_res.result.affected_keys.empty()) {
                            undo_stack.clear();
                            contract_guard.clearPendingUndos();
                        }
                    } else if (fuzz_spec->contract_spec.scope_kind != ContractScopeKind::ReadOnly) {
                        undo_stack.clear();
                        contract_guard.clearPendingUndos();
                    }
                } else if (!seq_res.result.success &&
                           fuzz_spec->contract_spec.kind ==
                                   CommandContractKind::CompositeMetaCommand) {
                    undo_stack.clear();
                    contract_guard.clearPendingUndos();
                }
                break;
            }

            case FuzzActionKind::PinCowView: {
                auto const live_entries = TestStochastic::collectLiveContainers(*session.dm);
                std::vector<std::string> key_storage;
                std::vector<TestStochastic::HostedDataSlot> cow_slots;
                key_storage.reserve(live_entries.size());
                cow_slots.reserve(live_entries.size());
                for (auto const & entry: live_entries) {
                    if (entry.data_type == DM_DataType::Media ||
                        entry.data_type == DM_DataType::Unknown) {
                        continue;
                    }
                    if (entry.data_type == DM_DataType::Tensor) {
                        auto const t = session.dm->getData<TensorData>(entry.container_id);
                        if (t == nullptr || t->ndim() != 2U) {
                            continue;
                        }
                    } else if (entry.data_type == DM_DataType::DigitalEvent) {
                        auto const ev =
                                session.dm->getData<DigitalEventSeries>(entry.container_id);
                        if (ev == nullptr || ev->storesRelativeTimes() || ev->isView() ||
                            ev->isLazy()) {
                            continue;
                        }
                    }
                    key_storage.push_back(entry.key);
                }
                for (std::string const & k: key_storage) {
                    cow_slots.push_back(TestStochastic::HostedDataSlot{
                            .key = k,
                            .data_type = session.dm->getType(k)});
                }
                if (!cow_slots.empty()) {
                    (void) cow_pool.pinRandomViewFromSession(session, cow_slots, step, step_rng);
                }
                break;
            }

            case FuzzActionKind::PopLifoUndo: {
                if (undo_stack.empty()) {
                    break;
                }
                auto top = std::move(undo_stack.back());
                std::string const undone_name = top->commandName();
                undo_stack.pop_back();
                auto const undo_res = commands::undoCommand(*top, cmd_ctx);
                if (!undo_res.success || !contract_guard.ok()) {
                    return makeStepFailure(
                            step,
                            "Undo(" + undone_name + ")",
                            !contract_guard.ok() ? contract_guard.formatViolations()
                                                 : undo_res.error_message);
                }
                if (auto const * guard_after = contract_guard.lastAfterSnapshot()) {
                    session.current_snapshot = *guard_after;
                } else {
                    captureIdentitySnapshotInto(*session.dm, session.current_snapshot);
                }
                break;
            }

            case FuzzActionKind::TransformPipelineStep: {
                auto const live_entries = TestStochastic::collectLiveContainers(*session.dm);
                std::vector<TestStochastic::LiveContainerEntry> eligible;
                for (auto const & e: live_entries) {
                    if (e.data_type == DM_DataType::Media || e.data_type == DM_DataType::Unknown ||
                        e.data_type == DM_DataType::Time) {
                        continue;
                    }
                    if (e.data_type == DM_DataType::Tensor) {
                        auto const t = session.dm->getData<TensorData>(e.container_id);
                        if (t == nullptr || t->ndim() != 2U) {
                            continue;
                        }
                    }
                    eligible.push_back(e);
                }
                if (eligible.empty()) {
                    break;
                }

                auto const & src = eligible[act.selector % eligible.size()];
                auto synth = synthesizeTransformPipeline(
                        src.data_type, *session.dm, step_rng, symbol_serial, 2U);
                if (!synth.has_value()) {
                    break;
                }

                std::string const out_key = "stream_pipe_" + std::to_string(++symbol_serial);
                std::string const desc_json = rfl::json::write(synth->descriptor);
                auto inline_obj = rfl::json::read<rfl::Generic>(desc_json);
                if (!inline_obj) {
                    break;
                }

                std::string const cmd_json = rfl::json::write(commands::RunTransformsV2PipelineParams{
                        .input_key = src.key,
                        .output_key = out_key,
                        .pipeline_path = std::nullopt,
                        .inline_pipeline = std::move(inline_obj.value()),
                        .output_time_key = {}});
                auto parsed_cmd = rfl::json::read<rfl::Generic>(cmd_json);
                if (!parsed_cmd) {
                    break;
                }

                commands::CommandSequenceDescriptor seq;
                seq.commands.push_back(commands::CommandDescriptor{
                        .command_name = "RunTransformsV2Pipeline",
                        .parameters = std::move(parsed_cmd.value())});
                auto const seq_res = commands::executeSequence(seq, cmd_ctx, /*stop_on_error=*/true);
                if (!contract_guard.ok()) {
                    return makeStepFailure(
                            step, "TransformPipelineStep", contract_guard.formatViolations());
                }
                captureIdentitySnapshotInto(*session.dm, session.current_snapshot);

                if (seq_res.result.success) {
                    undo_stack.clear();
                    contract_guard.clearPendingUndos();
                    EntityId const out_cid = session.dm->resolveDataKey(out_key);
                    EntityRegistry const * reg = session.dm->getEntityRegistry();
                    bool const src_is_root =
                            reg != nullptr &&
                            !reg->findProducerOp(
                                        VersionedEntityId{.id = src.container_id, .version = 0U})
                                     .has_value();
                    bool const deterministic = std::ranges::none_of(
                            synth->step_names, [](std::string const & tname) {
                                return defaultTransformFuzzCatalog()
                                        .resolveRule(tname)
                                        .skip_metamorphic_replay;
                            });
                    if (out_cid.isValid() && src_is_root && deterministic) {
                        auto const meta = verifyPipelineMetamorphicLineage(
                                *session.dm, synth->pipeline, src.container_id, out_cid, step_rng, 4U);
                        if (!meta.ok) {
                            return makeStepFailure(
                                    step, "TransformPipelineStep(M1/M2)", meta.formatReport());
                        }
                    }
                }
                break;
            }
        }

        if (auto const cow_err = cow_pool.verifyAllPinnedViews(step); cow_err.has_value()) {
            return makeStepFailure(step, "LawA3_CowViewIsolation", *cow_err);
        }
    }

    auto const final_inv = Entity::validateEntityInvariants(*session.dm);
    if (!final_inv.ok()) {
        return makeStepFailure(actions.size(), "FinalEntityInvariants", final_inv.violations.front());
    }

    ContractVerificationReport ok_rep;
    ok_rep.operation_label = "executeFuzzActionStream";
    return ok_rep;
}

}// namespace Neuralyzer::Entity::OracleV2
