/**
 * @file RegistryCommandFuzzer.test.cpp
 * @brief RegistryCommandFuzzer verification suite: 100% CommandRegistry completeness gate (23/23),
 *        1,000-seed randomized contract fuzzer via executeSequence() + undoCommand() + CommandContractGuard,
 *        Law A2 lazy TensorDesign rename immunity, frame-range/interval transitions, synthesis/persistence,
 *        and TransformsV2 pipeline + compositional ForEachKey dispatch.
 */
#include "oracle_v2/RegistryCommandFuzzer.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "Commands/Core/CommandContext.hpp"
#include "Commands/Core/CommandDescriptor.hpp"
#include "Commands/Core/CommandRecorder.hpp"
#include "Commands/Core/CommandRegistry.hpp"
#include "Commands/Core/ICommandObserver.hpp"
#include "Commands/Core/SequenceExecution.hpp"
#include "Commands/MutationGuard.hpp"
#include "Commands/register_core_commands.hpp"
#include "CoreGeometry/masks.hpp"
#include "DataManager.hpp"
#include "DataManager/Entity/EntityInvariantChecker.hpp"
#include "DataManager/Entity/TimeEntityGroupQueries.hpp"
#include "DataSynthesizer/GeneratorRegistry.hpp"
#include "DataSynthesizer/register_datasynthesizer_commands.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Points/Point_Data.hpp"
#include "TensorDesign/TensorDesignBuilder.hpp"
#include "TensorDesign/TensorDesignSpec.hpp"
#include "Tensors/TensorData.hpp"
#include "Tensors/storage/LazyColumnTensorStorage.hpp"
#include "Tensors/storage/TensorStorageWrapper.hpp"
#include "TimeController/TimeController.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TransformsV2/io/PipelineLoader.hpp"
#include "TransformsV2/register_transformsv2_commands.hpp"
#include "oracle_v2/CommandContractGuard.hpp"
#include "oracle_v2/ScratchPipelineSynthesizer.hpp"
#include "stochastic/FuzzCampaignEnv.hpp"
#include "stochastic/FuzzRng.hpp"
#include "stochastic/SchemaParamSynthesizer.hpp"
#include "stochastic/ScratchArtifactPool.hpp"
#include "stochastic/SwarmSubsetSampler.hpp"

#include <catch2/catch_test_macros.hpp>
#include <rfl/Generic.hpp>
#include <rfl/json.hpp>

#include <array>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <random>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#if defined(_WIN32)
#include <process.h>
#else
#include <unistd.h>
#endif

#if defined(__linux__)
// Keep ASan compatible with CUDA Unified Virtual Memory (protect_shadow_gap=0)
// and suppress process-lifetime libcuda driver initialization allocations
// (detect_leaks=0) pulled in when linking TransformsV2 under AddressSanitizer.
extern "C" __attribute__((visibility("default"), used)) char const *
__asan_default_options() {// NOLINT(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp)
    return "protect_shadow_gap=0:detect_leaks=0";
}
#endif

namespace {

void registerAllCommandLibraries() {
    Neuralyzer::Entity::OracleV2::registerAllEnrolledCommandLibraries();
}

constexpr std::array<char const *, 33> kAllRegisteredCommandNames = {
        "AddInterval",
        "AdvanceFrame",
        "BuildTensorDesign",
        "ChangeImageSize",
        "ClearIntervalRange",
        "ClearLineDataAtTime",
        "CloneData",
        "CopyByEntityIds",
        "CopyByTimeRange",
        "CreateData",
        "CreateDerivedTimeFrame",
        "CreateLinearTimeFrame",
        "CreateMaxValueTimeFrame",
        "DeclareTimeFrame",
        "DeleteByEntityIds",
        "DeleteData",
        "FlipEventAtTime",
        "ForEachKey",
        "LoadData",
        "MoveByEntityIds",
        "MoveByTimeRange",
        "PropagateUncertainty",
        "RenameData",
        "RenameTimeFrame",
        "RunTransformsV2Pipeline",
        "RunTransformsV2PipelineAtTime",
        "SaveData",
        "SetDigitalEventAtTime",
        "SetEventAtTime",
        "SetImageSize",
        "SetTimeFrame",
        "SynthesizeData",
        "UpsampleTimeFrame"};

[[nodiscard]] std::set<std::string> collectScratchTempDirs() {
    std::set<std::string> found;
    std::error_code ec;
    auto const tmp_root = std::filesystem::temp_directory_path(ec);
    if (ec || !std::filesystem::exists(tmp_root, ec)) {
        return found;
    }
#if defined(_WIN32)
    auto const pid = static_cast<std::uint64_t>(_getpid());
#else
    auto const pid = static_cast<std::uint64_t>(::getpid());
#endif
    std::string const pid_tag = "_p" + std::to_string(pid) + "_";
    for (auto const & entry: std::filesystem::directory_iterator(tmp_root, ec)) {
        std::string const fname = entry.path().filename().string();
        if (fname.starts_with("wt_scratch_") && fname.find(pid_tag) != std::string::npos) {
            found.insert(fname);
        }
    }
    return found;
}

[[nodiscard]] commands::SequenceResult dispatchSingleViaSequence(
        std::string const & cmd_name,// NOLINT(bugprone-easily-swappable-parameters)
        std::string const & raw_json,
        commands::CommandContext const & ctx) {
    commands::CommandDescriptor desc;
    desc.command_name = cmd_name;
    if (!raw_json.empty()) {
        auto parsed = rfl::json::read<rfl::Generic>(raw_json);
        REQUIRE(parsed);
        desc.parameters = std::move(parsed.value());
    }
    commands::CommandSequenceDescriptor seq;
    seq.commands.push_back(std::move(desc));
    return commands::executeSequence(seq, ctx, /*stop_on_error=*/true);
}

}// namespace

