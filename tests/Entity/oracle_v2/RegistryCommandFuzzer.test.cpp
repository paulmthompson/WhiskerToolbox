/**
 * @file RegistryCommandFuzzer.test.cpp
 * @brief Phase S3 (Steps S3a–S3c) verification suite: Cohort 1+2+3 command ratchet (18/21),
 *        1,000-seed randomized RegistryCommandFuzzer (failure atomicity + Law A1 LIFO undo + zero /tmp leaks),
 *        Law A2 lazy TensorDesign rename immunity, Cohort 2 transitions, and Cohort 3 synthesis/persistence.
 */
#include "oracle_v2/RegistryCommandFuzzer.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "Commands/Core/CommandContext.hpp"
#include "Commands/Core/CommandRegistry.hpp"
#include "Commands/Core/VariableSubstitution.hpp"
#include "Commands/MutationGuard.hpp"
#include "Commands/register_core_commands.hpp"
#include "DataManager.hpp"
#include "DataManager/Entity/TimeEntityGroupQueries.hpp"
#include "DataSynthesizer/GeneratorRegistry.hpp"
#include "DataSynthesizer/register_datasynthesizer_commands.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Lines/Line_Data.hpp"
#include "Points/Point_Data.hpp"
#include "TensorDesign/TensorDesignBuilder.hpp"
#include "TensorDesign/TensorDesignSpec.hpp"
#include "Tensors/TensorData.hpp"
#include "Tensors/storage/LazyColumnTensorStorage.hpp"
#include "Tensors/storage/TensorStorageWrapper.hpp"
#include "TimeController/TimeController.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "stochastic/ScratchArtifactPool.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace {

[[nodiscard]] std::set<std::string> collectScratchTempDirs() {
    std::set<std::string> found;
    std::error_code ec;
    auto const tmp_root = std::filesystem::temp_directory_path(ec);
    if (ec || !std::filesystem::exists(tmp_root, ec)) {
        return found;
    }
    for (auto const & entry: std::filesystem::directory_iterator(tmp_root, ec)) {
        std::string const fname = entry.path().filename().string();
        if (fname.starts_with("wt_s3c_")) {
            found.insert(fname);
        }
    }
    return found;
}

}// namespace

TEST_CASE("ShadowOracle v2 [Step S3c] - Cohort 1+2+3 CommandRegistry enrollment ratchet (18/21) and schema metadata validation",
          "[entity][oracle_v2][step_s3a][step_s3b][step_s3c][ratchet]") {
    using Neuralyzer::Entity::IdentityContract;
    using Neuralyzer::Entity::OracleV2::defaultCommandFuzzCatalog;
    using Neuralyzer::Entity::OracleV2::discoverEnrolledCommands;
    using Neuralyzer::Entity::OracleV2::validateEnrolledCommandSpecs;
    using Neuralyzer::TestStochastic::FuzzFieldRole;

    commands::register_core_commands();
    Neuralyzer::DataSynthesizer::register_datasynthesizer_commands();
    CHECK(Neuralyzer::DataSynthesizer::GeneratorRegistry::instance().size() >= 20U);

    auto const & reg = commands::CommandRegistry::instance();
    auto const & catalog = defaultCommandFuzzCatalog();
    auto const enrolled = discoverEnrolledCommands(reg, catalog);

    // Phase S3 Cohort 3 monotonic ratchet: >= 18 enrolled commands (8 undoable)
    REQUIRE(enrolled.size() >= 18U);

    auto const spec_errors = validateEnrolledCommandSpecs(enrolled, catalog);
    if (!spec_errors.empty()) {
        UNSCOPED_INFO("First spec validation error: " << spec_errors.front());
    }
    REQUIRE(spec_errors.empty());

    std::set<std::string> enrolled_names;
    for (commands::CommandInfo const & info: enrolled) {
        enrolled_names.insert(info.name);
        for (ParameterFieldDescriptor const & field: info.parameter_schema.fields) {
            INFO("Checking non-empty tooltip on " << info.name << "." << field.name);
            CHECK_FALSE(field.tooltip.empty());
        }
    }

    for (char const * expected: {
                 "AddInterval",
                 "AdvanceFrame",
                 "ChangeImageSize",
                 "ClearLineDataAtTime",
                 "CopyByTimeRange",
                 "DeleteByEntityIds",
                 "DeleteData",
                 "FlipEventAtTime",
                 "LoadData",
                 "MoveByEntityIds",
                 "MoveByTimeRange",
                 "RenameData",
                 "RenameTimeFrame",
                 "SaveData",
                 "SetEventAtTime",
                 "SetTimeFrame",
                 "SynthesizeData",
                 "UpsampleTimeFrame"}) {
        INFO("Checking Cohort 1+2+3 command enrollment: " << expected);
        REQUIRE(enrolled_names.contains(expected));
        auto const info = reg.commandInfo(expected);
        REQUIRE(info.has_value());
        REQUIRE(catalog.findCommand(expected) != nullptr);
    }

    for (char const * undoable_expected: {
                 "DeleteByEntityIds",
                 "DeleteData",
                 "LoadData",
                 "MoveByEntityIds",
                 "MoveByTimeRange",
                 "RenameData",
                 "RenameTimeFrame",
                 "SetTimeFrame"}) {
        auto const info = reg.commandInfo(undoable_expected);
        REQUIRE(info.has_value());
        if (info.has_value()) {
            CHECK(info->supports_undo);
        }
    }

    // Spot-check sidecar CommandFuzzCatalog bindings & contracts (decoupled from ParameterSchema)
    auto const * move_spec = catalog.findCommand("MoveByEntityIds");
    REQUIRE(move_spec != nullptr);
    CHECK(move_spec->field_bindings.at("source_key").role == FuzzFieldRole::ExistingDataKey);
    CHECK(move_spec->field_bindings.at("source_key").allowed_data_types.size() == 4U);
    CHECK(move_spec->field_bindings.at("destination_key").related_field == "source_key");
    CHECK(move_spec->field_bindings.at("destination_key").cross_clock_flag_field ==
          "convert_clock");
    CHECK(move_spec->field_bindings.at("entity_ids").role == FuzzFieldRole::EntityIdList);
    CHECK(move_spec->field_bindings.at("group_id").role == FuzzFieldRole::EntityGroupId);

    auto const * add_iv_spec = catalog.findCommand("AddInterval");
    REQUIRE(add_iv_spec != nullptr);
    CHECK(add_iv_spec->contract_spec.contract == IdentityContract::CoalesceOrBranch);
    CHECK(add_iv_spec->contract_spec.contract_if_primary_missing == IdentityContract::PureMint);
    CHECK(add_iv_spec->field_bindings.at("start_frame").role == FuzzFieldRole::FrameIndex);
    CHECK(add_iv_spec->field_bindings.at("end_frame").related_field == "start_frame");

    auto const * load_spec = catalog.findCommand("LoadData");
    REQUIRE(load_spec != nullptr);
    CHECK(load_spec->contract_spec.contract == IdentityContract::PureMint);
    CHECK(load_spec->contract_spec.contract_if_primary_exists ==
          IdentityContract::DerivedTransformMapping);
    CHECK(load_spec->contract_spec.undo_contract == IdentityContract::MonotonicTombstone);
    CHECK(load_spec->contract_spec.undo_contract_if_primary_exists ==
          IdentityContract::DerivedTransformMapping);
    CHECK(load_spec->contract_spec.dynamic_data_type_field == "data_type");

    auto const * synth_spec = catalog.findCommand("SynthesizeData");
    REQUIRE(synth_spec != nullptr);
    CHECK(synth_spec->field_bindings.at("generator_name").role == FuzzFieldRole::GeneratorName);
    CHECK(synth_spec->field_bindings.at("parameters").role == FuzzFieldRole::DynamicSubParams);
    CHECK(synth_spec->contract_spec.companion_time_key_field == "time_key");
    CHECK(synth_spec->contract_spec.companion_time_mode_field == "time_frame_mode");
}

