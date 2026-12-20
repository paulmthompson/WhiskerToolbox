/**
 * @file RegistryCommandFuzzer.test.cpp
 * @brief Phase S3 Step S3a verification suite: Cohort 1 command ratchet, 1,000-seed randomized
 *        RegistryCommandFuzzer (failure atomicity + Law A1 LIFO undo), and Law A2 lazy TensorDesign
 *        rename immunity.
 */
#include "oracle_v2/RegistryCommandFuzzer.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "Commands/Core/CommandContext.hpp"
#include "Commands/Core/CommandRegistry.hpp"
#include "Commands/MutationGuard.hpp"
#include "Commands/register_core_commands.hpp"
#include "DataManager.hpp"
#include "DataManager/Entity/TimeEntityGroupQueries.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "Entity/EntityRegistry.hpp"
#include "TensorDesign/TensorDesignBuilder.hpp"
#include "TensorDesign/TensorDesignSpec.hpp"
#include "Tensors/TensorData.hpp"
#include "Tensors/storage/LazyColumnTensorStorage.hpp"
#include "Tensors/storage/TensorStorageWrapper.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <set>
#include <string>
#include <vector>

TEST_CASE("ShadowOracle v2 [Step S3a] - Cohort 1 CommandRegistry enrollment ratchet and schema metadata validation",
          "[entity][oracle_v2][step_s3a][ratchet]") {
    using Neuralyzer::Entity::IdentityContract;
    using Neuralyzer::Entity::OracleV2::discoverEnrolledCommands;
    using Neuralyzer::Entity::OracleV2::validateEnrolledCommandSpecs;

    commands::register_core_commands();
    auto const & reg = commands::CommandRegistry::instance();
    auto const enrolled = discoverEnrolledCommands(reg);

    // Phase S3 Cohort 1 monotonic ratchet: >= 6 enrolled Identity commands
    REQUIRE(enrolled.size() >= 6U);

    auto const spec_errors = validateEnrolledCommandSpecs(enrolled);
    if (!spec_errors.empty()) {
        UNSCOPED_INFO("First spec validation error: " << spec_errors.front());
    }
    REQUIRE(spec_errors.empty());

    std::set<std::string> enrolled_names;
    for (commands::CommandInfo const & info: enrolled) {
        enrolled_names.insert(info.name);
    }

    for (char const * expected: {
                 "DeleteByEntityIds",
                 "DeleteData",
                 "MoveByEntityIds",
                 "RenameData",
                 "RenameTimeFrame",
                 "SetTimeFrame"}) {
        INFO("Checking Cohort 1 command enrollment: " << expected);
        REQUIRE(enrolled_names.contains(expected));
        auto const info = reg.commandInfo(expected);
        REQUIRE(info.has_value());
        if (info.has_value()) {
            CHECK(info->supports_undo);
            REQUIRE(info->contract_spec.has_value());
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

    auto const del_data_info = reg.commandInfo("DeleteData");
    REQUIRE(del_data_info.has_value());
    if (del_data_info.has_value() && del_data_info->contract_spec.has_value()) {
        CHECK(del_data_info->contract_spec->contract == IdentityContract::MonotonicTombstone);
        CHECK(del_data_info->contract_spec->undo_contract == IdentityContract::PureMint);
        CHECK(del_data_info->contract_spec->allow_primary_container_removal);
    }
}

TEST_CASE("ShadowOracle v2 [Step S3a] - 1000-seed randomized RegistryCommandFuzzer (contracts, failure atomicity, Law A1 LIFO undo)",
          "[entity][oracle_v2][step_s3a][fuzz]") {
    using Neuralyzer::Entity::OracleV2::CommandFuzzConfig;
    using Neuralyzer::Entity::OracleV2::runRegistryCommandFuzzer;

    commands::register_core_commands();

    CommandFuzzConfig cfg;
    cfg.num_seeds = 1000U;
    cfg.steps_per_seed = 20U;
    cfg.negative_fault_probability = 0.18;
    cfg.mid_stream_undo_probability = 0.25;
    cfg.live_invariant_stride = 6U;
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
    CHECK(report.enrolled_command_count >= 6U);
    CHECK(report.succeeded_exec_count > 5000U);
    CHECK(report.failed_atomic_exec_count > 500U);
    CHECK(report.undo_verifications_run > 5000U);
    CHECK(report.live_invariant_audits_run >= 1000U);

    // Every enrolled Cohort 1 command must have exercised valid contract execution,
    // failure-atomic rejection (!result.success ==> Bucket 0), and Law A1 LIFO undo()!
    for (char const * cmd_name: {
                 "DeleteByEntityIds",
                 "DeleteData",
                 "MoveByEntityIds",
                 "RenameData",
                 "RenameTimeFrame",
                 "SetTimeFrame"}) {
        INFO("Checking 1000-seed histogram coverage for " << cmd_name);
        CHECK(report.succeeded_by_command.contains(cmd_name));
        CHECK(report.failed_atomic_by_command.contains(cmd_name));
        CHECK(report.undone_by_command.contains(cmd_name));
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