TEST_CASE("ShadowOracle - 100% CommandRegistry completeness gate and schema metadata validation",
          "[entity][oracle_v2][command_fuzzer][ratchet]") {
    using Neuralyzer::Entity::IdentityContract;
    using Neuralyzer::Entity::OracleV2::CommandContractKind;
    using Neuralyzer::Entity::OracleV2::defaultCommandFuzzCatalog;
    using Neuralyzer::Entity::OracleV2::discoverEnrolledCommands;
    using Neuralyzer::Entity::OracleV2::findUnenrolledRegistryCommands;
    using Neuralyzer::Entity::OracleV2::validateEnrolledCommandSpecs;
    using Neuralyzer::TestStochastic::FuzzFieldRole;

    registerAllCommandLibraries();
    CHECK(Neuralyzer::DataSynthesizer::GeneratorRegistry::instance().size() >= 20U);

    auto const & reg = commands::CommandRegistry::instance();
    auto const & catalog = defaultCommandFuzzCatalog();

    // 100% CommandRegistry Completeness Gate: every registered command MUST be enrolled in CommandFuzzCatalog!
    auto const unenrolled = findUnenrolledRegistryCommands(reg, catalog);
    if (!unenrolled.empty()) {
        UNSCOPED_INFO("Unenrolled CommandRegistry command: " << unenrolled.front());
    }
    REQUIRE(unenrolled.empty());

    auto const enrolled = discoverEnrolledCommands(reg, catalog);
    REQUIRE(enrolled.size() >= 33U);
    REQUIRE(enrolled.size() == reg.availableCommands().size());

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

    for (char const * expected: kAllRegisteredCommandNames) {
        INFO("Checking CommandFuzzCatalog enrollment: " << expected);
        REQUIRE(enrolled_names.contains(expected));
        auto const info = reg.commandInfo(expected);
        REQUIRE(info.has_value());
        REQUIRE(catalog.findCommand(expected) != nullptr);
    }

    for (char const * undoable_expected: {
                 "ClearIntervalRange",
                 "CloneData",
                 "CopyByEntityIds",
                 "CreateData",
                 "CreateDerivedTimeFrame",
                 "CreateLinearTimeFrame",
                 "CreateMaxValueTimeFrame",
                 "DeclareTimeFrame",
                 "DeleteByEntityIds",
                 "DeleteData",
                 "LoadData",
                 "MoveByEntityIds",
                 "MoveByTimeRange",
                 "RenameData",
                 "RenameTimeFrame",
                 "SetDigitalEventAtTime",
                 "SetImageSize",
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

    auto const * load_spec = catalog.findCommand("LoadData");
    REQUIRE(load_spec != nullptr);
    CHECK(load_spec->contract_spec.contract == IdentityContract::PureMint);
    CHECK(load_spec->contract_spec.contract_if_primary_exists ==
          IdentityContract::DerivedTransformMapping);
    CHECK(load_spec->contract_spec.dynamic_data_type_field == "data_type");

    auto const * synth_spec = catalog.findCommand("SynthesizeData");
    REQUIRE(synth_spec != nullptr);
    CHECK(synth_spec->field_bindings.at("generator_name").role == FuzzFieldRole::GeneratorName);
    CHECK(synth_spec->field_bindings.at("parameters").role == FuzzFieldRole::DynamicSubParams);

    auto const * pipe_spec = catalog.findCommand("RunTransformsV2Pipeline");
    REQUIRE(pipe_spec != nullptr);
    CHECK(pipe_spec->contract_spec.contract == IdentityContract::DerivedTransformMapping);
    CHECK(pipe_spec->contract_spec.primary_key_field == "output_key");
    CHECK(pipe_spec->contract_spec.upstream_key_fields == std::vector<std::string>{"input_key"});

    auto const * pipe_at_time_spec = catalog.findCommand("RunTransformsV2PipelineAtTime");
    REQUIRE(pipe_at_time_spec != nullptr);
    CHECK(pipe_at_time_spec->contract_spec.contract_if_primary_missing ==
          IdentityContract::DerivedTransformMapping);
    CHECK(pipe_at_time_spec->contract_spec.contract_if_primary_exists ==
          IdentityContract::CoalesceOrBranch);
    CHECK(pipe_at_time_spec->contract_spec.coalesce_only_when_primary_mergeable);

    auto const * foreach_spec = catalog.findCommand("ForEachKey");
    REQUIRE(foreach_spec != nullptr);
    CHECK(foreach_spec->contract_spec.kind == CommandContractKind::CompositeMetaCommand);

    auto const * prop_unc_spec = catalog.findCommand("PropagateUncertainty");
    REQUIRE(prop_unc_spec != nullptr);
    CHECK(prop_unc_spec->contract_spec.contract == IdentityContract::DerivedTransformMapping);
    CHECK(prop_unc_spec->contract_spec.primary_key_field == "output_key");
    CHECK(prop_unc_spec->contract_spec.secondary_output_key_field == "output_draws_key");
    CHECK(prop_unc_spec->contract_spec.upstream_key_fields ==
          std::vector<std::string>{"target_key"});

    // Cross-check CommandFuzzCatalog allowed_data_types against CommandInfo::supported_data_types
    // via DataManager's canonical parseDataType() so registration/catalog drift fails fast.
    for (commands::CommandInfo const & info: enrolled) {
        std::set<DM_DataType> registered_container_types;
        for (std::string const & type_str: info.supported_data_types) {
            auto const parsed_dt = parseDataType(type_str);
            INFO("Command '" << info.name << "' has unparseable supported_data_types entry: '"
                             << type_str << "'");
            REQUIRE(parsed_dt.has_value());
            if (parsed_dt.has_value() && *parsed_dt != DM_DataType::Time) {
                registered_container_types.insert(*parsed_dt);
            }
        }
        auto const * spec = catalog.findCommand(info.name);
        REQUIRE(spec != nullptr);
        for (auto const & [field_name, binding]: spec->field_bindings) {
            if ((binding.role != FuzzFieldRole::ExistingDataKey &&
                 binding.role != FuzzFieldRole::TargetDataKey) ||
                binding.allowed_data_types.empty()) {
                continue;
            }
            std::set<DM_DataType> const catalog_types(
                    binding.allowed_data_types.begin(), binding.allowed_data_types.end());
            INFO("Command '" << info.name << "' field '" << field_name
                             << "' allowed_data_types drifted from CommandInfo::supported_data_types");
            CHECK(catalog_types == registered_container_types);
        }
    }
}

TEST_CASE("ShadowOracle - 1000-seed randomized RegistryCommandFuzzer across all 21 commands via executeSequence and CommandContractGuard",
          "[entity][oracle_v2][command_fuzzer][fuzz]") {
    using Neuralyzer::Entity::OracleV2::CommandFuzzConfig;
    using Neuralyzer::Entity::OracleV2::runRegistryCommandFuzzer;
    using Neuralyzer::TestStochastic::FuzzCampaignEnv;

    registerAllCommandLibraries();

    auto const pre_tmp_dirs = collectScratchTempDirs();
    auto const env = FuzzCampaignEnv::fromEnvironment();

    constexpr std::size_t kDefaultSeeds = 1000U;
    constexpr std::size_t kDefaultSteps = 32U;
    constexpr std::uint64_t kSuiteSalt = 0x5243'4655'5A5A'0001ULL;

    CommandFuzzConfig cfg;
    cfg.num_seeds = env.num_seeds.value_or(kDefaultSeeds);
    cfg.steps_per_seed = env.steps_per_seed.value_or(kDefaultSteps);
    cfg.base_seed = env.resolveBaseSeed(cfg.base_seed, kSuiteSalt);
    cfg.negative_fault_probability = 0.18;
    cfg.mid_stream_undo_probability = 0.25;
    cfg.live_invariant_stride = 8U;
    cfg.drain_undo_at_seed_end = true;
    if (env.swarm_fraction.has_value()) {
        cfg.swarm_policy.swarm_seed_fraction = *env.swarm_fraction;
    }
    if (env.max_threads.has_value()) {
        cfg.max_threads = *env.max_threads;
    }
    if (env.max_unique_failures.has_value()) {
        cfg.max_unique_failures = *env.max_unique_failures;
    }
    env.logResolvedBanner(
            "RegistryCommandFuzzer",
            cfg.num_seeds,
            cfg.steps_per_seed,
            cfg.base_seed,
            cfg.swarm_policy.swarm_seed_fraction,
            cfg.max_threads,
            cfg.max_unique_failures);

    auto const report = runRegistryCommandFuzzer(cfg);
    if (!report.ok) {
        if (!report.unique_failures.empty()) {
            UNSCOPED_INFO(Neuralyzer::TestStochastic::formatDeduplicatedFailures(
                    report.unique_failures, report.enrolled_command_count, "commands"));
        } else {
            UNSCOPED_INFO(
                    "Failing seed=" << report.failing_seed << " step=" << report.failing_step
                                    << "\n"
                                    << report.failure_report);
        }
    }

    REQUIRE(report.ok);
    CHECK(report.seeds_completed == cfg.num_seeds);
    CHECK(report.enrolled_command_count >= 23U);
    CHECK(report.live_invariant_audits_run >= cfg.num_seeds);

    // Zero /tmp scratch directory leaks across all seeds!
    auto const post_tmp_dirs = collectScratchTempDirs();
    for (std::string const & dir_name: post_tmp_dirs) {
        INFO("Leaked /tmp scratch directory: " << dir_name);
        CHECK(pre_tmp_dirs.contains(dir_name));
    }

    if (!env.isExtendedOrSingleSeedRun(kDefaultSeeds, kDefaultSteps) &&
        cfg.swarm_policy.swarm_seed_fraction < 1.0) {
        CHECK(report.succeeded_exec_count > 10000U);
        CHECK(report.failed_atomic_exec_count > 1200U);
        CHECK(report.undo_verifications_run > 2200U);
        if (cfg.swarm_policy.swarm_seed_fraction > 0.0) {
            CHECK(report.swarm_seeds_executed > 0U);
        }

        // Every single registered command (23/23) must have exercised valid contract execution
        // and failure-atomic rejection (!result.success ==> Bucket 0)!
        for (char const * cmd_name: kAllRegisteredCommandNames) {
            INFO("Checking 1000-seed execution & failure-atomicity coverage for " << cmd_name);
            CHECK(report.succeeded_by_command.contains(cmd_name));
            CHECK(report.failed_atomic_by_command.contains(cmd_name));
        }

        // All statically undoable commands PLUS dynamically undoable ForEachKey batches must exercise Law A1 undo()!
        for (char const * undo_cmd: {
                     "ClearIntervalRange",
                     "CloneData",
                     "CopyByEntityIds",
                     "CreateData",
                     "CreateDerivedTimeFrame",
                     "CreateLinearTimeFrame",
                     "CreateMaxValueTimeFrame",
                     "DeclareTimeFrame",
                     "DeleteByEntityIds",
                     "DeleteData",
                     "ForEachKey",
                     "LoadData",
                     "MoveByEntityIds",
                     "MoveByTimeRange",
                     "RenameData",
                     "RenameTimeFrame",
                     "SetDigitalEventAtTime",
                     "SetImageSize",
                     "SetTimeFrame"}) {
            INFO("Checking 1000-seed Law A1 undoCommand() coverage for " << undo_cmd);
            CHECK(report.undone_by_command.contains(undo_cmd));
        }
    }
}

TEST_CASE("ShadowOracle - FuzzCampaignEnv and SwarmSubsetSampler determinism and destructive suppression",
          "[entity][oracle_v2][swarm]") {
    using Neuralyzer::TestStochastic::FuzzCampaignEnv;
    using Neuralyzer::TestStochastic::selectSwarmVerbIndices;
    using Neuralyzer::TestStochastic::SwarmPolicy;

    CHECK(FuzzCampaignEnv::utcDateBaseSeed(1ULL) == FuzzCampaignEnv::utcDateBaseSeed(1ULL));
    CHECK(FuzzCampaignEnv::utcDateBaseSeed(1ULL) != FuzzCampaignEnv::utcDateBaseSeed(2ULL));

    std::vector<std::uint8_t> destructive(21U, 0U);
    destructive[2] = 1U;
    destructive[5] = 1U;
    destructive[9] = 1U;

    SwarmPolicy const uniform_policy{.swarm_seed_fraction = 0.0};
    std::mt19937_64 rng_uniform(42ULL);// NOLINT(cert-msc51-cpp)
    auto const full = selectSwarmVerbIndices(21U, destructive, uniform_policy, rng_uniform);
    REQUIRE(full.size() == 21U);

    SwarmPolicy const strict_swarm{
            .swarm_seed_fraction = 1.0,
            .min_subset_size = 5U,
            .max_subset_size = 8U,
            .suppress_destructive_probability = 1.0};
    std::mt19937_64 rng_a(0xCAFEBABEULL);// NOLINT(cert-msc51-cpp)
    std::mt19937_64 rng_b(0xCAFEBABEULL);// NOLINT(cert-msc51-cpp)
    auto const subset_a = selectSwarmVerbIndices(21U, destructive, strict_swarm, rng_a);
    auto const subset_b = selectSwarmVerbIndices(21U, destructive, strict_swarm, rng_b);
    REQUIRE(subset_a == subset_b);
    REQUIRE(subset_a.size() >= 5U);
    REQUIRE(subset_a.size() <= 8U);
    for (std::size_t const idx: subset_a) {
        CHECK(destructive[idx] == 0U);
    }

    // Mechanical failure-key normalization strips volatile keys and numbers identically
    std::string const key_a = Neuralyzer::TestStochastic::normalizeFailureDedupKey(
            "MoveByEntityIds",
            "exec",
            "CommandContractGuard recorded 1 violation(s):\n"
            "  1. [CommandContractGuard afterExecute depth=0] MoveByEntityIds({\"source_key\":\"pipe_out_5\"}): [PartitionTransfer] (MoveByEntityIds): FAILED with 1 violation(s):\n"
            "  1. PartitionTransfer('pipe_out_5' -> 'ev_b') left 1 EntityId(s) in both containers (first=50)");
    std::string const key_b = Neuralyzer::TestStochastic::normalizeFailureDedupKey(
            "MoveByEntityIds",
            "exec",
            "CommandContractGuard recorded 1 violation(s):\n"
            "  1. [CommandContractGuard afterExecute depth=0] MoveByEntityIds({\"source_key\":\"pipe_out_4\"}): [PartitionTransfer] (MoveByEntityIds): FAILED with 1 violation(s):\n"
            "  1. PartitionTransfer('pipe_out_4' -> 'ev_b') left 3 EntityId(s) in both containers (first=47)");
    std::string const key_other_cmd = Neuralyzer::TestStochastic::normalizeFailureDedupKey(
            "MoveByTimeRange",
            "exec",
            "[PartitionTransfer] (MoveByTimeRange): FAILED with 1 violation(s):\n"
            "  1. PartitionTransfer('pipe_out_4' -> 'ev_b') left 1 EntityId(s) in both containers (first=47)");
    std::string const key_undo = Neuralyzer::TestStochastic::normalizeFailureDedupKey(
            "MoveByEntityIds",
            "undo",
            "[PartitionTransfer] (MoveByEntityIds): FAILED with 1 violation(s):\n"
            "  1. PartitionTransfer('pipe_out_4' -> 'ev_b') left 1 EntityId(s) in both containers (first=47)");
    CHECK(key_a == key_b);
    CHECK(key_a != key_other_cmd);
    CHECK(key_a != key_undo);

    // Embedded JSON arrays inside Cmd(<params_json>) and numeric cell[N] indices must never
    // hijack the extracted contract/checker tag, contractions must stay intact, and scientific
    // notation must normalize uniformly.
    std::string const json_arr_a = Neuralyzer::TestStochastic::normalizeFailureDedupKey(
            "MoveByEntityIds",
            "exec",
            "CommandContractGuard recorded 1 violation(s):\n"
            "  1. [CommandContractGuard afterExecute depth=0] MoveByEntityIds({\"source_key\":\"ev_a\",\"entity_ids\":[12, 47]}): [PartitionTransfer] (MoveByEntityIds): FAILED with 1 violation(s):\n"
            "  1. PartitionTransfer('ev_a' -> 'ev_b') left 1 EntityId(s) in both containers (first=12)");
    std::string const json_arr_b = Neuralyzer::TestStochastic::normalizeFailureDedupKey(
            "MoveByEntityIds",
            "exec",
            "CommandContractGuard recorded 1 violation(s):\n"
            "  1. [CommandContractGuard afterExecute depth=0] MoveByEntityIds({\"source_key\":\"ev_b\",\"entity_ids\":[99, 100, 101]}): [PartitionTransfer] (MoveByEntityIds): FAILED with 1 violation(s):\n"
            "  1. PartitionTransfer('ev_b' -> 'ev_a') left 2 EntityId(s) in both containers (first=99)");
    CHECK(json_arr_a == json_arr_b);
    CHECK(json_arr_a.find("| PartitionTransfer |") != std::string::npos);

    std::string const cell_a = Neuralyzer::TestStochastic::normalizeFailureDedupKey(
            "BuildTensorDesign",
            "parity",
            "TensorDesign cell[14] mismatch: container's value doesn't match -1.25e-05 vs 0.5");
    std::string const cell_b = Neuralyzer::TestStochastic::normalizeFailureDedupKey(
            "BuildTensorDesign",
            "parity",
            "TensorDesign cell[205] mismatch: container's value doesn't match 3.75 vs -42.0");
    CHECK(cell_a == cell_b);
    CHECK(cell_a.find("| Invariant |") != std::string::npos);
    CHECK(cell_a.find("container's value doesn't match <N> vs <N>") != std::string::npos);

    // Multi-line metamorphic verifier headers must skip to the primary violation bullet so
    // distinct Law M1 / M2 / U1..U4 failures do not collapse into one bucket.
    std::string const meta_m1 = Neuralyzer::TestStochastic::normalizeFailureDedupKey(
            "BuildTensorDesign",
            "metamorphic",
            "MetamorphicLineageVerifier FAIL (1 violation(s)):\n"
            "  - TensorDesign Law M1 violation at row=2 when perturbing 4 non-ancestor element(s) in root container EntityId{68}\n");
    std::string const meta_missing = Neuralyzer::TestStochastic::normalizeFailureDedupKey(
            "BuildTensorDesign",
            "metamorphic",
            "MetamorphicLineageVerifier FAIL (1 violation(s)):\n"
            "  - CompiledTensorDesignShadowOp::compile failed\n");
    CHECK(meta_m1 != meta_missing);
    CHECK(meta_m1.find("TensorDesign Law M<N> violation") != std::string::npos);
    CHECK(meta_missing.find("CompiledTensorDesignShadowOp::compile failed") != std::string::npos);

    std::string const unc_u1 = Neuralyzer::TestStochastic::normalizeFailureDedupKey(
            "PropagateUncertainty",
            "metamorphic",
            "[MetamorphicUncertaintyVerifier] FAILED (U1=1, U2=0, U3=0, U4=0):\n"
            "  1. Law U1 zero-noise bound exceeded at row=3\n");
    CHECK(unc_u1.find("| MetamorphicUncertaintyVerifier |") != std::string::npos);
    CHECK(unc_u1.find("Law U<N> zero-noise bound exceeded") != std::string::npos);

    // FuzzCampaignEnv thread resolution & override detection
    CHECK(FuzzCampaignEnv::resolveWorkerThreads(0U, 1000U) >= 1U);
    CHECK(FuzzCampaignEnv::resolveWorkerThreads(0U, 1000U) <= 8U);
    CHECK(FuzzCampaignEnv::resolveWorkerThreads(4U, 2U) == 2U);
    FuzzCampaignEnv threads_env;
    threads_env.max_threads = 1U;
    CHECK(threads_env.isExtendedOrSingleSeedRun(1000U, 52U));

    // DedupFailureCollector: structural deduplication, lowest-seed retention, cap, and ascending sort
    {
        using Neuralyzer::TestStochastic::DedupFailureCollector;
        using Neuralyzer::TestStochastic::ParallelFuzzCampaignConfig;
        using Neuralyzer::TestStochastic::runParallelFuzzCampaign;

        DedupFailureCollector collector(/*max_unique_failures=*/2U);
        CHECK(collector.empty());
        CHECK_FALSE(collector.shouldStop());

        collector.record(50ULL, 7U, "MoveByEntityIds", "exec", "[PartitionTransfer] key 'a' id=50", {"MoveByEntityIds"}, {"s50"});
        collector.record(12ULL, 3U, "MoveByEntityIds", "exec", "[PartitionTransfer] key 'b' id=12", {"MoveByEntityIds"}, {"s12"});
        CHECK(collector.uniqueFailureCount() == 1U);
        CHECK_FALSE(collector.shouldStop());

        collector.record(5ULL, 1U, "RenameData", "undo", "[ContainerRename] mismatch 5", {}, {"s5"});
        CHECK(collector.uniqueFailureCount() == 2U);
        CHECK(collector.shouldStop());

        // Third distinct key past cap is ignored; duplicates of existing keys still count hits
        collector.record(1ULL, 0U, "DeleteData", "exec", "[MonotonicTombstone] extra", {}, {"s1"});
        collector.record(99ULL, 9U, "MoveByEntityIds", "exec", "[PartitionTransfer] key 'c' id=99", {}, {"s99"});

        auto const finalized = collector.finalize();
        REQUIRE(finalized.size() == 2U);
        CHECK(finalized[0].first_seed == 5ULL);
        CHECK(finalized[0].duplicate_hits == 1U);
        CHECK(finalized[1].first_seed == 12ULL);
        CHECK(finalized[1].failing_step == 3U);
        CHECK(finalized[1].duplicate_hits == 3U);
        REQUIRE(finalized[1].failing_seed_trace.size() == 1U);
        CHECK(finalized[1].failing_seed_trace.front() == "s12");

        // Zero-seed campaign invokes neither worker factory nor seed callback
        DedupFailureCollector empty_collector(1U);
        std::atomic<std::size_t> factory_calls{0U};
        std::atomic<std::size_t> seed_calls{0U};
        runParallelFuzzCampaign(
                ParallelFuzzCampaignConfig{
                        .num_seeds = 0U,
                        .start_seed = 100ULL,
                        .num_workers = 4U,
                        .batch_size = 4U,
                        .suite_name = "EmptyCampaign"},
                empty_collector,
                [&](std::size_t const idx) {
                    factory_calls.fetch_add(1U, std::memory_order_relaxed);
                    return idx;
                },
                [&](std::size_t, std::uint64_t) {
                    seed_calls.fetch_add(1U, std::memory_order_relaxed);
                });
        CHECK(factory_calls.load() == 0U);
        CHECK(seed_calls.load() == 0U);

        // Multi-threaded exact-once seed dispatch with non-movable per-worker RAII state
        constexpr std::size_t kTestSeeds = 128U;
        constexpr std::uint64_t kStartSeed = 1000ULL;
        std::array<std::atomic<std::uint32_t>, kTestSeeds> hit_counts{};
        for (auto & c: hit_counts) {
            c.store(0U, std::memory_order_relaxed);
        }
        struct NonMovableWorkerState {
            std::size_t worker_idx = 0U;
            explicit NonMovableWorkerState(std::size_t const idx)
                : worker_idx(idx) {}
            NonMovableWorkerState(NonMovableWorkerState const &) = delete;
            NonMovableWorkerState & operator=(NonMovableWorkerState const &) = delete;
            NonMovableWorkerState(NonMovableWorkerState &&) = delete;
            NonMovableWorkerState & operator=(NonMovableWorkerState &&) = delete;
            ~NonMovableWorkerState() = default;
        };
        DedupFailureCollector coverage_collector(1U);
        std::atomic<bool> bad_worker_or_seed{false};
        runParallelFuzzCampaign(
                ParallelFuzzCampaignConfig{
                        .num_seeds = kTestSeeds,
                        .start_seed = kStartSeed,
                        .num_workers = 4U,
                        .batch_size = 7U,
                        .suite_name = "CoverageCampaign"},
                coverage_collector,
                [](std::size_t const worker_idx) {
                    return NonMovableWorkerState(worker_idx);
                },
                [&](NonMovableWorkerState const & w, std::uint64_t const seed) {
                    if (w.worker_idx >= 4U || seed < kStartSeed) {
                        bad_worker_or_seed.store(true, std::memory_order_relaxed);
                        return;
                    }
                    std::size_t const offset = static_cast<std::size_t>(seed - kStartSeed);
                    if (offset >= kTestSeeds) {
                        bad_worker_or_seed.store(true, std::memory_order_relaxed);
                        return;
                    }
                    hit_counts[offset].fetch_add(1U, std::memory_order_relaxed);
                });
        CHECK_FALSE(bad_worker_or_seed.load());
        CHECK(coverage_collector.empty());
        for (std::size_t i = 0U; i < kTestSeeds; ++i) {
            CHECK(hit_counts[i].load() == 1U);
        }

        // Uncaught exception capture + early stop across workers
        DedupFailureCollector exception_collector(2U);
        runParallelFuzzCampaign(
                ParallelFuzzCampaignConfig{
                        .num_seeds = 64U,
                        .start_seed = 500ULL,
                        .num_workers = 4U,
                        .batch_size = 2U,
                        .suite_name = "ExceptionCampaign"},
                exception_collector,
                [&](std::size_t, std::uint64_t const seed) {
                    if ((seed % 2ULL) == 0ULL) {
                        throw std::runtime_error("boom at seed " + std::to_string(seed));
                    }
                    exception_collector.record(
                            seed, 1U, "CustomVerb", "exec", "[Invariant] odd failure " + std::to_string(seed));
                });
        CHECK(exception_collector.shouldStop());
        auto const ex_failures = exception_collector.finalize();
        REQUIRE(ex_failures.size() == 2U);
        CHECK(ex_failures[0].first_seed < ex_failures[1].first_seed);
        bool saw_uncaught = false;
        for (auto const & f: ex_failures) {
            if (f.failure_report.find("[UncaughtException] boom at seed") != std::string::npos) {
                saw_uncaught = true;
            }
        }
        CHECK(saw_uncaught);
    }

    // ScratchArtifactPool: lazy init, resetForNextSeed, PID-qualified dir, safe move ops, and stale empty-save eviction
    {
        Neuralyzer::TestStochastic::ScratchArtifactPool lazy_pool("lazy_test", /*seed_baseline=*/true);
        CHECK_FALSE(lazy_pool.isInitialized());
        std::uint64_t serial = 1ULL;
        std::string const missing_p = lazy_pool.nonexistentPath(serial);
        CHECK_FALSE(missing_p.empty());
        CHECK_FALSE(lazy_pool.isInitialized());
        CHECK_FALSE(std::filesystem::exists(std::filesystem::path(missing_p).parent_path()));

        // First read of artifacts() materializes directory + baseline fixtures
        REQUIRE(lazy_pool.artifacts().size() == 2U);
        CHECK(lazy_pool.isInitialized());
        auto const lazy_dir = lazy_pool.rootDir();
        REQUIRE(std::filesystem::exists(lazy_dir / "seed_points.csv"));
        REQUIRE(std::filesystem::exists(lazy_dir / "seed_clock_32.bin"));

        // Write an ephemeral file and corrupt/evict baseline seed_points.csv, then verify resetForNextSeed()
        auto const eph_file = lazy_dir / "saved_99.csv";
        {
            std::ofstream ofs(eph_file);
            ofs << "1,2,3\n";
        }
        lazy_pool.recordSavedArtifact(eph_file.string(), "csv", DM_DataType::Points, true);
        auto const base_pts = lazy_dir / "seed_points.csv";
        {
            std::ofstream ofs(base_pts);
            ofs << "corrupted\n";
        }
        lazy_pool.recordSavedArtifact(base_pts.string(), "csv", DM_DataType::Points, false);
        CHECK(lazy_pool.findByPath(base_pts.string()) == nullptr);

        lazy_pool.resetForNextSeed();
        CHECK_FALSE(std::filesystem::exists(eph_file));
        CHECK(lazy_pool.findByPath(eph_file.string()) == nullptr);
        REQUIRE(lazy_pool.artifacts().size() == 2U);
        CHECK(lazy_pool.findByPath(base_pts.string()) != nullptr);
        REQUIRE(std::filesystem::exists(base_pts));
        {
            std::ifstream ifs(base_pts);
            std::string first_line;
            std::getline(ifs, first_line);
            CHECK(first_line == "0,1.5,2.5");
        }
        lazy_pool.cleanup();
        CHECK_FALSE(std::filesystem::exists(lazy_dir));

        Neuralyzer::TestStochastic::ScratchArtifactPool pool_a("move_test_a", /*seed_baseline=*/false);
        CHECK_FALSE(pool_a.isInitialized());
        auto const dir_a = pool_a.rootDir();
        CHECK(pool_a.isInitialized());
        REQUIRE_FALSE(dir_a.empty());
        CHECK(dir_a.filename().string().find("_p") != std::string::npos);
        CHECK(std::filesystem::exists(dir_a));

        std::string const fake_csv = (dir_a / "saved_1.csv").string();
        pool_a.recordSavedArtifact(fake_csv, "csv", DM_DataType::Points, /*container_has_rows=*/true);
        REQUIRE(pool_a.findByPath(fake_csv) != nullptr);
        pool_a.recordSavedArtifact(fake_csv, "csv", DM_DataType::Points, /*container_has_rows=*/false);
        CHECK(pool_a.findByPath(fake_csv) == nullptr);

        Neuralyzer::TestStochastic::ScratchArtifactPool pool_b(std::move(pool_a));
        CHECK(pool_a.rootDir().empty());// NOLINT(bugprone-use-after-move)
        CHECK(pool_b.rootDir() == dir_a);
        CHECK(std::filesystem::exists(dir_a));

        Neuralyzer::TestStochastic::ScratchArtifactPool pool_c("move_test_c", /*seed_baseline=*/false);
        auto const dir_c = pool_c.rootDir();
        REQUIRE(std::filesystem::exists(dir_c));
        pool_c = std::move(pool_b);
        CHECK(pool_b.rootDir().empty());// NOLINT(bugprone-use-after-move)
        CHECK_FALSE(std::filesystem::exists(dir_c));
        CHECK(pool_c.rootDir() == dir_a);
        pool_c.cleanup();
        CHECK(pool_c.rootDir().empty());
        CHECK_FALSE(std::filesystem::exists(dir_a));
    }

    // FuzzRng UB-safe float-to-integer clamping and inverted/degenerate range guards
    {
        using Neuralyzer::TestStochastic::clampFiniteToInt64;
        using Neuralyzer::TestStochastic::finiteAbsModUint32;
        using Neuralyzer::TestStochastic::randomInt64;
        using Neuralyzer::TestStochastic::randomShortInterval;
        using Neuralyzer::TestStochastic::roundFiniteToInt64Clamped;

        CHECK(clampFiniteToInt64(1e38, -50, 50, 0) == 50);
        CHECK(clampFiniteToInt64(-9223372036854775808.0, 0, 64, 7) == 0);
        CHECK(clampFiniteToInt64(std::numeric_limits<double>::quiet_NaN(), -5, 5, 3) == 3);
        CHECK(roundFiniteToInt64Clamped(1e30, -2, 64, -1) == 64);
        CHECK(roundFiniteToInt64Clamped(-std::numeric_limits<double>::infinity(), -2, 64, -1) == -1);
        CHECK(finiteAbsModUint32(3.4e38, 32U) < 32U);
        CHECK(finiteAbsModUint32(-9223372036854775808.0, 41U) < 41U);
        CHECK(finiteAbsModUint32(std::numeric_limits<double>::quiet_NaN(), 16U, 5U) == 5U);

        std::mt19937_64 edge_rng(77ULL);// NOLINT(cert-msc51-cpp)
        std::int64_t const v = randomInt64(edge_rng, 10, 2);
        CHECK(v >= 2);
        CHECK(v <= 10);
        auto const degenerate = randomShortInterval(edge_rng, 0, -5);
        CHECK(degenerate.start == TimeFrameIndex{0});
        CHECK(degenerate.end == TimeFrameIndex{0});
    }
}

TEST_CASE("ShadowOracle - Law A2 RenameData/RenameTimeFrame commutativity, key history, & lazy TensorDesign immunity",
          "[entity][oracle_v2][command_fuzzer][law_a2]") {
    using Neuralyzer::Entity::OracleV2::CommandContractGuard;

    registerAllCommandLibraries();

    auto dm = std::make_shared<DataManager>();
    {
        commands::CommandGuard const seed_guard;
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

        auto events = std::make_shared<DigitalEventSeries>(
                std::vector<TimeFrameIndex>{TimeFrameIndex{1}, TimeFrameIndex{3}, TimeFrameIndex{5}});
        dm->setData("ev_rows", events, TimeKey("time"));

        Neuralyzer::TensorDesign::DesignSpec spec;
        spec.tensor_key = "designed_tensor";
        spec.output_time_key = "time";
        spec.row_source = {
                .kind = Neuralyzer::TensorDesign::RowSourceKind::DataContainer,
                .data_key = "ev_rows"};
        spec.columns.push_back(Neuralyzer::TensorDesign::ColumnSpec{
                .name = "ana_at_event",
                .source_key = "ana_src"});
        REQUIRE(Neuralyzer::TensorDesign::populateDataManager(*dm, spec));
    }

    EntityId const ana_cid = dm->resolveDataKey("ana_src");
    EntityId const ev_cid = dm->resolveDataKey("ev_rows");
    EntityId const tensor_cid = dm->resolveDataKey("designed_tensor");
    REQUIRE(ana_cid.isValid());
    REQUIRE(ev_cid.isValid());
    REQUIRE(tensor_cid.isValid());

    auto tensor_before = dm->getData<TensorData>("designed_tensor");
    REQUIRE(tensor_before != nullptr);
    std::vector<float> const baseline_col = tensor_before->getColumn("ana_at_event");
    REQUIRE(baseline_col == std::vector<float>{20.0f, 40.0f, 60.0f});

    CommandContractGuard guard;
    commands::CommandContext ctx;
    ctx.data_manager = dm;
    ctx.observer = &guard;

    std::vector<std::unique_ptr<commands::ICommand>> undo_stack;
    auto dispatch_and_verify = [&](std::string const & cmd_name,
                                   std::string const & json,
                                   bool const expect_success) {
        auto seq_res = dispatchSingleViaSequence(cmd_name, json, ctx);
        CHECK(seq_res.result.success == expect_success);
        INFO(guard.formatViolations());
        REQUIRE(guard.ok());
        REQUIRE(Neuralyzer::Entity::validateEntityInvariants(*dm).ok());
        if (seq_res.result.success && !seq_res.executed_commands.empty()) {
            undo_stack.push_back(std::move(seq_res.executed_commands.front()));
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
    {
        commands::CommandGuard const rev_guard;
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
    }
    CHECK(tensor_after->getColumn("ana_at_event") == std::vector<float>{200.0f, 400.0f, 600.0f});

    while (!undo_stack.empty()) {
        auto top = std::move(undo_stack.back());
        undo_stack.pop_back();
        REQUIRE(commands::undoCommand(*top, ctx).success);
        INFO(guard.formatViolations());
        REQUIRE(guard.ok());
        REQUIRE(Neuralyzer::Entity::validateEntityInvariants(*dm).ok());
    }

    CHECK(dm->resolveDataKey("ana_src") == ana_cid);
    CHECK(dm->resolveDataKey("ev_rows") == ev_cid);
    CHECK(dm->resolveDataKey("designed_tensor") == tensor_cid);
    CHECK(dm->hasTime(TimeKey("time")));
}

TEST_CASE("ShadowOracle - Template variables, interval split/coalesce, self-copy, clock overwrite, & MoveByTimeRange collision undo",
          "[entity][oracle_v2][command_fuzzer][time_range]") {
    using Neuralyzer::Entity::OracleV2::CommandContractGuard;

    registerAllCommandLibraries();

    auto dm = std::make_shared<DataManager>();
    auto base_tf = std::make_shared<TimeFrame>(
            std::vector<int>{0, 10, 20, 30, 40, 50, 60, 70, 80, 90, 100});
    std::shared_ptr<LineData> lines;
    std::shared_ptr<DigitalEventSeries> ev_src;
    std::shared_ptr<DigitalEventSeries> ev_dst;
    {
        commands::CommandGuard const seed_guard;
        REQUIRE(dm->setTime(TimeKey("time"), base_tf, /*overwrite=*/true));

        auto lb = LineData::builder();
        lb.append(TimeFrameIndex{3}, Line2D({1.0f, 2.0f}, {3.0f, 4.0f}));
        lb.append(TimeFrameIndex{5}, Line2D({5.0f, 6.0f}, {7.0f, 8.0f}));
        lines = std::move(lb).build();
        dm->setData("lines_a", lines, TimeKey("time"));

        ev_src = std::make_shared<DigitalEventSeries>(
                std::vector<TimeFrameIndex>{TimeFrameIndex{2}, TimeFrameIndex{4}, TimeFrameIndex{6}});
        ev_dst = std::make_shared<DigitalEventSeries>(
                std::vector<TimeFrameIndex>{TimeFrameIndex{4}});
        dm->setData("ev_src", ev_src, TimeKey("time"));
        dm->setData("ev_dst", ev_dst, TimeKey("time"));

        auto iv_ovl = DigitalIntervalSeries::createOverlapping(
                std::vector<TimeFrameInterval>{
                        TimeFrameInterval{TimeFrameIndex{1}, TimeFrameIndex{7}},
                        TimeFrameInterval{TimeFrameIndex{3}, TimeFrameIndex{9}}},
                base_tf);
        dm->setData("iv_ovl", iv_ovl, TimeKey("time"));
    }

    TimeController tc;
    tc.setCurrentTime(TimeFrameIndex{2}, base_tf);

    CommandContractGuard guard;
    commands::CommandContext ctx;
    ctx.data_manager = dm;
    ctx.time_controller = &tc;
    ctx.observer = &guard;

    auto run_step = [&](std::string const & cmd_name,
                        std::string const & raw_json,
                        bool const expect_success) -> std::unique_ptr<commands::ICommand> {
        ctx.runtime_variables["current_frame"] =
                std::to_string(tc.currentTimeIndex().getValue());
        auto seq_res = dispatchSingleViaSequence(cmd_name, raw_json, ctx);
        INFO("Command " << cmd_name << "(" << raw_json << ") error=" << seq_res.result.error_message);
        REQUIRE(seq_res.result.success == expect_success);
        INFO(guard.formatViolations());
        REQUIRE(guard.ok());
        REQUIRE(Neuralyzer::Entity::validateEntityInvariants(*dm).ok());
        if (seq_res.executed_commands.empty()) {
            return nullptr;
        }
        return std::move(seq_res.executed_commands.front());
    };

    // 0. RenameTimeFrame("time" -> "master_clk") so AddInterval create_if_missing exercises non-"time" clock fallback!
    (void) run_step(
            "RenameTimeFrame",
            R"({"old_time_key":"time","new_time_key":"master_clk"})",
            /*expect_success=*/true);

    // 1. AdvanceFrame moves TimeController from 2 -> 8 (Bucket 0), empowering ${mark_frame}..${current_frame}
    ctx.runtime_variables["mark_frame"] = "2";
    (void) run_step("AdvanceFrame", R"({"delta":6})", /*expect_success=*/true);
    CHECK(tc.currentTimeIndex() == TimeFrameIndex{8});

    // 2. AddInterval with create_if_missing=true via executeSequence ${mark_frame}..${current_frame} substitution -> PureMint [2, 8]
    (void) run_step(
            "AddInterval",
            R"({"interval_key":"iv_dis","start_frame":"${mark_frame}","end_frame":"${current_frame}","create_if_missing":true})",
            /*expect_success=*/true);
    auto iv_dis = dm->getData<DigitalIntervalSeries>("iv_dis");
    REQUIRE(iv_dis != nullptr);
    CHECK(iv_dis->size() == 1U);

    // Failure-atomicity checks on AddInterval: inverted range and incompatible existing key ("lines_a")
    (void) run_step(
            "AddInterval",
            R"({"interval_key":"iv_never_created","start_frame":9,"end_frame":3,"create_if_missing":true})",
            /*expect_success=*/false);
    CHECK_FALSE(dm->hasData("iv_never_created"));
    (void) run_step(
            "AddInterval",
            R"({"interval_key":"lines_a","start_frame":1,"end_frame":4,"create_if_missing":true})",
            /*expect_success=*/false);

    // 3. SetEventAtTime(t=5, false) splits [2, 8] -> [2, 4] and [6, 8]; FlipEventAtTime(t=5) coalesces back -> [2, 8]
    (void) run_step(
            "SetEventAtTime",
            R"({"data_key":"iv_dis","time":5,"event":false})",
            /*expect_success=*/true);
    CHECK(iv_dis->size() == 2U);
    (void) run_step("FlipEventAtTime", R"({"data_key":"iv_dis","time":5})", /*expect_success=*/true);
    CHECK(iv_dis->size() == 1U);

    // Overlapping DigitalIntervalSeries must reject SetEventAtTime & FlipEventAtTime failure-atomically!
    (void) run_step(
            "SetEventAtTime",
            R"({"data_key":"iv_ovl","time":4,"event":false})",
            /*expect_success=*/false);
    (void) run_step(
            "FlipEventAtTime",
            R"({"data_key":"iv_ovl","time":4})",
            /*expect_success=*/false);

    // 4. CopyByTimeRange self-copy + ChangeImageSize + ClearLineDataAtTime
    (void) run_step(
            "CopyByTimeRange",
            R"({"source_key":"lines_a","destination_key":"lines_a","start_frame":0,"end_frame":10})",
            /*expect_success=*/true);
    CHECK(lines->getTotalEntryCount() == 4U);
    (void) run_step(
            "ChangeImageSize",
            R"({"data_key":"lines_a","width":64,"height":64,"original_width":32,"original_height":32})",
            /*expect_success=*/true);
    (void) run_step(
            "ClearLineDataAtTime",
            R"({"data_key":"lines_a","time":3})",
            /*expect_success=*/true);
    CHECK(lines->getTotalEntryCount() == 2U);

    // 5. UpsampleTimeFrame: new clock -> PureMint; overwrite=false collision -> atomic fail; overwrite=true -> InPlaceValueMutation
    (void) run_step(
            "UpsampleTimeFrame",
            R"({"source_time_key":"master_clk","output_time_key":"up_clk","upsampling_factor":2,"overwrite":false})",
            /*expect_success=*/true);
    EntityId const up_clk_id = dm->resolveTimeKey(TimeKey("up_clk"));
    REQUIRE(up_clk_id.isValid());
    (void) run_step(
            "UpsampleTimeFrame",
            R"({"source_time_key":"master_clk","output_time_key":"up_clk","upsampling_factor":3,"overwrite":false})",
            /*expect_success=*/false);
    (void) run_step(
            "UpsampleTimeFrame",
            R"({"source_time_key":"master_clk","output_time_key":"up_clk","upsampling_factor":3,"overwrite":true})",
            /*expect_success=*/true);
    CHECK(dm->resolveTimeKey(TimeKey("up_clk")) == up_clk_id);

    // 6. MoveByTimeRange with DigitalEventSeries collision at t=4 + RenameData + undoCommand() refreshing live alias!
    EntityId const ev_dst_pre_t4 = ev_dst->getStoredEntityId(0);
    auto move_cmd = run_step(
            "MoveByTimeRange",
            R"({"source_key":"ev_src","destination_key":"ev_dst","start_frame":0,"end_frame":10})",
            /*expect_success=*/true);
    REQUIRE(move_cmd != nullptr);
    CHECK(ev_src->size() == 1U);
    CHECK(ev_dst->size() == 3U);

    (void) run_step(
            "RenameData",
            R"({"old_key":"ev_src","new_key":"ev_src_renamed"})",
            /*expect_success=*/true);

    // undoCommand() notifies CommandContractGuard, which resolves ev_src's renamed ContainerEntity alias automatically!
    REQUIRE(commands::undoCommand(*move_cmd, ctx).success);
    INFO(guard.formatViolations());
    REQUIRE(guard.ok());
    CHECK(ev_src->size() == 3U);
    REQUIRE(ev_dst->size() == 1U);
    CHECK(ev_dst->getStoredEntityId(0) == ev_dst_pre_t4);
}

TEST_CASE("ShadowOracle - SynthesizeData companion clocks, SaveData -> LoadData round-trips, Mode 3 overwrite undo, & RAII /tmp cleanup",
          "[entity][oracle_v2][command_fuzzer][persistence]") {
    using Neuralyzer::Entity::OracleV2::CommandContractGuard;
    using Neuralyzer::TestStochastic::ScratchArtifactPool;

    registerAllCommandLibraries();

    std::filesystem::path pool_dir_copy;
    {
        ScratchArtifactPool pool("unit_scratch");
        pool_dir_copy = pool.rootDir();
        REQUIRE(std::filesystem::exists(pool_dir_copy));

        auto dm = std::make_shared<DataManager>();
        {
            commands::CommandGuard const seed_guard;
            auto base_tf = std::make_shared<TimeFrame>(
                    std::vector<int>{0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10,
                                     11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21,
                                     22, 23, 24, 25, 26, 27, 28, 29, 30, 31});
            REQUIRE(dm->setTime(TimeKey("time"), base_tf, /*overwrite=*/true));
        }

        CommandContractGuard guard;
        commands::CommandContext ctx;
        ctx.data_manager = dm;
        ctx.observer = &guard;

        auto run_step = [&](std::string const & cmd_name,
                            std::string const & json,
                            bool const expect_success) -> std::unique_ptr<commands::ICommand> {
            auto seq_res = dispatchSingleViaSequence(cmd_name, json, ctx);
            INFO("Command " << cmd_name << "(" << json << ") error=" << seq_res.result.error_message);
            REQUIRE(seq_res.result.success == expect_success);
            INFO(guard.formatViolations());
            REQUIRE(guard.ok());
            REQUIRE(Neuralyzer::Entity::validateEntityInvariants(*dm).ok());
            if (seq_res.executed_commands.empty()) {
                return nullptr;
            }
            return std::move(seq_res.executed_commands.front());
        };

        // 1. SynthesizeData: SineWave with create_new companion TimeFrame -> PureMint; colliding create_new -> atomic fail
        (void) run_step(
                "SynthesizeData",
                R"({"output_key":"sine_rate","generator_name":"SineWave","output_type":"AnalogTimeSeries","parameters":{"num_samples":16,"amplitude":1.0,"num_cycles":2.0,"dc_offset":1.5},"time_key":"sine_clk","time_frame_mode":"create_new"})",
                /*expect_success=*/true);
        REQUIRE(dm->hasTime(TimeKey("sine_clk")));

        (void) run_step(
                "SynthesizeData",
                R"({"output_key":"should_not_exist","generator_name":"SineWave","output_type":"AnalogTimeSeries","parameters":{"num_samples":16},"time_key":"sine_clk","time_frame_mode":"create_new"})",
                /*expect_success=*/false);
        CHECK_FALSE(dm->hasData("should_not_exist"));

        // 2. SynthesizeData: MovingPoint TaggedUnion Brownian motion on existing "time" clock -> PureMint
        (void) run_step(
                "SynthesizeData",
                R"({"output_key":"synth_pts","generator_name":"MovingPoint","output_type":"PointData","parameters":{"start_x":10.0,"start_y":20.0,"num_frames":8,"motion":{"model":"BrownianMotionParams","diffusion":1.5,"seed":7}},"time_key":"time","time_frame_mode":"use_existing"})",
                /*expect_success=*/true);
        auto synth_pts = dm->getData<PointData>("synth_pts");
        REQUIRE(synth_pts != nullptr);
        CHECK(synth_pts->getTotalEntryCount() == 8U);

        // 3. SaveData exports "synth_pts" to scratch CSV (Bucket 0 IdentityInvariant)
        std::string const csv_path = (pool.rootDir() / "synth_pts_export.csv").string();
        (void) run_step(
                "SaveData",
                std::string{R"({"data_key":"synth_pts","format":"csv","path":")"} + csv_path +
                        R"(","format_options":{"delimiter":",","has_header":false},"backup_existing":true})",
                /*expect_success=*/true);
        REQUIRE(std::filesystem::exists(csv_path));

        // 4. LoadData onto fresh key ("loaded_fresh") -> PureMint, then undoCommand() -> MonotonicTombstone
        auto load_fresh_cmd = run_step(
                "LoadData",
                std::string{R"({"data_key":"loaded_fresh","data_type":"PointData","filepath":")"} +
                        csv_path +
                        R"(","format":"csv","format_options":{"delimiter":","},"time_key":"time"})",
                /*expect_success=*/true);
        REQUIRE(load_fresh_cmd != nullptr);
        REQUIRE(dm->getData<PointData>("loaded_fresh") != nullptr);
        CHECK(dm->getData<PointData>("loaded_fresh")->getTotalEntryCount() == 8U);

        REQUIRE(commands::undoCommand(*load_fresh_cmd, ctx).success);
        INFO(guard.formatViolations());
        REQUIRE(guard.ok());
        CHECK_FALSE(dm->hasData("loaded_fresh"));

        // 5. LoadData overwriting existing "sine_rate" AnalogTimeSeries with PointData -> Mode 3 DerivedTransformMapping,
        //    then undoCommand() restores "sine_rate" AnalogTimeSeries!
        std::string const seed_pts_csv = pool.artifacts()[0].filepath;
        auto load_overwrite_cmd = run_step(
                "LoadData",
                std::string{R"({"data_key":"sine_rate","data_type":"PointData","filepath":")"} +
                        seed_pts_csv +
                        R"(","format":"csv","format_options":{"delimiter":","},"time_key":"time"})",
                /*expect_success=*/true);
        REQUIRE(load_overwrite_cmd != nullptr);
        CHECK(dm->getType("sine_rate") == DM_DataType::Points);

        REQUIRE(commands::undoCommand(*load_overwrite_cmd, ctx).success);
        INFO(guard.formatViolations());
        REQUIRE(guard.ok());
        CHECK(dm->getType("sine_rate") == DM_DataType::Analog);
        REQUIRE(dm->getData<AnalogTimeSeries>("sine_rate") != nullptr);
        CHECK(dm->getData<AnalogTimeSeries>("sine_rate")->getNumSamples() == 16U);

        // 6. LoadData loading a TimeFrame ("loaded_clk") -> PureMint on SingleClock, then undoCommand() -> MonotonicTombstone
        std::string const seed_clk_bin = pool.artifacts()[1].filepath;
        auto load_clk_cmd = run_step(
                "LoadData",
                std::string{R"({"data_key":"loaded_clk","data_type":"TimeFrame","filepath":")"} +
                        seed_clk_bin + R"(","format":"uint16_length","overwrite":false})",
                /*expect_success=*/true);
        REQUIRE(load_clk_cmd != nullptr);
        REQUIRE(dm->hasTime(TimeKey("loaded_clk")));

        REQUIRE(commands::undoCommand(*load_clk_cmd, ctx).success);
        INFO(guard.formatViolations());
        REQUIRE(guard.ok());
        CHECK_FALSE(dm->hasTime(TimeKey("loaded_clk")));
    }

    // RAII ScratchArtifactPool destructor must have removed the entire scratch directory tree
    CHECK_FALSE(std::filesystem::exists(pool_dir_copy));
}