TEST_CASE("ShadowOracle v2 [Step S3c] - 1000-seed randomized RegistryCommandFuzzer across 18 Cohort 1+2+3 commands with zero /tmp leaks",
          "[entity][oracle_v2][step_s3a][step_s3b][step_s3c][fuzz]") {
    using Neuralyzer::Entity::OracleV2::CommandFuzzConfig;
    using Neuralyzer::Entity::OracleV2::runRegistryCommandFuzzer;

    commands::register_core_commands();
    Neuralyzer::DataSynthesizer::register_datasynthesizer_commands();

    auto const pre_tmp_dirs = collectScratchTempDirs();

    CommandFuzzConfig cfg;
    cfg.num_seeds = 1000U;
    cfg.steps_per_seed = 32U;
    cfg.negative_fault_probability = 0.18;
    cfg.mid_stream_undo_probability = 0.25;
    cfg.live_invariant_stride = 8U;
    cfg.drain_undo_at_seed_end = true;

    auto const report = runRegistryCommandFuzzer(cfg);
    if (!report.ok) {
        std::string trace_dump;
        for (std::string const & line: report.failing_seed_trace) {
            trace_dump += "  " + line + "\n";
        }
        UNSCOPED_INFO(
                "Failing seed=" << report.failing_seed << " step=" << report.failing_step << "\n"
                                << report.failure_report << "\nTrace:\n"
                                << trace_dump);
    }

    REQUIRE(report.ok);
    CHECK(report.seeds_completed == 1000U);
    CHECK(report.enrolled_command_count >= 18U);
    CHECK(report.succeeded_exec_count > 10000U);
    CHECK(report.failed_atomic_exec_count > 1200U);
    CHECK(report.undo_verifications_run > 2500U);
    CHECK(report.live_invariant_audits_run >= 1000U);

    // Zero /tmp scratch directory leaks after 1,000 seeds!
    auto const post_tmp_dirs = collectScratchTempDirs();
    for (std::string const & dir_name: post_tmp_dirs) {
        INFO("Leaked /tmp scratch directory: " << dir_name);
        CHECK(pre_tmp_dirs.contains(dir_name));
    }

    // Every enrolled Cohort 1+2+3 command must have exercised valid contract execution
    // and failure-atomic rejection (!result.success ==> Bucket 0)!
    for (char const * cmd_name: {
                 "AddInterval",
                 "AdvanceFrame",
                 "ChangeImageSize",
                 "ClearLineDataAtTime",
                 "CopyByTimeRange",
                 "DeleteByEntityIds",
                 "DeleteData",
                 "FlipEventAtTime",
                 "LoadData",
                 "MoveByEntityIds",
                 "MoveByTimeRange",
                 "RenameData",
                 "RenameTimeFrame",
                 "SaveData",
                 "SetEventAtTime",
                 "SetTimeFrame",
                 "SynthesizeData",
                 "UpsampleTimeFrame"}) {
        INFO("Checking 1000-seed execution & failure-atomicity coverage for " << cmd_name);
        CHECK(report.succeeded_by_command.contains(cmd_name));
        CHECK(report.failed_atomic_by_command.contains(cmd_name));
    }

    // All 8 undoable commands (Cohort 1 + MoveByTimeRange + LoadData) must have exercised Law A1 LIFO undo()!
    for (char const * undo_cmd: {
                 "DeleteByEntityIds",
                 "DeleteData",
                 "LoadData",
                 "MoveByEntityIds",
                 "MoveByTimeRange",
                 "RenameData",
                 "RenameTimeFrame",
                 "SetTimeFrame"}) {
        INFO("Checking 1000-seed Law A1 undo() coverage for " << undo_cmd);
        CHECK(report.undone_by_command.contains(undo_cmd));
    }
}

