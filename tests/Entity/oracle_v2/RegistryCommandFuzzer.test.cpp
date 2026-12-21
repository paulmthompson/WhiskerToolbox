/**
 * @file RegistryCommandFuzzer.test.cpp
 * @brief Phase S3 (Steps S3a & S3b) verification suite: Cohort 1+2 command ratchet (15/21),
 *        1,000-seed randomized RegistryCommandFuzzer (failure atomicity + Law A1 LIFO undo),
 *        Law A2 lazy TensorDesign rename immunity, and Cohort 2 state-dependent/template transitions.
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
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Lines/Line_Data.hpp"
#include "TensorDesign/TensorDesignBuilder.hpp"
#include "TensorDesign/TensorDesignSpec.hpp"
#include "Tensors/TensorData.hpp"
#include "Tensors/storage/LazyColumnTensorStorage.hpp"
#include "Tensors/storage/TensorStorageWrapper.hpp"
#include "TimeController/TimeController.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <set>
#include <string>
#include <vector>

TEST_CASE("ShadowOracle v2 [Step S3b] - Cohort 1+2 CommandRegistry enrollment ratchet (15/21) and schema metadata validation",
          "[entity][oracle_v2][step_s3a][step_s3b][ratchet]") {
    using Neuralyzer::Entity::IdentityContract;
    using Neuralyzer::Entity::OracleV2::discoverEnrolledCommands;
    using Neuralyzer::Entity::OracleV2::validateEnrolledCommandSpecs;

    commands::register_core_commands();
    auto const & reg = commands::CommandRegistry::instance();
    auto const enrolled = discoverEnrolledCommands(reg);

    // Phase S3 Cohort 2 monotonic ratchet: >= 15 enrolled in-memory core commands
    REQUIRE(enrolled.size() >= 15U);

    auto const spec_errors = validateEnrolledCommandSpecs(enrolled);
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
                 "MoveByEntityIds",
                 "MoveByTimeRange",
                 "RenameData",
                 "RenameTimeFrame",
                 "SetEventAtTime",
                 "SetTimeFrame",
                 "UpsampleTimeFrame"}) {
        INFO("Checking Cohort 1+2 command enrollment: " << expected);
        REQUIRE(enrolled_names.contains(expected));
        auto const info = reg.commandInfo(expected);
        REQUIRE(info.has_value());
        if (info.has_value()) {
            REQUIRE(info->contract_spec.has_value());
        }
    }

    for (char const * undoable_expected: {
                 "DeleteByEntityIds",
                 "DeleteData",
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

    // Spot-check key SchemaFieldSemantic tags driving automated synthesis and future OpInputEdge binding
    auto const move_info = reg.commandInfo("MoveByEntityIds");
    REQUIRE(move_info.has_value());
    if (move_info.has_value()) {
        REQUIRE(move_info->parameter_schema.field("source_key") != nullptr);
        CHECK(move_info->parameter_schema.field("source_key")->semantic ==
              SchemaFieldSemantic::ExistingDataKey);
        CHECK(move_info->parameter_schema.field("source_key")->allowed_data_types.size() == 4U);
        CHECK(move_info->parameter_schema.field("destination_key")->related_field == "source_key");
        CHECK(move_info->parameter_schema.field("destination_key")->cross_clock_flag_field ==
              "convert_clock");
        CHECK(move_info->parameter_schema.field("entity_ids")->semantic ==
              SchemaFieldSemantic::EntityIdList);
        CHECK(move_info->parameter_schema.field("group_id")->semantic ==
              SchemaFieldSemantic::EntityGroupId);
    }

    auto const add_iv_info = reg.commandInfo("AddInterval");
    REQUIRE(add_iv_info.has_value());
    if (add_iv_info.has_value() && add_iv_info->contract_spec.has_value()) {
        CHECK(add_iv_info->contract_spec->contract == IdentityContract::CoalesceOrBranch);
        CHECK(add_iv_info->contract_spec->contract_if_primary_missing == IdentityContract::PureMint);
        CHECK(add_iv_info->parameter_schema.field("start_frame")->semantic ==
              SchemaFieldSemantic::FrameIndex);
        CHECK(add_iv_info->parameter_schema.field("end_frame")->related_field == "start_frame");
    }

    auto const upsample_info = reg.commandInfo("UpsampleTimeFrame");
    REQUIRE(upsample_info.has_value());
    if (upsample_info.has_value() && upsample_info->contract_spec.has_value()) {
        CHECK(upsample_info->contract_spec->contract == IdentityContract::PureMint);
        CHECK(upsample_info->contract_spec->contract_if_primary_exists ==
              IdentityContract::InPlaceValueMutation);
        CHECK(upsample_info->contract_spec->scope_kind == commands::ContractScopeKind::SingleClock);
    }

    auto const del_data_info = reg.commandInfo("DeleteData");
    REQUIRE(del_data_info.has_value());
    if (del_data_info.has_value() && del_data_info->contract_spec.has_value()) {
        CHECK(del_data_info->contract_spec->contract == IdentityContract::MonotonicTombstone);
        CHECK(del_data_info->contract_spec->undo_contract == IdentityContract::PureMint);
        CHECK(del_data_info->contract_spec->allow_primary_container_removal);
    }
}

TEST_CASE("ShadowOracle v2 [Step S3b] - 1000-seed randomized RegistryCommandFuzzer across 15 Cohort 1+2 commands",
          "[entity][oracle_v2][step_s3a][step_s3b][fuzz]") {
    using Neuralyzer::Entity::OracleV2::CommandFuzzConfig;
    using Neuralyzer::Entity::OracleV2::runRegistryCommandFuzzer;

    commands::register_core_commands();

    CommandFuzzConfig cfg;
    cfg.num_seeds = 1000U;
    cfg.steps_per_seed = 28U;
    cfg.negative_fault_probability = 0.18;
    cfg.mid_stream_undo_probability = 0.25;
    cfg.live_invariant_stride = 7U;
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
    CHECK(report.enrolled_command_count >= 15U);
    CHECK(report.succeeded_exec_count > 8000U);
    CHECK(report.failed_atomic_exec_count > 1000U);
    CHECK(report.undo_verifications_run > 2500U);
    CHECK(report.live_invariant_audits_run >= 1000U);

    // Every enrolled Cohort 1+2 command must have exercised valid contract execution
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
                 "MoveByEntityIds",
                 "MoveByTimeRange",
                 "RenameData",
                 "RenameTimeFrame",
                 "SetEventAtTime",
                 "SetTimeFrame",
                 "UpsampleTimeFrame"}) {
        INFO("Checking 1000-seed execution & failure-atomicity coverage for " << cmd_name);
        CHECK(report.succeeded_by_command.contains(cmd_name));
        CHECK(report.failed_atomic_by_command.contains(cmd_name));
    }

    // All 7 undoable commands (Cohort 1 + MoveByTimeRange) must have exercised Law A1 LIFO undo()!
    for (char const * undo_cmd: {
                 "DeleteByEntityIds",
                 "DeleteData",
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