TEST_CASE("ShadowOracle - ICommandObserver/CommandObserverHub, RunTransformsV2Pipeline*, and compositional ForEachKey verification",
          "[entity][oracle_v2][command_fuzzer][observer][transforms_v2][foreach]") {
    using Neuralyzer::Entity::OracleV2::CommandContractGuard;
    using Neuralyzer::Entity::OracleV2::synthesizeScratchPipeline;
    using Neuralyzer::TestStochastic::ScratchArtifactPool;
    using Neuralyzer::Transforms::V2::Examples::PipelineDescriptor;
    using Neuralyzer::Transforms::V2::Examples::PipelineMetadata;
    using Neuralyzer::Transforms::V2::Examples::PipelineStepDescriptor;
    using Neuralyzer::Transforms::V2::Examples::savePipelineToFile;

    registerAllCommandLibraries();

    struct DepthCounterObserver final : commands::ICommandObserver {
        std::size_t top_exec = 0;
        std::size_t nested_exec = 0;
        std::size_t top_undo = 0;
        std::size_t nested_undo = 0;

        void afterExecute(
                commands::CommandDispatchInfo const & info,
                commands::ICommand const & /*command*/,
                commands::CommandResult const & /*result*/,
                commands::CommandContext const & /*ctx*/) override {
            if (info.nesting_depth == 0U) {
                ++top_exec;
            } else {
                ++nested_exec;
            }
        }

        void afterUndo(
                commands::CommandDispatchInfo const & info,
                commands::ICommand const & /*command*/,
                commands::CommandResult const & /*result*/,
                commands::CommandContext const & /*ctx*/) override {
            if (info.nesting_depth == 0U) {
                ++top_undo;
            } else {
                ++nested_undo;
            }
        }
    };

    ScratchArtifactPool pool("transforms_foreach");
    auto dm = std::make_shared<DataManager>();
    auto base_tf = std::make_shared<TimeFrame>(
            std::vector<int>{0, 10, 20, 30, 40, 50, 60, 70, 80, 90, 100});
    auto other_tf = std::make_shared<TimeFrame>(std::vector<int>{0, 5, 10, 15, 20});

    EntityId line_t2_preserved_id{0};
    EntityId line_t5_overwritten_id{0};
    EntityId merged_target_cid{0};
    {
        commands::CommandGuard const seed_guard;
        REQUIRE(dm->setTime(TimeKey("time"), base_tf, /*overwrite=*/true));
        REQUIRE(dm->setTime(TimeKey("other_clk"), other_tf, /*overwrite=*/false));

        auto mb = MaskData::builder();
        mb.append(
                TimeFrameIndex{2},
                Mask2D{std::vector<std::uint32_t>{1U, 2U}, std::vector<std::uint32_t>{1U, 1U}});
        mb.append(
                TimeFrameIndex{5},
                Mask2D{std::vector<std::uint32_t>{2U, 3U, 4U},
                       std::vector<std::uint32_t>{2U, 2U, 2U}});
        auto masks = std::move(mb).build();
        dm->setData("masks_in", masks, TimeKey("time"));

        auto lines_in_b = LineData::builder();
        lines_in_b.append(TimeFrameIndex{2}, Line2D({0.0f, 4.0f}, {0.0f, 3.0f}));
        lines_in_b.append(TimeFrameIndex{5}, Line2D({1.0f, 9.0f}, {2.0f, 8.0f}));
        auto lines_in = std::move(lines_in_b).build();
        dm->setData("lines_in", lines_in, TimeKey("time"));

        // Existing merge target with LoadedFromFile origin to verify mergeOverwriteData preserves ContainerOrigin!
        auto merge_target_b = LineData::builder();
        merge_target_b.append(TimeFrameIndex{2}, Line2D({10.0f, 11.0f}, {10.0f, 11.0f}));
        merge_target_b.append(TimeFrameIndex{5}, Line2D({20.0f, 21.0f}, {20.0f, 21.0f}));
        auto merge_target = std::move(merge_target_b).build();
        auto const w_res = dm->writeData(
                "lines_merged",
                merge_target,
                TimeKey("time"),
                ContainerWriteOptions{
                        .mode = ContainerWriteMode::NewContainer,
                        .origin = ContainerOrigin::LoadedFromFile});
        REQUIRE(w_res.ok());
        merged_target_cid = w_res.container_id;
        line_t2_preserved_id = *dm->getData<LineData>("lines_merged")
                                        ->getEntityIdsAtTime(
                                                base_tf->getTimeAtIndex(TimeFrameIndex{2}))
                                        .begin();
        line_t5_overwritten_id = *dm->getData<LineData>("lines_merged")
                                          ->getEntityIdsAtTime(
                                                  base_tf->getTimeAtIndex(TimeFrameIndex{5}))
                                          .begin();

        auto cross_clk_b = LineData::builder();
        cross_clk_b.append(TimeFrameIndex{1}, Line2D({1.0f, 2.0f}, {1.0f, 2.0f}));
        auto cross_clk_lines = std::move(cross_clk_b).build();
        dm->setData("lines_other_clk", cross_clk_lines, TimeKey("other_clk"));

        auto pts_existing_b = PointData::builder();
        pts_existing_b.append(TimeFrameIndex{2}, Point2D<float>{3.0f, 4.0f});
        auto pts_existing = std::move(pts_existing_b).build();
        dm->setData("pts_existing", pts_existing, TimeKey("time"));
    }

    // Write deterministic Line2D -> Line2D ("FlipLineBase") pipeline
    std::string const line_pipe_path = (pool.rootDir() / "flip_line.json").string();
    {
        PipelineDescriptor d;
        PipelineMetadata meta;
        meta.name = "FlipLine";
        meta.version = "1.0";
        d.metadata = std::move(meta);
        PipelineStepDescriptor step;
        step.step_id = "flip";
        step.transform_name = "FlipLineBase";
        d.steps.push_back(std::move(step));
        REQUIRE(savePipelineToFile(line_pipe_path, d));
    }

    std::mt19937_64 synth_rng(0x53D01234ULL);// NOLINT(cert-msc51-cpp,cert-msc32-c)
    std::uint64_t synth_serial = 1ULL;
    auto const synth_mask_pipe = synthesizeScratchPipeline(
            DM_DataType::Mask, *dm, pool, synth_rng, synth_serial, false);
    REQUIRE_FALSE(synth_mask_pipe.pipeline_filepath.empty());
    REQUIRE(std::filesystem::exists(synth_mask_pipe.pipeline_filepath));

    TimeController tc;
    tc.setCurrentTime(TimeFrameIndex{5}, base_tf);

    CommandContractGuard contract_guard;
    DepthCounterObserver depth_counter;
    commands::CommandObserverHub hub;
    hub.addObserver(&contract_guard);
    hub.addObserver(&depth_counter);

    commands::CommandRecorder recorder;
    hub.addObserver(&recorder);
    commands::CommandContext ctx;
    ctx.data_manager = dm;
    ctx.time_controller = &tc;
    ctx.observer = &hub;
    ctx.runtime_variables["current_frame"] = "5";

    // 1. RunTransformsV2Pipeline: fresh output_key -> Bucket 6 DerivedTransformMapping
    {
        auto const res = dispatchSingleViaSequence(
                "RunTransformsV2Pipeline",
                std::string{R"({"input_key":"lines_in","output_key":"lines_derived","pipeline_path":")"} +
                        line_pipe_path + "\"}",
                ctx);
        REQUIRE(res.result.success);
        INFO(contract_guard.formatViolations());
        REQUIRE(contract_guard.ok());
        REQUIRE(dm->getData<LineData>("lines_derived") != nullptr);
        CHECK(dm->getData<LineData>("lines_derived")->getTotalEntryCount() == 2U);
    }

    // 2. RunTransformsV2Pipeline: Mode 3 WholesaleReplacement on existing "lines_derived" AND self-key ("lines_derived" -> "lines_derived")
    EntityId const first_derived_cid = dm->resolveDataKey("lines_derived");
    {
        auto const res = dispatchSingleViaSequence(
                "RunTransformsV2Pipeline",
                std::string{R"({"input_key":"lines_derived","output_key":"lines_derived","pipeline_path":")"} +
                        line_pipe_path + "\"}",
                ctx);
        REQUIRE(res.result.success);
        INFO(contract_guard.formatViolations());
        REQUIRE(contract_guard.ok());
        CHECK(dm->resolveDataKey("lines_derived") != first_derived_cid);
        CHECK_FALSE(dm->getEntityRegistry()->isAlive(first_derived_cid));
    }

    // 3. RunTransformsV2Pipeline: wrong-type existing output_key ("pts_existing") -> failure-atomic Bucket 0
    {
        auto const res = dispatchSingleViaSequence(
                "RunTransformsV2Pipeline",
                std::string{R"({"input_key":"lines_in","output_key":"pts_existing","pipeline_path":")"} +
                        line_pipe_path + "\"}",
                ctx);
        CHECK_FALSE(res.result.success);
        INFO(contract_guard.formatViolations());
        REQUIRE(contract_guard.ok());
    }

    // 4. RunTransformsV2PipelineAtTime: "${current_frame}" (t=5) into existing "lines_merged" -> Bucket 5 CoalesceOrBranch!
    //    Frame t=2 EntityId and ContainerOrigin::LoadedFromFile MUST stay intact, while old t=5 EntityId is tombstoned!
    {
        auto const res = dispatchSingleViaSequence(
                "RunTransformsV2PipelineAtTime",
                std::string{R"({"input_key":"lines_in","output_key":"lines_merged","time":"${current_frame}","pipeline_path":")"} +
                        line_pipe_path + "\"}",
                ctx);
        REQUIRE(res.result.success);
        INFO(contract_guard.formatViolations());
        REQUIRE(contract_guard.ok());

        EntityRegistry const * reg = dm->getEntityRegistry();
        CHECK(dm->resolveDataKey("lines_merged") == merged_target_cid);
        CHECK(reg->containerOrigin(merged_target_cid) == ContainerOrigin::LoadedFromFile);
        CHECK(reg->isAlive(line_t2_preserved_id));
        CHECK_FALSE(reg->isAlive(line_t5_overwritten_id));
    }

    // 5. RunTransformsV2PipelineAtTime: cross-clock existing output_key ("lines_other_clk") -> failure-atomic Bucket 0!
    {
        auto const res = dispatchSingleViaSequence(
                "RunTransformsV2PipelineAtTime",
                std::string{R"({"input_key":"lines_in","output_key":"lines_other_clk","time":1,"pipeline_path":")"} +
                        line_pipe_path + "\"}",
                ctx);
        CHECK_FALSE(res.result.success);
        INFO(contract_guard.formatViolations());
        REQUIRE(contract_guard.ok());
    }

    // 6. Compositional ForEachKey:
    //    (a) Multi-item RunTransformsV2Pipeline across ["lines_in", "lines_merged"]
    //    (b) Multi-item undoable RenameData across ["lines_in_batch", "lines_merged_batch"] + undoCommand()!
    //    Verify CommandRecorder records ONLY top-level ForEachKey (nesting_depth == 0) while
    //    CommandObserverHub + CommandContractGuard observe and verify every nested leaf command (nesting_depth == 1)!
    std::size_t const recorded_before_foreach = recorder.size();
    std::size_t const nested_before_foreach = depth_counter.nested_exec;
    {
        std::string const fe_pipe_json =
                std::string{R"({"items":["lines_in","lines_merged"],"variable":"src","commands":[{"command_name":"RunTransformsV2Pipeline","parameters":{"input_key":"${src}","output_key":"${src}_batch","pipeline_path":")"} +
                line_pipe_path + R"("}}]})";
        auto const res = dispatchSingleViaSequence("ForEachKey", fe_pipe_json, ctx);
        REQUIRE(res.result.success);
        INFO(contract_guard.formatViolations());
        REQUIRE(contract_guard.ok());
        CHECK(dm->hasData("lines_in_batch"));
        CHECK(dm->hasData("lines_merged_batch"));
        CHECK(recorder.size() == recorded_before_foreach + 1U);
        CHECK(recorder.trace().back().command_name == "ForEachKey");
        CHECK(depth_counter.nested_exec == nested_before_foreach + 2U);
    }

    {
        std::string const fe_rename_json =
                R"({"items":["lines_in_batch","lines_merged_batch"],"variable":"k","commands":[{"command_name":"RenameData","parameters":{"old_key":"${k}","new_key":"${k}_ren"}}]})";
        auto seq_res = dispatchSingleViaSequence("ForEachKey", fe_rename_json, ctx);
        REQUIRE(seq_res.result.success);
        INFO(contract_guard.formatViolations());
        REQUIRE(contract_guard.ok());
        CHECK(dm->hasData("lines_in_batch_ren"));
        CHECK(dm->hasData("lines_merged_batch_ren"));

        REQUIRE_FALSE(seq_res.executed_commands.empty());
        auto foreach_cmd = std::move(seq_res.executed_commands.front());
        REQUIRE(foreach_cmd->isUndoable());

        std::size_t const nested_undo_before = depth_counter.nested_undo;
        REQUIRE(commands::undoCommand(*foreach_cmd, ctx).success);
        INFO(contract_guard.formatViolations());
        REQUIRE(contract_guard.ok());
        CHECK(depth_counter.nested_undo == nested_undo_before + 2U);
        CHECK(dm->hasData("lines_in_batch"));
        CHECK(dm->hasData("lines_merged_batch"));
        CHECK_FALSE(dm->hasData("lines_in_batch_ren"));
    }

    // Relative-time DigitalEventSeries output (NormalizeDigitalEventSeriesRelative) borrows upstream
    // event EntityIds (`is_owning == false`) without stealing ownership or tombstoning them on DeleteData
    {
        auto ev_src = std::make_shared<DigitalEventSeries>(
                std::vector<TimeFrameIndex>{TimeFrameIndex{3}, TimeFrameIndex{7}});
        dm->setData<DigitalEventSeries>("events_abs", ev_src, TimeKey("time"));
        EntityId const upstream_ev0 = ev_src->getStoredEntityId(0);
        REQUIRE(upstream_ev0.isValid());

        std::string const rel_pipe_path = (pool.rootDir() / "rel_events_pipe.json").string();
        PipelineDescriptor rel_desc;
        PipelineMetadata rel_meta;
        rel_meta.name = "NormalizeEventsRel";
        rel_meta.version = "1.0";
        rel_desc.metadata = std::move(rel_meta);
        PipelineStepDescriptor rel_step;
        rel_step.step_id = "norm_rel";
        rel_step.transform_name = "NormalizeDigitalEventSeriesRelative";
        rel_desc.steps.push_back(std::move(rel_step));
        REQUIRE(savePipelineToFile(rel_pipe_path, rel_desc));

        std::string const run_rel_json =
                R"({"input_key":"events_abs","output_key":"events_rel","pipeline_path":)" +
                rfl::json::write(rel_pipe_path) + "}";
        REQUIRE(dispatchSingleViaSequence("RunTransformsV2Pipeline", run_rel_json, ctx).result.success);
        INFO(contract_guard.formatViolations());
        REQUIRE(contract_guard.ok());

        // Subsetting a relative-time DigitalEventSeries by TimeFrameIndex must fail atomically
        // (regression gate against infinite-recursion stack overflow in DigitalEventSeries::createView)
        std::string const at_time_on_rel_json =
                R"({"input_key":"events_rel","output_key":"events_rel_at","time":3,"pipeline_path":)" +
                rfl::json::write(rel_pipe_path) + "}";
        CHECK_FALSE(dispatchSingleViaSequence(
                            "RunTransformsV2PipelineAtTime", at_time_on_rel_json, ctx)
                            .result.success);
        INFO(contract_guard.formatViolations());
        REQUIRE(contract_guard.ok());

        auto del_rel_res = dispatchSingleViaSequence(
                "DeleteData", R"({"data_key":"events_rel"})", ctx);
        REQUIRE(del_rel_res.result.success);
        INFO(contract_guard.formatViolations());
        REQUIRE(contract_guard.ok());
        CHECK(dm->getEntityRegistry()->isAlive(upstream_ev0));

        REQUIRE_FALSE(del_rel_res.executed_commands.empty());
        REQUIRE(commands::undoCommand(*del_rel_res.executed_commands.front(), ctx).success);
        INFO(contract_guard.formatViolations());
        REQUIRE(contract_guard.ok());
        CHECK(dm->getEntityRegistry()->isAlive(upstream_ev0));
    }

    REQUIRE(Neuralyzer::Entity::validateEntityInvariants(*dm).ok());
}