TEST_CASE("ShadowOracle v2 [Step S3a] - Law A2 RenameData/RenameTimeFrame commutativity, key history, & lazy TensorDesign immunity",
          "[entity][oracle_v2][step_s3a][law_a2]") {
    using Neuralyzer::Entity::IdentityContract;
    using Neuralyzer::Entity::OracleV2::captureIdentitySnapshot;
    using Neuralyzer::Entity::OracleV2::ContractTargetScope;
    using Neuralyzer::Entity::OracleV2::IdentitySnapshot;
    using Neuralyzer::Entity::OracleV2::resolveCommandContract;
    using Neuralyzer::Entity::OracleV2::TombstoneLedger;
    using Neuralyzer::Entity::OracleV2::verifyLiveContractTransition;

    commands::register_core_commands();
    auto const & cmd_reg = commands::CommandRegistry::instance();
    commands::CommandGuard const guard;

    auto dm = std::make_shared<DataManager>();
    dm->removeTime(TimeKey("time"));
    REQUIRE(dm->setTime(
            TimeKey("time"),
            std::make_shared<TimeFrame>(std::vector<int>{0, 10, 20, 30, 40, 50})));
    REQUIRE(dm->setTime(
            TimeKey("aux_clk"),
            std::make_shared<TimeFrame>(std::vector<int>{0, 5, 10, 15, 20, 25})));
    EntityId const time_eid_1 =
            Neuralyzer::Entity::ensureTimeEntityId(*dm, TimeKey("time"), TimeFrameIndex{1});
    REQUIRE(time_eid_1.isValid());

    auto analog = std::make_shared<AnalogTimeSeries>(
            std::vector<float>{10.0f, 20.0f, 30.0f, 40.0f, 50.0f, 60.0f},
            std::size_t{6U});
    dm->setData("ana_src", analog, TimeKey("time"));
    EntityId const ana_cid = dm->resolveDataKey("ana_src");
    REQUIRE(ana_cid.isValid());

    auto events = std::make_shared<DigitalEventSeries>(
            std::vector<TimeFrameIndex>{TimeFrameIndex{1}, TimeFrameIndex{3}, TimeFrameIndex{5}});
    dm->setData("ev_rows", events, TimeKey("time"));
    EntityId const ev_cid = dm->resolveDataKey("ev_rows");
    REQUIRE(ev_cid.isValid());

    // Build a genuine TensorDesign lazy-column TensorData referencing "ana_src" and "ev_rows"
    Neuralyzer::TensorDesign::TensorDesignSpec spec;
    spec.tensor_key = "designed_tensor";
    spec.output_time_key = "time";
    spec.row_source_key = "ev_rows";
    spec.row_type = Neuralyzer::TensorDesign::RowType::Timestamp;
    Neuralyzer::TensorBuilders::ColumnRecipe ana_col_recipe{};
    ana_col_recipe.column_name = "ana_at_event";
    ana_col_recipe.source_key = "ana_src";
    spec.columns.push_back(std::move(ana_col_recipe));
    REQUIRE(Neuralyzer::TensorDesign::populateDataManager(*dm, spec));

    EntityId const tensor_cid = dm->resolveDataKey("designed_tensor");
    REQUIRE(tensor_cid.isValid());
    auto tensor_before = dm->getData<TensorData>("designed_tensor");
    REQUIRE(tensor_before != nullptr);
    std::vector<float> const baseline_col = tensor_before->getColumn("ana_at_event");
    REQUIRE(baseline_col == std::vector<float>{20.0f, 40.0f, 60.0f});

    commands::CommandContext ctx;
    ctx.data_manager = dm;
    TombstoneLedger ledger;
    IdentitySnapshot s_before = captureIdentitySnapshot(*dm);

    struct ExecutedStep {
        std::unique_ptr<commands::ICommand> cmd;
        IdentityContract undo_contract;
        ContractTargetScope undo_scope;
    };
    std::vector<ExecutedStep> undo_stack;

    auto dispatch_and_verify = [&](std::string const & cmd_name,
                                   std::string const & json,
                                   bool expect_success) {
        auto const info = cmd_reg.commandInfo(cmd_name);
        REQUIRE(info.has_value());
        auto cmd = cmd_reg.create(cmd_name, json);
        REQUIRE(cmd != nullptr);
        auto resolved = resolveCommandContract(*info, json, s_before);

        commands::CommandResult const res = cmd->execute(ctx);
        CHECK(res.success == expect_success);

        IdentitySnapshot s_after = captureIdentitySnapshot(*dm);
        auto const rep = expect_success
                                 ? verifyLiveContractTransition(
                                           *dm,
                                           resolved.exec_contract,
                                           resolved.exec_scope,
                                           s_before,
                                           s_after,
                                           ledger)
                                 : verifyLiveContractTransition(
                                           *dm,
                                           IdentityContract::IdentityInvariant,
                                           ContractTargetScope::readOnly("CollisionRejected"),
                                           s_before,
                                           s_after,
                                           ledger);
        INFO(rep.formatReport());
        REQUIRE(rep.ok());
        s_before = std::move(s_after);

        if (res.success) {
            undo_stack.push_back(ExecutedStep{
                    .cmd = std::move(cmd),
                    .undo_contract = resolved.undo_contract,
                    .undo_scope = std::move(resolved.undo_scope)});
        }
    };

    // 1. Collision rejections must be 100% failure-atomic (S_after == S_before)
    dispatch_and_verify(
            "RenameData",
            R"({"old_key":"ana_src","new_key":"ev_rows"})",
            /*expect_success=*/false);
    dispatch_and_verify(
            "RenameTimeFrame",
            R"({"old_time_key":"time","new_time_key":"aux_clk"})",
            /*expect_success=*/false);

    // 2. Chain renames across upstream AnalogTimeSeries, row-source DigitalEventSeries, lazy TensorData, and TimeFrame clock
    dispatch_and_verify(
            "RenameData",
            R"({"old_key":"ana_src","new_key":"ana_renamed_1"})",
            /*expect_success=*/true);
    dispatch_and_verify(
            "RenameData",
            R"({"old_key":"ana_renamed_1","new_key":"ana_renamed_2"})",
            /*expect_success=*/true);
    dispatch_and_verify(
            "RenameData",
            R"({"old_key":"ev_rows","new_key":"ev_rows_renamed"})",
            /*expect_success=*/true);
    dispatch_and_verify(
            "RenameData",
            R"({"old_key":"designed_tensor","new_key":"tensor_renamed"})",
            /*expect_success=*/true);
    dispatch_and_verify(
            "RenameTimeFrame",
            R"({"old_time_key":"time","new_time_key":"master_clk"})",
            /*expect_success=*/true);

    EntityRegistry const * reg = dm->getEntityRegistry();
    REQUIRE(reg != nullptr);
    CHECK_FALSE(dm->resolveDataKey("ana_src").isValid());
    CHECK(dm->resolveDataKey("ana_renamed_2") == ana_cid);
    CHECK(dm->resolveDataKey("ev_rows_renamed") == ev_cid);
    CHECK(dm->resolveDataKey("tensor_renamed") == tensor_cid);
    CHECK(reg->historicalContainersForKey("ana_src") == std::vector<EntityId>{ana_cid});
    CHECK(reg->historicalContainersForKey("ana_renamed_1") == std::vector<EntityId>{ana_cid});

    auto tensor_after = dm->getData<TensorData>("tensor_renamed");
    REQUIRE(tensor_after != nullptr);
    auto * lazy_storage =
            tensor_after->storage().getMutableAsChecked<LazyColumnTensorStorage>(
                    TensorStorageType::Lazy);
    REQUIRE(lazy_storage != nullptr);
    lazy_storage->invalidateAll();
    CHECK(tensor_after->getColumn("ana_at_event") == baseline_col);

    // Revise the renamed AnalogTimeSeries in place (Mode 2) and verify ContainerEntity-bound
    // invalidation relay refreshes the lazy column cache!
    auto revised_analog = std::make_shared<AnalogTimeSeries>(
            std::vector<float>{100.0f, 200.0f, 300.0f, 400.0f, 500.0f, 600.0f},
            std::size_t{6U});
    auto const rev_res = dm->writeData(
            "ana_renamed_2",
            revised_analog,
            TimeKey("master_clk"),
            ContainerWriteOptions{
                    .mode = ContainerWriteMode::InPlaceRevision,
                    .allow_destructive_manual_overwrite = true});
    REQUIRE(rev_res.ok());
    CHECK(rev_res.container_id == ana_cid);
    CHECK(tensor_after->getColumn("ana_at_event") == std::vector<float>{200.0f, 400.0f, 600.0f});

    s_before = captureIdentitySnapshot(*dm);
    while (!undo_stack.empty()) {
        ExecutedStep top = std::move(undo_stack.back());
        undo_stack.pop_back();
        REQUIRE(top.cmd->undo(ctx).success);
        IdentitySnapshot s_after = captureIdentitySnapshot(*dm);
        auto const rep = verifyLiveContractTransition(
                *dm, top.undo_contract, top.undo_scope, s_before, s_after, ledger);
        INFO(rep.formatReport());
        REQUIRE(rep.ok());
        s_before = std::move(s_after);
    }

    CHECK(dm->resolveDataKey("ana_src") == ana_cid);
    CHECK(dm->resolveDataKey("ev_rows") == ev_cid);
    CHECK(dm->resolveDataKey("designed_tensor") == tensor_cid);
    CHECK(dm->hasTime(TimeKey("time")));
}

