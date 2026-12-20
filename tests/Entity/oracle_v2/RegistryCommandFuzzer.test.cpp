/**
 * @file RegistryCommandFuzzer.test.cpp
 * @brief Phase S3 Step S3a verification suite: Cohort 1 command ratchet, 1,000-seed randomized
 *        RegistryCommandFuzzer (failure atomicity + Law A1 LIFO undo), Law A2 lazy TensorDesign
 *        rename immunity, and LocalSobolHypercube(±10%) quasi-Monte Carlo parameter perturbation.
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
#include "ParameterSchema/ExtractParameterSchema.hpp"
#include "ParameterSchema/ParameterPerturbation.hpp"
#include "TensorDesign/TensorDesignBuilder.hpp"
#include "TensorDesign/TensorDesignSpec.hpp"
#include "Tensors/TensorData.hpp"
#include "Tensors/storage/LazyColumnTensorStorage.hpp"
#include "Tensors/storage/TensorStorageWrapper.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "stochastic/SchemaParamSynthesizer.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <rfl.hpp>
#include <rfl/json.hpp>

#include <algorithm>
#include <cmath>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace {

struct SubFilterParams {
    double smoothing_sigma = 2.0;
    double hardware_gain = 100.0;
};

struct ButterworthAlt {
    int order = 4;
    double cutoff_ratio = 0.25;
};

struct SavitzkyGolayAlt {
    int window_length = 15;
    int poly_order = 3;
};

using FilterModelUnion = rfl::TaggedUnion<"model", ButterworthAlt, SavitzkyGolayAlt>;

struct SyntheticGotcha9PipelineParams {
    rfl::Validator<double, rfl::ExclusiveMinimum<0.0>, rfl::Maximum<1.0>> threshold = 0.96;
    rfl::Validator<double, rfl::ExclusiveMinimum<0.0>, rfl::Maximum<1.0>> tiny_eps = 1.0e-5;
    int window_size = 20;
    int sampling_rate_hz = 30000;
    double pixel_size_um = 1.25;
    double runtime_bound_offset = 42.0;
    double hidden_internal_bias = -7.5;
    std::string source_key = "whisker_curv";
    std::string calibration_file = "/tmp/calib.json";
    std::string polarity = "positive";
    std::vector<float> kernel_weights = {0.25f, 0.50f, 0.25f};
    SubFilterParams nested{};
    FilterModelUnion filter_variant = FilterModelUnion{SavitzkyGolayAlt{}};
};

void annotateSyntheticGotcha9Schema(ParameterSchema & schema) {
    using parameter_schema::detail::requireField;

    auto & win = requireField(schema, "window_size");
    win.min_value = 5.0;
    win.max_value = 21.0;

    requireField(schema, "sampling_rate_hz").is_physical_constant = true;
    requireField(schema, "pixel_size_um").is_physical_constant = true;
    requireField(schema, "runtime_bound_offset").is_bound = true;
    requireField(schema, "hidden_internal_bias").is_hidden = true;
    requireField(schema, "source_key").semantic = SchemaFieldSemantic::ExistingDataKey;
    requireField(schema, "calibration_file").path_field_kind = PathFieldKind::FilePath;
    requireField(schema, "polarity").allowed_values = {"positive", "negative", "absolute"};

    auto & weights = requireField(schema, "kernel_weights");
    weights.min_value = 0.0;
    weights.max_value = 1.0;

    auto & nested_field = requireField(schema, "nested");
    REQUIRE(nested_field.nested_schema);
    requireField(*nested_field.nested_schema, "hardware_gain").is_physical_constant = true;
}

}// namespace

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

    // Verify key history and ContainerEntity invariance
    EntityRegistry const * reg = dm->getEntityRegistry();
    REQUIRE(reg != nullptr);
    CHECK_FALSE(dm->resolveDataKey("ana_src").isValid());
    CHECK(dm->resolveDataKey("ana_renamed_2") == ana_cid);
    CHECK(dm->resolveDataKey("ev_rows_renamed") == ev_cid);
    CHECK(dm->resolveDataKey("tensor_renamed") == tensor_cid);
    CHECK(reg->historicalContainersForKey("ana_src") == std::vector<EntityId>{ana_cid});
    CHECK(reg->historicalContainersForKey("ana_renamed_1") == std::vector<EntityId>{ana_cid});

    // Force cache invalidation on the renamed lazy TensorData and verify re-materialization
    // still finds the renamed AnalogTimeSeries via its ContainerEntity ID!
    auto tensor_after = dm->getData<TensorData>("tensor_renamed");
    REQUIRE(tensor_after != nullptr);
    auto * lazy_storage =
            tensor_after->storage().getMutableAsChecked<LazyColumnTensorStorage>(
                    TensorStorageType::Lazy);
    REQUIRE(lazy_storage != nullptr);
    lazy_storage->invalidateAll();
    CHECK(tensor_after->getColumn("ana_at_event") == baseline_col);

    // Notify observers on the renamed AnalogTimeSeries after revising it in place and verify
    // ContainerEntity-bound invalidation relay refreshes the lazy column cache!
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

    // Capture post-revision baseline before draining LIFO rename undos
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

TEST_CASE("ShadowOracle v2 [Step S3a] - LocalSobolHypercube(+-10%) clamps bounds, traverses nested/variants, and excludes is_physical_constant",
          "[entity][oracle_v2][step_s3a][sobol]") {
    using Neuralyzer::TestStochastic::SchemaParamSynthesizer;
    using parameter_schema::discoverPerturbableKnobs;
    using parameter_schema::SobolPerturbationOptions;

    ParameterSchema const schema =
            parameter_schema::detail::extractParameterSchema<SyntheticGotcha9PipelineParams>(
                    annotateSyntheticGotcha9Schema);

    SyntheticGotcha9PipelineParams const baseline{};
    std::string const baseline_json = rfl::json::write(baseline);

    SobolPerturbationOptions opts;
    opts.relative_half_width = 0.10;// ±10%
    opts.num_samples = 32U;
    opts.start_index = 1U;
    opts.scramble_seed = 0ULL;

    auto const knobs = discoverPerturbableKnobs(schema, baseline_json, opts);
    std::set<std::string> knob_paths;
    for (auto const & k: knobs) {
        knob_paths.insert(k.json_path);
    }

    // Tunable knobs must be discovered across top-level, vectors, plain nested structs, and active TaggedUnion alternative
    CHECK(knob_paths.contains("threshold"));
    CHECK(knob_paths.contains("tiny_eps"));
    CHECK(knob_paths.contains("window_size"));
    CHECK(knob_paths.contains("kernel_weights[0]"));
    CHECK(knob_paths.contains("kernel_weights[1]"));
    CHECK(knob_paths.contains("kernel_weights[2]"));
    CHECK(knob_paths.contains("nested.smoothing_sigma"));
    CHECK(knob_paths.contains("filter_variant.window_length"));
    CHECK(knob_paths.contains("filter_variant.poly_order"));

    // Physical constants, bound/hidden fields, semantic keys, file paths, and allowed_values enums MUST be excluded!
    CHECK_FALSE(knob_paths.contains("sampling_rate_hz"));
    CHECK_FALSE(knob_paths.contains("pixel_size_um"));
    CHECK_FALSE(knob_paths.contains("nested.hardware_gain"));
    CHECK_FALSE(knob_paths.contains("runtime_bound_offset"));
    CHECK_FALSE(knob_paths.contains("hidden_internal_bias"));
    CHECK_FALSE(knob_paths.contains("source_key"));
    CHECK_FALSE(knob_paths.contains("calibration_file"));
    CHECK_FALSE(knob_paths.contains("polarity"));
    CHECK(knobs.size() == 9U);

    auto const samples = SchemaParamSynthesizer::synthesizeSobolHypercube(schema, baseline_json, opts);
    REQUIRE(samples.size() == 32U);

    // Determinism check: identical inputs + scramble_seed produce bit-identical JSON sequences
    auto const samples_repeat =
            SchemaParamSynthesizer::synthesizeSobolHypercube(schema, baseline_json, opts);
    CHECK(samples == samples_repeat);

    bool saw_threshold_below_base = false;
    bool saw_threshold_above_base = false;
    bool saw_sigma_below_base = false;
    bool saw_sigma_above_base = false;
    std::set<int> observed_window_sizes;

    for (std::size_t i = 0U; i < samples.size(); ++i) {
        INFO("Deserializing Sobol sample[" << i << "]: " << samples[i]);
        auto parsed =
                rfl::json::read<SyntheticGotcha9PipelineParams, rfl::DefaultIfMissing>(samples[i]);
        if (!parsed) {
            UNSCOPED_INFO("rfl::json::read error: " << parsed.error().what());
        }
        REQUIRE(parsed);

        // 1. Clamped bounds on threshold (baseline 0.96 ± 10% = [0.864, 1.056] -> clamped to [0.864, 1.0])
        double const thr = parsed->threshold.value();
        CHECK(thr >= 0.864 - 1e-9);
        CHECK(thr <= 1.0);
        saw_threshold_below_base = saw_threshold_below_base || (thr < 0.96);
        saw_threshold_above_base = saw_threshold_above_base || (thr > 0.96);

        // 2. ExclusiveMinimum<0.0> on tiny_eps (1e-5 ± 10% = [0.9e-5, 1.1e-5] > 0.0)
        CHECK(parsed->tiny_eps.value() > 0.0);
        CHECK(parsed->tiny_eps.value() <= 1.1e-5 + 1e-12);

        // 3. Clamped integer window_size (baseline 20 ± 10% = [18, 22] -> clamped to [18, 21])
        CHECK(parsed->window_size >= 18);
        CHECK(parsed->window_size <= 21);
        observed_window_sizes.insert(parsed->window_size);

        // 4. Nested tunable knob smoothing_sigma (2.0 ± 10% = [1.8, 2.2])
        CHECK(parsed->nested.smoothing_sigma >= 1.8 - 1e-9);
        CHECK(parsed->nested.smoothing_sigma <= 2.2 + 1e-9);
        saw_sigma_below_base = saw_sigma_below_base || (parsed->nested.smoothing_sigma < 2.0);
        saw_sigma_above_base = saw_sigma_above_base || (parsed->nested.smoothing_sigma > 2.0);

        // 5. Physical constants, bound/hidden fields, keys, paths, and enums MUST be 100% invariant!
        CHECK(parsed->sampling_rate_hz == 30000);
        CHECK(parsed->pixel_size_um == Catch::Approx(1.25).margin(0.0));
        CHECK(parsed->nested.hardware_gain == Catch::Approx(100.0).margin(0.0));
        CHECK(parsed->runtime_bound_offset == Catch::Approx(42.0).margin(0.0));
        CHECK(parsed->hidden_internal_bias == Catch::Approx(-7.5).margin(0.0));
        CHECK(parsed->source_key == "whisker_curv");
        CHECK(parsed->calibration_file == "/tmp/calib.json");
        CHECK(parsed->polarity == "positive");

        // 6. Active TaggedUnion variant alternative ("SavitzkyGolayAlt") preserved and perturbed within ±10%
        auto const * sg = rfl::get_if<SavitzkyGolayAlt>(&parsed->filter_variant.variant());
        REQUIRE(sg != nullptr);
        CHECK(sg->window_length >= 13);
        CHECK(sg->window_length <= 17);
        CHECK(sg->poly_order == 3);
    }

    CHECK(saw_threshold_below_base);
    CHECK(saw_threshold_above_base);
    CHECK(saw_sigma_below_base);
    CHECK(saw_sigma_above_base);
    CHECK(observed_window_sizes.size() >= 3U);
}