TEST_CASE("ShadowOracle - PropagateUncertainty dual 2D+3D outputs, RenameData immunity, & findConsumerOps staleness gate",
          "[entity][oracle_v2][command_fuzzer][diagnostics]") {
    using Neuralyzer::Entity::OracleV2::CommandContractGuard;

    registerAllCommandLibraries();

    auto dm = std::make_shared<DataManager>();
    {
        commands::CommandGuard const seed_guard;
        auto const tf = std::make_shared<TimeFrame>(std::vector<int>{0, 10, 20, 30, 40, 50});
        REQUIRE(dm->setTime(TimeKey("time"), tf, /*overwrite=*/true));

        auto ana = std::make_shared<AnalogTimeSeries>(
                std::vector<float>{1.0f, 2.0f, 4.0f, 7.0f, 11.0f, 16.0f},
                std::size_t{6U});
        dm->setData("ana_root", ana, TimeKey("time"));
    }

    CommandContractGuard guard;
    commands::CommandContext ctx;
    ctx.data_manager = dm;
    ctx.observer = &guard;

    auto run_step = [&](std::string const & cmd_name,
                        std::string const & raw_json,
                        bool const expect_success) -> std::unique_ptr<commands::ICommand> {
        auto seq_res = dispatchSingleViaSequence(cmd_name, raw_json, ctx);
        INFO("Command " << cmd_name << "(" << raw_json << ") error=" << seq_res.result.error_message);
        REQUIRE(seq_res.result.success == expect_success);
        INFO(guard.formatViolations());
        REQUIRE(guard.ok());
        REQUIRE(Neuralyzer::Entity::validateEntityInvariants(*dm).ok());
        if (seq_res.executed_commands.empty()) {
            return nullptr;
        }
        return std::move(seq_res.executed_commands.front());
    };

    // 1. Build derived 2D TensorData via BuildTensorDesign
    std::string const build_td_json =
            R"({"output_key":"derived_td","materialize":true,"inline_design":{"row_source":{"kind":"TimeFrame","time_key":"time"},"columns":[{"name":"sig","source_key":"ana_root"}]}})";
    (void) run_step("BuildTensorDesign", build_td_json, /*expect_success=*/true);

    EntityRegistry const * reg = dm->getEntityRegistry();
    REQUIRE(reg != nullptr);
    EntityId const root_cid = dm->resolveDataKey("ana_root");
    VersionedEntityId const target_vid_v1 = reg->versionedId(dm->resolveDataKey("derived_td"));
    REQUIRE(root_cid.isValid());
    REQUIRE(target_vid_v1.isValid());

    // 2. Dual-output PropagateUncertainty (2D output_key + 3D output_draws_key + shared_offset_sd)
    (void) run_step(
            "PropagateUncertainty",
            R"({"target_key":"derived_td","strategy":"ensemble","num_draws":8,"seed":17,"confidence_level":0.95,"feature_col":0,"root_uncertainties":[{"data_key":"ana_root","isotropic_sd":0.1,"shared_offset_sd":0.05}],"output_key":"unc_summary","output_draws_key":"unc_draws","source_label":"sensor_calibration"})",
            /*expect_success=*/true);

    auto const sum_tensor = dm->getData<TensorData>("unc_summary");
    auto const draws_tensor = dm->getData<TensorData>("unc_draws");
    REQUIRE(sum_tensor != nullptr);
    REQUIRE(draws_tensor != nullptr);
    CHECK(sum_tensor->ndim() == 2U);
    CHECK(draws_tensor->ndim() == 3U);

    auto const consumers_v1 = reg->findConsumerOps(target_vid_v1, "PropagateUncertainty");
    REQUIRE(consumers_v1.size() == 1U);
    CHECK(consumers_v1.front().outputs.size() == 2U);

    // 3. Draws-only PropagateUncertainty (empty output_key, populated output_draws_key)
    (void) run_step(
            "PropagateUncertainty",
            R"({"target_key":"derived_td","strategy":"interval","confidence_level":0.90,"feature_col":0,"root_uncertainties":[{"data_key":"ana_root","isotropic_sd":0.1,"shared_offset_sd":0.05}],"output_key":"","output_draws_key":"unc_interval_bounds"})",
            /*expect_success=*/true);
    REQUIRE(dm->getData<TensorData>("unc_interval_bounds") != nullptr);
    CHECK(reg->findConsumerOps(target_vid_v1, "PropagateUncertainty").size() == 2U);

    // 4. Failure-atomicity check: colliding output_key == output_draws_key rejected with zero mutations
    (void) run_step(
            "PropagateUncertainty",
            R"({"target_key":"derived_td","strategy":"ensemble","num_draws":4,"root_uncertainties":[{"data_key":"ana_root","isotropic_sd":0.1}],"output_key":"dup_out","output_draws_key":"dup_out"})",
            /*expect_success=*/false);
    CHECK_FALSE(dm->hasData("dup_out"));

    // 5. RenameData + Undo across root, target, and PropagateUncertainty outputs preserves consumer OpNode edges
    auto ren_cmd = run_step(
            "RenameData",
            R"({"old_key":"unc_summary","new_key":"unc_summary_ren"})",
            /*expect_success=*/true);
    REQUIRE(ren_cmd != nullptr);
    CHECK(reg->findConsumerOps(target_vid_v1, "PropagateUncertainty").size() == 2U);
    REQUIRE(commands::undoCommand(*ren_cmd, ctx).success);
    REQUIRE(guard.ok());

    // 6. Advancing target_key via WholesaleReplacement excludes stale PropagateUncertainty ops on the new target revision
    (void) run_step("BuildTensorDesign", build_td_json, /*expect_success=*/true);
    VersionedEntityId const target_vid_v2 = reg->versionedId(dm->resolveDataKey("derived_td"));
    REQUIRE(target_vid_v2.isValid());
    CHECK(target_vid_v2 != target_vid_v1);
    CHECK(reg->findConsumerOps(target_vid_v2, "PropagateUncertainty").empty());

    // 7. DeleteData + Undo on dual outputs cleanly tombstones and restores without violating contracts
    auto del_draws_cmd =
            run_step("DeleteData", R"({"data_key":"unc_draws"})", /*expect_success=*/true);
    auto del_sum_cmd =
            run_step("DeleteData", R"({"data_key":"unc_summary"})", /*expect_success=*/true);
    REQUIRE(del_draws_cmd != nullptr);
    REQUIRE(del_sum_cmd != nullptr);
    CHECK(reg->findConsumerOps(target_vid_v1, "PropagateUncertainty").size() == 1U);

    REQUIRE(commands::undoCommand(*del_sum_cmd, ctx).success);
    REQUIRE(commands::undoCommand(*del_draws_cmd, ctx).success);
    REQUIRE(guard.ok());
    REQUIRE(Neuralyzer::Entity::validateEntityInvariants(*dm).ok());
}