TEST_CASE("ShadowOracle v2 [Step S3b] - Cohort 2 template variables, interval split/coalesce, self-copy, clock overwrite, & MoveByTimeRange collision undo",
          "[entity][oracle_v2][step_s3b][cohort2]") {
    using Neuralyzer::Entity::IdentityContract;
    using Neuralyzer::Entity::OracleV2::captureIdentitySnapshot;
    using Neuralyzer::Entity::OracleV2::ContractTargetScope;
    using Neuralyzer::Entity::OracleV2::IdentitySnapshot;
    using Neuralyzer::Entity::OracleV2::resolveCommandContract;
    using Neuralyzer::Entity::OracleV2::TombstoneLedger;
    using Neuralyzer::Entity::OracleV2::verifyLiveContractTransition;

    commands::register_core_commands();
    auto const & cmd_reg = commands::CommandRegistry::instance();
    commands::CommandGuard const guard;

    auto dm = std::make_shared<DataManager>();
    auto base_tf = std::make_shared<TimeFrame>(
            std::vector<int>{0, 10, 20, 30, 40, 50, 60, 70, 80, 90, 100});
    REQUIRE(dm->setTime(TimeKey("time"), base_tf, /*overwrite=*/true));

    auto lines = std::make_shared<LineData>();
    lines->addAtTime(TimeFrameIndex{3}, Line2D({1.0f, 2.0f}, {3.0f, 4.0f}), NotifyObservers::No);
    lines->addAtTime(TimeFrameIndex{5}, Line2D({5.0f, 6.0f}, {7.0f, 8.0f}), NotifyObservers::No);
    dm->setData("lines_a", lines, TimeKey("time"));

    auto ev_src = std::make_shared<DigitalEventSeries>(
            std::vector<TimeFrameIndex>{TimeFrameIndex{2}, TimeFrameIndex{4}, TimeFrameIndex{6}});
    auto ev_dst = std::make_shared<DigitalEventSeries>(
            std::vector<TimeFrameIndex>{TimeFrameIndex{4}});
    dm->setData("ev_src", ev_src, TimeKey("time"));
    dm->setData("ev_dst", ev_dst, TimeKey("time"));

    auto iv_ovl = DigitalIntervalSeries::createOverlapping(
            std::vector<TimeFrameInterval>{
                    TimeFrameInterval{TimeFrameIndex{1}, TimeFrameIndex{7}},
                    TimeFrameInterval{TimeFrameIndex{3}, TimeFrameIndex{9}}},
            base_tf);
    dm->setData("iv_ovl", iv_ovl, TimeKey("time"));

    TimeController tc;
    tc.setCurrentTime(TimeFrameIndex{2}, base_tf);

    commands::CommandContext ctx;
    ctx.data_manager = dm;
    ctx.time_controller = &tc;

    TombstoneLedger ledger;
    IdentitySnapshot s_before = captureIdentitySnapshot(*dm);

    struct Cohort2StepSpec {
        std::string cmd_name;
        std::string raw_json;
        bool expect_success = true;
        IdentityContract expected_contract_when_ok = IdentityContract::IdentityInvariant;
    };

    auto run_step = [&](Cohort2StepSpec const & spec)
            -> std::unique_ptr<commands::ICommand> {
        ctx.runtime_variables["current_frame"] =
                std::to_string(tc.currentTimeIndex().getValue());
        auto const info = cmd_reg.commandInfo(spec.cmd_name);
        REQUIRE(info.has_value());

        std::string const json = commands::normalizeJsonNumbers(
                commands::substituteVariables(spec.raw_json, ctx.runtime_variables));
        auto cmd = cmd_reg.create(spec.cmd_name, json);
        REQUIRE(cmd != nullptr);

        auto const resolved = resolveCommandContract(*info, json, s_before);
        if (spec.expect_success) {
            CHECK(resolved.exec_contract == spec.expected_contract_when_ok);
        }

        commands::CommandResult const res = cmd->execute(ctx);
        INFO("Command " << spec.cmd_name << "(" << json << ") error=" << res.error_message);
        REQUIRE(res.success == spec.expect_success);

        IdentitySnapshot s_after = captureIdentitySnapshot(*dm);
        auto const rep = spec.expect_success
                                 ? verifyLiveContractTransition(
                                           *dm,
                                           resolved.exec_contract,
                                           resolved.exec_scope,
                                           s_before,
                                           s_after,
                                           ledger)
                                 : verifyLiveContractTransition(
                                           *dm,
                                           IdentityContract::IdentityInvariant,
                                           ContractTargetScope::readOnly("ExpectedFailure"),
                                           s_before,
                                           s_after,
                                           ledger);
        INFO(rep.formatReport());
        REQUIRE(rep.ok());
        s_before = std::move(s_after);
        return cmd;
    };

    // 0. RenameTimeFrame("time" -> "master_clk") so AddInterval create_if_missing exercises non-"time" clock fallback!
    (void) run_step({.cmd_name = "RenameTimeFrame",
                     .raw_json = R"({"old_time_key":"time","new_time_key":"master_clk"})",
                     .expect_success = true,
                     .expected_contract_when_ok = IdentityContract::IdentityInvariant});

    // 1. AdvanceFrame moves TimeController from 2 -> 8 (Bucket 0), empowering ${mark_frame}..${current_frame}
    ctx.runtime_variables["mark_frame"] = "2";
    (void) run_step({.cmd_name = "AdvanceFrame",
                     .raw_json = R"({"delta":6})",
                     .expect_success = true,
                     .expected_contract_when_ok = IdentityContract::IdentityInvariant});
    CHECK(tc.currentTimeIndex() == TimeFrameIndex{8});

    // 2. AddInterval with create_if_missing=true on missing key (when "time" does not exist!) -> PureMint [2, 8]
    (void) run_step({.cmd_name = "AddInterval",
                     .raw_json = R"({"interval_key":"iv_dis","start_frame":"${mark_frame}","end_frame":"${current_frame}","create_if_missing":true})",
                     .expect_success = true,
                     .expected_contract_when_ok = IdentityContract::PureMint});
    auto iv_dis = dm->getData<DigitalIntervalSeries>("iv_dis");
    REQUIRE(iv_dis != nullptr);
    CHECK(iv_dis->size() == 1U);

    // Failure-atomicity checks on AddInterval: inverted range and incompatible existing key ("lines_a")
    (void) run_step({.cmd_name = "AddInterval",
                     .raw_json = R"({"interval_key":"iv_never_created","start_frame":9,"end_frame":3,"create_if_missing":true})",
                     .expect_success = false});
    CHECK_FALSE(dm->hasData("iv_never_created"));
    (void) run_step({.cmd_name = "AddInterval",
                     .raw_json = R"({"interval_key":"lines_a","start_frame":1,"end_frame":4,"create_if_missing":true})",
                     .expect_success = false});

    // 3. SetEventAtTime(t=5, false) splits [2, 8] -> [2, 4] and [6, 8] (CoalesceOrBranch);
    //    FlipEventAtTime(t=5) coalesces [2, 4] + [5, 5] + [6, 8] -> [2, 8] (CoalesceOrBranch).
    (void) run_step({.cmd_name = "SetEventAtTime",
                     .raw_json = R"({"data_key":"iv_dis","time":5,"event":false})",
                     .expect_success = true,
                     .expected_contract_when_ok = IdentityContract::CoalesceOrBranch});
    CHECK(iv_dis->size() == 2U);
    (void) run_step({.cmd_name = "FlipEventAtTime",
                     .raw_json = R"({"data_key":"iv_dis","time":5})",
                     .expect_success = true,
                     .expected_contract_when_ok = IdentityContract::CoalesceOrBranch});
    CHECK(iv_dis->size() == 1U);

    // Overlapping DigitalIntervalSeries must reject SetEventAtTime & FlipEventAtTime failure-atomically!
    (void) run_step({.cmd_name = "SetEventAtTime",
                     .raw_json = R"({"data_key":"iv_ovl","time":4,"event":false})",
                     .expect_success = false});
    (void) run_step({.cmd_name = "FlipEventAtTime",
                     .raw_json = R"({"data_key":"iv_ovl","time":4})",
                     .expect_success = false});

    // 4. CopyByTimeRange self-copy (source_key == destination_key) + ClearLineDataAtTime + ChangeImageSize
    (void) run_step({.cmd_name = "CopyByTimeRange",
                     .raw_json = R"({"source_key":"lines_a","destination_key":"lines_a","start_frame":0,"end_frame":10})",
                     .expect_success = true,
                     .expected_contract_when_ok = IdentityContract::PureMint});
    CHECK(lines->getTotalEntryCount() == 4U);
    (void) run_step({.cmd_name = "ChangeImageSize",
                     .raw_json = R"({"data_key":"lines_a","width":64,"height":64,"original_width":32,"original_height":32})",
                     .expect_success = true,
                     .expected_contract_when_ok = IdentityContract::InPlaceValueMutation});
    (void) run_step({.cmd_name = "ClearLineDataAtTime",
                     .raw_json = R"({"data_key":"lines_a","time":3})",
                     .expect_success = true,
                     .expected_contract_when_ok = IdentityContract::MonotonicTombstone});
    CHECK(lines->getTotalEntryCount() == 2U);

    // 5. UpsampleTimeFrame: new clock -> PureMint; overwrite=false collision -> atomic fail; overwrite=true -> InPlaceValueMutation
    (void) run_step({.cmd_name = "UpsampleTimeFrame",
                     .raw_json = R"({"source_time_key":"master_clk","output_time_key":"up_clk","upsampling_factor":2,"overwrite":false})",
                     .expect_success = true,
                     .expected_contract_when_ok = IdentityContract::PureMint});
    EntityId const up_clk_id = dm->resolveTimeKey(TimeKey("up_clk"));
    REQUIRE(up_clk_id.isValid());
    (void) run_step({.cmd_name = "UpsampleTimeFrame",
                     .raw_json = R"({"source_time_key":"master_clk","output_time_key":"up_clk","upsampling_factor":3,"overwrite":false})",
                     .expect_success = false});
    (void) run_step({.cmd_name = "UpsampleTimeFrame",
                     .raw_json = R"({"source_time_key":"master_clk","output_time_key":"up_clk","upsampling_factor":3,"overwrite":true})",
                     .expect_success = true,
                     .expected_contract_when_ok = IdentityContract::InPlaceValueMutation});
    CHECK(dm->resolveTimeKey(TimeKey("up_clk")) == up_clk_id);

    // 6. MoveByTimeRange with DigitalEventSeries timestamp collision at t=4 + RenameData + Law A1 undo()
    EntityId const ev_dst_pre_t4 = ev_dst->getStoredEntityId(0);
    auto move_cmd = run_step({.cmd_name = "MoveByTimeRange",
                              .raw_json = R"({"source_key":"ev_src","destination_key":"ev_dst","start_frame":0,"end_frame":10})",
                              .expect_success = true,
                              .expected_contract_when_ok = IdentityContract::PartitionTransfer});
    // t=2 and t=6 moved to ev_dst; colliding t=4 stayed in ev_src!
    CHECK(ev_src->size() == 1U);
    CHECK(ev_dst->size() == 3U);

    (void) run_step({.cmd_name = "RenameData",
                     .raw_json = R"({"old_key":"ev_src","new_key":"ev_src_renamed"})",
                     .expect_success = true,
                     .expected_contract_when_ok = IdentityContract::IdentityInvariant});

    // Undo MoveByTimeRange across renamed source container: must restore t=2 & t=6 back to ev_src_renamed
    // without touching ev_dst's original t=4 event!
    REQUIRE(move_cmd->undo(ctx).success);
    IdentitySnapshot s_after_undo = captureIdentitySnapshot(*dm);
    auto const undo_rep = verifyLiveContractTransition(
            *dm,
            IdentityContract::PartitionTransfer,
            ContractTargetScope::forTransfer("ev_dst", "ev_src_renamed", "Undo(MoveByTimeRange)"),
            s_before,
            s_after_undo,
            ledger);
    INFO(undo_rep.formatReport());
    REQUIRE(undo_rep.ok());
    CHECK(ev_src->size() == 3U);
    REQUIRE(ev_dst->size() == 1U);
    CHECK(ev_dst->getStoredEntityId(0) == ev_dst_pre_t4);
}

TEST_CASE("ShadowOracle v2 [Step S3c] - SynthesizeData companion clocks, SaveData -> LoadData round-trips, Mode 3 overwrite undo, & RAII /tmp cleanup",
          "[entity][oracle_v2][step_s3c][cohort3]") {
    using Neuralyzer::Entity::IdentityContract;
    using Neuralyzer::Entity::OracleV2::captureIdentitySnapshot;
    using Neuralyzer::Entity::OracleV2::ContractTargetScope;
    using Neuralyzer::Entity::OracleV2::IdentitySnapshot;
    using Neuralyzer::Entity::OracleV2::resolveCommandContract;
    using Neuralyzer::Entity::OracleV2::TombstoneLedger;
    using Neuralyzer::Entity::OracleV2::verifyLiveContractTransition;
    using Neuralyzer::TestStochastic::ScratchArtifactPool;

    commands::register_core_commands();
    Neuralyzer::DataSynthesizer::register_datasynthesizer_commands();
    auto const & cmd_reg = commands::CommandRegistry::instance();
    commands::CommandGuard const guard;

    std::filesystem::path pool_dir_copy;
    {
        ScratchArtifactPool pool("unit_s3c");
        pool_dir_copy = pool.rootDir();
        REQUIRE(std::filesystem::exists(pool_dir_copy));

        auto dm = std::make_shared<DataManager>();
        auto base_tf = std::make_shared<TimeFrame>(
                std::vector<int>{0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15,
                                 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31});
        REQUIRE(dm->setTime(TimeKey("time"), base_tf, /*overwrite=*/true));

        commands::CommandContext ctx;
        ctx.data_manager = dm;

        TombstoneLedger ledger;
        IdentitySnapshot s_before = captureIdentitySnapshot(*dm);

        struct Cohort3StepSpec {
            std::string cmd_name;
            std::string json;
            bool expect_success = true;
            IdentityContract expected_contract = IdentityContract::IdentityInvariant;
        };

        auto run_step = [&](Cohort3StepSpec const & spec) -> std::unique_ptr<commands::ICommand> {
            auto const info = cmd_reg.commandInfo(spec.cmd_name);
            REQUIRE(info.has_value());
            auto cmd = cmd_reg.create(spec.cmd_name, spec.json);
            REQUIRE(cmd != nullptr);

            auto const resolved = resolveCommandContract(*info, spec.json, s_before);
            if (spec.expect_success) {
                CHECK(resolved.exec_contract == spec.expected_contract);
            }

            commands::CommandResult const res = cmd->execute(ctx);
            INFO("Command " << spec.cmd_name << "(" << spec.json << ") error=" << res.error_message);
            REQUIRE(res.success == spec.expect_success);

            IdentitySnapshot s_after = captureIdentitySnapshot(*dm);
            auto const rep = spec.expect_success
                                     ? verifyLiveContractTransition(
                                               *dm,
                                               resolved.exec_contract,
                                               resolved.exec_scope,
                                               s_before,
                                               s_after,
                                               ledger)
                                     : verifyLiveContractTransition(
                                               *dm,
                                               IdentityContract::IdentityInvariant,
                                               ContractTargetScope::readOnly("ExpectedFailure"),
                                               s_before,
                                               s_after,
                                               ledger);
            INFO(rep.formatReport());
            REQUIRE(rep.ok());
            s_before = std::move(s_after);
            return cmd;
        };

        // 1. SynthesizeData: SineWave with create_new companion TimeFrame -> PureMint;
        //    colliding create_new on "sine_clk" -> failure-atomic IdentityInvariant.
        (void) run_step({.cmd_name = "SynthesizeData",
                         .json = R"({"output_key":"sine_rate","generator_name":"SineWave","output_type":"AnalogTimeSeries","parameters":{"num_samples":16,"amplitude":1.0,"num_cycles":2.0,"dc_offset":1.5},"time_key":"sine_clk","time_frame_mode":"create_new"})",
                         .expect_success = true,
                         .expected_contract = IdentityContract::PureMint});
        REQUIRE(dm->hasTime(TimeKey("sine_clk")));

        (void) run_step({.cmd_name = "SynthesizeData",
                         .json = R"({"output_key":"should_not_exist","generator_name":"SineWave","output_type":"AnalogTimeSeries","parameters":{"num_samples":16},"time_key":"sine_clk","time_frame_mode":"create_new"})",
                         .expect_success = false});
        CHECK_FALSE(dm->hasData("should_not_exist"));

        // 2. SynthesizeData: MovingPoint TaggedUnion Brownian motion on existing "time" clock -> PureMint
        (void) run_step({.cmd_name = "SynthesizeData",
                         .json = R"({"output_key":"synth_pts","generator_name":"MovingPoint","output_type":"PointData","parameters":{"start_x":10.0,"start_y":20.0,"num_frames":8,"motion":{"model":"BrownianMotionParams","diffusion":1.5,"seed":7}},"time_key":"time","time_frame_mode":"use_existing"})",
                         .expect_success = true,
                         .expected_contract = IdentityContract::PureMint});
        auto synth_pts = dm->getData<PointData>("synth_pts");
        REQUIRE(synth_pts != nullptr);
        CHECK(synth_pts->getTotalEntryCount() == 8U);

        // 3. SaveData exports "synth_pts" to scratch CSV (Bucket 0 IdentityInvariant) + backup_existing overwrite
        std::string const csv_path = (pool.rootDir() / "synth_pts_export.csv").string();
        (void) run_step({.cmd_name = "SaveData",
                         .json = std::string{R"({"data_key":"synth_pts","format":"csv","path":")"} +
                                 csv_path +
                                 R"(","format_options":{"delimiter":",","has_header":false},"backup_existing":true})",
                         .expect_success = true,
                         .expected_contract = IdentityContract::IdentityInvariant});
        REQUIRE(std::filesystem::exists(csv_path));

        // 4. LoadData onto a fresh key ("loaded_fresh") -> PureMint, then undo() -> MonotonicTombstone
        auto load_fresh_cmd = run_step({.cmd_name = "LoadData",
                                        .json = std::string{R"({"data_key":"loaded_fresh","data_type":"PointData","filepath":")"} +
                                                csv_path +
                                                R"(","format":"csv","format_options":{"delimiter":","},"time_key":"time"})",
                                        .expect_success = true,
                                        .expected_contract = IdentityContract::PureMint});
        REQUIRE(dm->getData<PointData>("loaded_fresh") != nullptr);
        CHECK(dm->getData<PointData>("loaded_fresh")->getTotalEntryCount() == 8U);

        REQUIRE(load_fresh_cmd->undo(ctx).success);
        {
            IdentitySnapshot s_after_undo = captureIdentitySnapshot(*dm);
            ContractTargetScope undo_scope =
                    ContractTargetScope::forTarget("loaded_fresh", "Undo(LoadData fresh)");
            undo_scope.allow_primary_container_removal = true;
            auto const rep = verifyLiveContractTransition(
                    *dm,
                    IdentityContract::MonotonicTombstone,
                    undo_scope,
                    s_before,
                    s_after_undo,
                    ledger);
            INFO(rep.formatReport());
            REQUIRE(rep.ok());
            s_before = std::move(s_after_undo);
        }
        CHECK_FALSE(dm->hasData("loaded_fresh"));

        // 5. LoadData overwriting an existing container ("sine_rate" AnalogTimeSeries overwritten by 3-point seed CSV!)
        //    -> DerivedTransformMapping (Mode 3 WholesaleReplacement), and undo() restores "sine_rate" AnalogTimeSeries!
        std::string const seed_pts_csv = pool.artifacts()[0].filepath;
        auto load_overwrite_cmd = run_step({.cmd_name = "LoadData",
                                            .json = std::string{R"({"data_key":"sine_rate","data_type":"PointData","filepath":")"} +
                                                    seed_pts_csv +
                                                    R"(","format":"csv","format_options":{"delimiter":","},"time_key":"time"})",
                                            .expect_success = true,
                                            .expected_contract = IdentityContract::DerivedTransformMapping});
        CHECK(dm->getType("sine_rate") == DM_DataType::Points);

        REQUIRE(load_overwrite_cmd->undo(ctx).success);
        {
            IdentitySnapshot s_after_undo = captureIdentitySnapshot(*dm);
            auto const rep = verifyLiveContractTransition(
                    *dm,
                    IdentityContract::DerivedTransformMapping,
                    ContractTargetScope::forTarget("sine_rate", "Undo(LoadData overwrite)"),
                    s_before,
                    s_after_undo,
                    ledger);
            INFO(rep.formatReport());
            REQUIRE(rep.ok());
            s_before = std::move(s_after_undo);
        }
        CHECK(dm->getType("sine_rate") == DM_DataType::Analog);
        REQUIRE(dm->getData<AnalogTimeSeries>("sine_rate") != nullptr);
        CHECK(dm->getData<AnalogTimeSeries>("sine_rate")->getNumSamples() == 16U);

        // 6. LoadData loading a TimeFrame ("loaded_clk") -> PureMint on SingleClock, and undo() -> MonotonicTombstone
        std::string const seed_clk_bin = pool.artifacts()[1].filepath;
        auto load_clk_cmd = run_step({.cmd_name = "LoadData",
                                      .json = std::string{R"({"data_key":"loaded_clk","data_type":"TimeFrame","filepath":")"} +
                                              seed_clk_bin +
                                              R"(","format":"uint16_length","overwrite":false})",
                                      .expect_success = true,
                                      .expected_contract = IdentityContract::PureMint});
        REQUIRE(dm->hasTime(TimeKey("loaded_clk")));

        REQUIRE(load_clk_cmd->undo(ctx).success);
        {
            IdentitySnapshot s_after_undo = captureIdentitySnapshot(*dm);
            ContractTargetScope undo_clk_scope =
                    ContractTargetScope::forClock("loaded_clk", "Undo(LoadData clock)");
            undo_clk_scope.allow_primary_container_removal = true;
            auto const rep = verifyLiveContractTransition(
                    *dm,
                    IdentityContract::MonotonicTombstone,
                    undo_clk_scope,
                    s_before,
                    s_after_undo,
                    ledger);
            INFO(rep.formatReport());
            REQUIRE(rep.ok());
            s_before = std::move(s_after_undo);
        }
        CHECK_FALSE(dm->hasTime(TimeKey("loaded_clk")));
    }

    // RAII ScratchArtifactPool destructor must have removed the entire scratch directory tree
    CHECK_FALSE(std::filesystem::exists(pool_dir_copy));
}