TEST_CASE("ShadowOracle - SchemaParamSynthesizer runtime frame vars, symmetric int bounds, & multi-hop PropagateUncertainty synthesis",
          "[entity][oracle_v2][command_fuzzer]") {
    using Neuralyzer::Entity::OracleV2::CommandContractGuard;
    using Neuralyzer::Entity::OracleV2::defaultCommandFuzzCatalog;
    using Neuralyzer::Entity::OracleV2::synthesizePropagateUncertaintyCommandJson;
    using Neuralyzer::TestStochastic::ContractFuzzSynthesisOptions;
    using Neuralyzer::TestStochastic::SchemaParamSynthesizer;

    registerAllCommandLibraries();
    auto const & reg = commands::CommandRegistry::instance();
    auto const & catalog = defaultCommandFuzzCatalog();

    auto dm = std::make_shared<DataManager>();
    {
        commands::CommandGuard const seed_guard;
        auto const tf = std::make_shared<TimeFrame>(std::vector<int>{0, 10, 20, 30, 40, 50});
        REQUIRE(dm->setTime(TimeKey("time"), tf, /*overwrite=*/true));
        auto ana = std::make_shared<AnalogTimeSeries>(
                std::vector<float>{1.0f, 2.0f, 4.0f, 7.0f, 11.0f, 16.0f}, std::size_t{6U});
        dm->setData("ana_root", ana, TimeKey("time"));
        dm->setData(
                "iv_a",
                std::make_shared<DigitalIntervalSeries>(std::vector<TimeFrameInterval>{
                        {TimeFrameIndex{1}, TimeFrameIndex{3}}}),
                TimeKey("time"));
    }

    // 1. Runtime frame variables ("${mark_frame}" / "${current_frame}") are emitted on integer FrameIndex fields
    {
        auto const add_iv_info = reg.commandInfo("AddInterval");
        auto const * add_iv_spec = catalog.findCommand("AddInterval");
        REQUIRE(add_iv_info.has_value());
        REQUIRE(add_iv_spec != nullptr);
        if (!add_iv_info.has_value()) {
            return;
        }

        ContractFuzzSynthesisOptions opts;
        opts.field_bindings = &add_iv_spec->field_bindings;
        opts.allow_runtime_frame_variables = true;
        opts.negative_fault_probability = 0.0;

        std::mt19937_64 rng(0x1234'5678ULL);// NOLINT(cert-msc51-cpp)
        std::uint64_t serial = 1ULL;
        bool saw_runtime_var = false;
        for (int i = 0; i < 64; ++i) {
            auto const draw = SchemaParamSynthesizer::synthesizeContractFuzz(
                    add_iv_info->parameter_schema, *dm, rng, serial, opts);
            if (draw.params_json.find("${mark_frame}") != std::string::npos ||
                draw.params_json.find("${current_frame}") != std::string::npos) {
                saw_runtime_var = true;
                break;
            }
        }
        CHECK(saw_runtime_var);
    }

    // 2. Symmetric integer ranges (CreateLinearTimeFrame::start_tick in [-1000, 1000]) sample negative and positive values
    {
        auto const lin_info = reg.commandInfo("CreateLinearTimeFrame");
        auto const * lin_spec = catalog.findCommand("CreateLinearTimeFrame");
        REQUIRE(lin_info.has_value());
        REQUIRE(lin_spec != nullptr);
        if (!lin_info.has_value()) {
            return;
        }

        ContractFuzzSynthesisOptions opts;
        opts.field_bindings = &lin_spec->field_bindings;
        opts.negative_fault_probability = 0.0;

        std::mt19937_64 rng(0xABCD'EF01ULL);// NOLINT(cert-msc51-cpp)
        std::uint64_t serial = 1ULL;
        bool saw_negative = false;
        bool saw_positive = false;
        for (int i = 0; i < 64; ++i) {
            auto const draw = SchemaParamSynthesizer::synthesizeContractFuzz(
                    lin_info->parameter_schema, *dm, rng, serial, opts);
            auto const parsed = rfl::json::read<rfl::Generic>(draw.params_json);
            REQUIRE(parsed);
            if (auto const * obj = std::get_if<rfl::Generic::Object>(&parsed->get())) {
                if (auto const val = obj->get("start_tick"); val.has_value()) {
                    std::visit(
                            [&](auto const & v) {
                                using V = std::decay_t<decltype(v)>;
                                if constexpr (std::is_arithmetic_v<V> && !std::is_same_v<V, bool>) {
                                    if (v < 0) {
                                        saw_negative = true;
                                    } else if (v > 0) {
                                        saw_positive = true;
                                    }
                                }
                            },
                            val->get());
                }
            }
        }
        CHECK(saw_negative);
        CHECK(saw_positive);
    }

    // 3. Multi-hop PropagateUncertainty synthesis selects true upstream leaf root ("ana_root") across a 2-hop DAG
    {
        CommandContractGuard guard;
        commands::CommandContext ctx;
        ctx.data_manager = dm;
        ctx.observer = &guard;

        std::string const hop1_json =
                R"({"input_key":"ana_root","output_key":"ana_mid","inline_pipeline":{"steps":[{"step_id":"s0","transform_name":"AnalogDifference"}]}})";
        REQUIRE(dispatchSingleViaSequence("RunTransformsV2Pipeline", hop1_json, ctx).result.success);

        std::string const hop2_json =
                R"({"output_key":"td_hop2","materialize":true,"inline_design_json":"{\"tensor_key\":\"td_hop2\",\"row_source\":{\"kind\":\"DataContainer\",\"data_key\":\"ana_mid\"},\"columns\":[{\"name\":\"c0\",\"source_key\":\"ana_mid\",\"pipeline\":{\"steps\":[]}}]}"})";
        REQUIRE(dispatchSingleViaSequence("BuildTensorDesign", hop2_json, ctx).result.success);
        REQUIRE(guard.ok());

        std::mt19937_64 rng(0x5555'6666ULL);// NOLINT(cert-msc51-cpp)
        std::uint64_t serial = 1ULL;
        bool targeted_hop2_with_true_root = false;
        for (int i = 0; i < 32; ++i) {
            std::string const raw = synthesizePropagateUncertaintyCommandJson(*dm, rng, serial, 0.0);
            if (raw.find(R"("target_key":"td_hop2")") != std::string::npos &&
                raw.find(R"("data_key":"ana_root")") != std::string::npos) {
                targeted_hop2_with_true_root = true;
                break;
            }
        }
        CHECK(targeted_hop2_with_true_root);
    }

    // 4. CommandContractGuard tracks live S_after EntityId across CreateData(overwrite=true) -> RenameData -> undo()
    {
        CommandContractGuard guard;
        commands::CommandContext ctx;
        ctx.data_manager = dm;
        ctx.observer = &guard;

        auto create_res = dispatchSingleViaSequence(
                "CreateData",
                R"({"data_key":"iv_a","data_type":"Points","time_key":"time","overwrite":true})",
                ctx);
        REQUIRE(create_res.result.success);
        REQUIRE_FALSE(create_res.executed_commands.empty());
        REQUIRE(guard.ok());

        auto ren_res = dispatchSingleViaSequence(
                "RenameData", R"({"old_key":"iv_a","new_key":"iv_a_ren"})", ctx);
        REQUIRE(ren_res.result.success);
        REQUIRE(guard.ok());

        REQUIRE(commands::undoCommand(*create_res.executed_commands.front(), ctx).success);
        INFO(guard.formatViolations());
        CHECK(guard.ok());
    }
}
