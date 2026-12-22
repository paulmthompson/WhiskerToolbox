/**
 * @file ScratchPipelineSynthesizer.cpp
 * @brief Implementation of TransformsV2 scratch pipeline JSON and ForEachKey command synthesis.
 */

#include "oracle_v2/ScratchPipelineSynthesizer.hpp"

#include "Commands/Core/CommandDescriptor.hpp"
#include "Commands/ForEachKey.hpp"
#include "DataManager.hpp"
#include "DataManager/utils/ContainerTypeIndex.hpp"
#include "DataManager/utils/DataTypeIndexBridge.hpp"
#include "Entity/EntityRegistry.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"
#include "TransformsV2/Commands/RunTransformsV2Pipeline.hpp"
#include "TransformsV2/Commands/RunTransformsV2PipelineAtTime.hpp"
#include "TransformsV2/core/ElementRegistry.hpp"
#include "TransformsV2/core/TypeChainResolver.hpp"
#include "TransformsV2/io/PipelineLoader.hpp"
#include "stochastic/FuzzRng.hpp"
#include "stochastic/SchemaParamSynthesizer.hpp"
#include "stochastic/ScratchArtifactPool.hpp"
#include "stochastic/StochasticWorkspaceSeeder.hpp"

#include <rfl/Generic.hpp>
#include <rfl/json.hpp>

#include <algorithm>
#include <array>
#include <fstream>
#include <optional>
#include <string_view>
#include <typeindex>
#include <utility>

namespace Neuralyzer::Entity::OracleV2 {

namespace {

using Neuralyzer::TestStochastic::collectLiveClockKeys;
using Neuralyzer::TestStochastic::collectLiveContainers;
using Neuralyzer::TestStochastic::ContractFuzzSynthesisOptions;
using Neuralyzer::TestStochastic::LiveContainerEntry;
using Neuralyzer::TestStochastic::randomIndex;
using Neuralyzer::TestStochastic::SchemaParamSynthesizer;
using Neuralyzer::TestStochastic::ScratchArtifactPool;
using Neuralyzer::Transforms::V2::ElementRegistry;
using Neuralyzer::Transforms::V2::resolveTypeChain;
using Neuralyzer::Transforms::V2::Examples::loadStepFromDescriptor;
using Neuralyzer::Transforms::V2::Examples::PipelineDescriptor;
using Neuralyzer::Transforms::V2::Examples::PipelineMetadata;
using Neuralyzer::Transforms::V2::Examples::PipelineStepDescriptor;
using Neuralyzer::Transforms::V2::Examples::savePipelineToFile;
using Neuralyzer::TypeTraits::containerTypeIndexToDmDataType;
using Neuralyzer::TypeTraits::tryDmDataTypeToContainerTypeIndex;
using Neuralyzer::TypeTraits::TypeIndexMapper;

[[nodiscard]] constexpr bool isMergeableRaggedType(DM_DataType const dt) noexcept {
    return dt == DM_DataType::Points || dt == DM_DataType::Line || dt == DM_DataType::Mask;
}

[[nodiscard]] bool isPipelineSupportedInputType(
        DM_DataType const dt,
        bool const single_frame_at_time) noexcept {
    switch (dt) {
        case DM_DataType::Points:
        case DM_DataType::Line:
        case DM_DataType::Mask:
        case DM_DataType::Analog:
        case DM_DataType::RaggedAnalog:
        case DM_DataType::DigitalEvent:
        case DM_DataType::DigitalInterval:
            return true;
        case DM_DataType::Tensor:
            // RunTransformsV2Pipeline supports TensorData container transforms;
            // createTemporalSubset in RunTransformsV2PipelineAtTime rejects TensorData.
            return !single_frame_at_time;
        default:
            return false;
    }
}

[[nodiscard]] bool isDefaultEligibleFuzzTransform(
        ElementRegistry const & reg,
        std::string const & name) {
    // Skip transforms requiring external pre_reductions value-store bindings or incomplete metadata,
    // plus heavy SVD/LibTorch/upsampling container transforms so ASan runs stay fast.
    if (name == "ZScoreNormalizeV2" || name == "SumReductionWithContext" ||
        name == "SincInterpolation" || name == "NormalizeTimeValueV2" ||
        name == "NormalizeEventTimeValueV2" || name == "NormalizeClockTicksValueV2" ||
        name == "NormalizeSampleTimeValueV2") {
        return false;
    }
    if (auto const * cmeta = reg.getContainerMetadata(name)) {
        return !cmeta->is_multi_input && cmeta->is_deterministic && !cmeta->is_expensive;
    }
    if (auto const * emeta = reg.getMetadata(name)) {
        return !emeta->is_multi_input && emeta->is_deterministic && !emeta->is_expensive;
    }
    return false;
}

[[nodiscard]] std::vector<std::string> candidateTransformsForContainer(
        ElementRegistry const & reg,
        std::type_index const current_container,
        TransformEligibilityFn const & eligibility_predicate) {
    auto const is_eligible = [&](std::string const & name) {
        return eligibility_predicate ? eligibility_predicate(name)
                                     : isDefaultEligibleFuzzTransform(reg, name);
    };
    std::vector<std::string> candidates;

    for (std::string const & cname: reg.getContainerTransformsForInputType(current_container)) {
        if (is_eligible(cname)) {
            candidates.push_back(cname);
        }
    }

    std::type_index current_elem{typeid(void)};
    try {
        current_elem = TypeIndexMapper::containerToElement(current_container);
    } catch (...) {
        current_elem = typeid(void);
    }

    if (current_elem != std::type_index(typeid(void))) {
        for (std::string const & ename: reg.getTransformsForInputType(current_elem)) {
            if (is_eligible(ename)) {
                candidates.push_back(ename);
            }
        }
    }

    std::ranges::sort(candidates);
    auto const dedup = std::ranges::unique(candidates);
    candidates.erase(dedup.begin(), dedup.end());
    return candidates;
}

[[nodiscard]] PipelineStepDescriptor synthesizeValidStepDescriptor(
        ElementRegistry const & reg,
        std::string const & transform_name,
        std::size_t const step_idx,
        DataManager & dm,
        std::mt19937_64 & rng,
        std::uint64_t & next_symbol_serial) {
    PipelineStepDescriptor step_desc;
    step_desc.step_id = "step_" + std::to_string(step_idx);
    step_desc.transform_name = transform_name;

    // 50% default parameters, 50% SchemaParamSynthesizer compact draw (falling back to defaults
    // if a coupled multi-field validator rejects the random draw).
    if ((rng() & 1ULL) != 0ULL) {
        if (ParameterSchema const * schema = reg.getParameterSchema(transform_name);
            schema != nullptr && !schema->fields.empty()) {
            ContractFuzzSynthesisOptions opts;
            opts.negative_fault_probability = 0.0;
            opts.use_compact_generator_defaults = true;
            auto const draw = SchemaParamSynthesizer::synthesizeContractFuzz(
                    *schema, dm, rng, next_symbol_serial, opts);
            if (auto parsed = rfl::json::read<rfl::Generic>(draw.params_json)) {
                step_desc.parameters = std::move(parsed.value());
                if (loadStepFromDescriptor(step_desc)) {
                    return step_desc;
                }
            }
        }
    }

    step_desc.parameters = std::nullopt;
    return step_desc;
}

[[nodiscard]] std::vector<LiveContainerEntry> collectNonMediaLiveContainers(DataManager & dm) {
    auto out = collectLiveContainers(dm);
    std::erase_if(out, [](LiveContainerEntry const & entry) {
        return entry.key == "media" || entry.data_type == DM_DataType::Video ||
               entry.data_type == DM_DataType::Images || entry.data_type == DM_DataType::Unknown;
    });
    return out;
}

}// namespace

std::optional<SynthesizedTransformPipeline> synthesizeTransformPipeline(
        DM_DataType const input_data_type,
        DataManager & dm,
        std::mt19937_64 & rng,
        std::uint64_t & next_symbol_serial,
        std::size_t const max_steps,
        bool const prefer_mergeable_output,
        TransformEligibilityFn const & eligibility_predicate) {
    auto const start_container_opt = tryDmDataTypeToContainerTypeIndex(input_data_type);
    if (!start_container_opt.has_value()) {
        return std::nullopt;
    }

    auto const & reg = ElementRegistry::instance();
    std::size_t const capped_max = std::max<std::size_t>(1U, max_steps);
    std::size_t const desired_steps = 1U + randomIndex(rng, capped_max);

    std::type_index running_container = *start_container_opt;
    std::vector<std::string> chosen_names;
    chosen_names.reserve(desired_steps);
    DM_DataType resolved_out_type = input_data_type;

    for (std::size_t s = 0U; s < desired_steps; ++s) {
        auto candidates =
                candidateTransformsForContainer(reg, running_container, eligibility_predicate);
        if (candidates.empty()) {
            break;
        }

        std::vector<std::string> filtered;
        if (prefer_mergeable_output) {
            for (std::string const & cand: candidates) {
                std::vector<std::string> trial = chosen_names;
                trial.push_back(cand);
                auto const chain = resolveTypeChain(*start_container_opt, trial);
                auto const out_dt = containerTypeIndexToDmDataType(chain.output_container_type);
                if (chain.all_valid && out_dt.has_value() && isMergeableRaggedType(*out_dt)) {
                    filtered.push_back(cand);
                }
            }
        }
        auto const & pool = !filtered.empty() ? filtered : candidates;

        // Shuffle-probe candidates until resolveTypeChain confirms a valid next container
        std::size_t const start_pick = randomIndex(rng, pool.size());
        bool appended = false;
        for (std::size_t offset = 0U; offset < pool.size(); ++offset) {
            std::string const & pick = pool[(start_pick + offset) % pool.size()];
            std::vector<std::string> trial = chosen_names;
            trial.push_back(pick);
            auto const chain = resolveTypeChain(*start_container_opt, trial);
            auto const out_dt = containerTypeIndexToDmDataType(chain.output_container_type);
            if (chain.all_valid && out_dt.has_value()) {
                chosen_names.push_back(pick);
                running_container = chain.output_container_type;
                resolved_out_type = *out_dt;
                appended = true;
                break;
            }
        }
        if (!appended) {
            break;
        }
    }

    SynthesizedTransformPipeline out;
    PipelineMetadata meta;
    meta.name = "ScratchSynthesizedPipeline";
    meta.version = "1.0";
    out.descriptor.metadata = std::move(meta);
    out.output_data_type = resolved_out_type;

    for (std::size_t i = 0U; i < chosen_names.size(); ++i) {
        PipelineStepDescriptor step_desc = synthesizeValidStepDescriptor(
                reg, chosen_names[i], i, dm, rng, next_symbol_serial);
        auto loaded = loadStepFromDescriptor(step_desc);
        if (!loaded) {
            step_desc.parameters = std::nullopt;
            loaded = loadStepFromDescriptor(step_desc);
        }
        if (!loaded) {
            return std::nullopt;
        }
        out.pipeline.addStep(std::move(loaded.value()));
        out.descriptor.steps.push_back(std::move(step_desc));
    }

    out.step_names = std::move(chosen_names);
    return out;
}

SynthesizedScratchPipeline synthesizeScratchPipeline(
        DM_DataType const input_data_type,
        DataManager & dm,
        ScratchArtifactPool & scratch_pool,
        std::mt19937_64 & rng,
        std::uint64_t & next_symbol_serial,
        bool const prefer_mergeable_output) {
    SynthesizedScratchPipeline out;
    auto synth = synthesizeTransformPipeline(
            input_data_type, dm, rng, next_symbol_serial, 3U, prefer_mergeable_output);
    if (!synth.has_value()) {
        return out;
    }

    auto const filepath =
            scratch_pool.rootDir() /
            ("pipeline_" + std::to_string(++next_symbol_serial) + ".json");
    (void) savePipelineToFile(filepath.string(), synth->descriptor);

    out.pipeline_filepath = filepath.string();
    out.output_data_type = synth->output_data_type;
    out.step_names = std::move(synth->step_names);
    return out;
}

std::string synthesizeScratchPipelineJsonFile(
        DM_DataType const input_data_type,
        DataManager & dm,
        ScratchArtifactPool & scratch_pool,
        std::mt19937_64 & rng,
        std::uint64_t & next_symbol_serial) {
    return synthesizeScratchPipeline(
                   input_data_type, dm, scratch_pool, rng, next_symbol_serial, false)
            .pipeline_filepath;
}

std::string synthesizeRunTransformsPipelineCommandJson(
        bool const single_frame_at_time,
        DataManager & dm,
        ScratchArtifactPool & scratch_pool,
        std::mt19937_64 & rng,
        std::uint64_t & next_symbol_serial,
        double const negative_fault_probability) {
    std::uniform_real_distribution<double> u01(0.0, 1.0);
    bool const inject_fault = (u01(rng) < negative_fault_probability);

    auto const all_live = collectNonMediaLiveContainers(dm);
    std::vector<LiveContainerEntry> eligible_inputs;
    for (LiveContainerEntry const & entry: all_live) {
        if (isPipelineSupportedInputType(entry.data_type, single_frame_at_time)) {
            eligible_inputs.push_back(entry);
        }
    }

    if (eligible_inputs.empty()) {
        // Empty workspace fallback -> missing input_key exercises failure atomicity cleanly
        if (single_frame_at_time) {
            return rfl::json::write(commands::RunTransformsV2PipelineAtTimeParams{
                    .input_key = "__missing_input__",
                    .output_key = "pipe_out_" + std::to_string(++next_symbol_serial),
                    .time = 0,
                    .pipeline_path = scratch_pool.nonexistentPath(next_symbol_serial)});
        }
        return rfl::json::write(commands::RunTransformsV2PipelineParams{
                .input_key = "__missing_input__",
                .output_key = "pipe_out_" + std::to_string(++next_symbol_serial),
                .pipeline_path = scratch_pool.nonexistentPath(next_symbol_serial),
                .output_time_key = {}});
    }

    LiveContainerEntry const & chosen_in =
            eligible_inputs[randomIndex(rng, eligible_inputs.size())];
    bool const prefer_mergeable = single_frame_at_time && ((rng() & 1ULL) != 0ULL);
    SynthesizedScratchPipeline const pipe = synthesizeScratchPipeline(
            chosen_in.data_type, dm, scratch_pool, rng, next_symbol_serial, prefer_mergeable);

    std::string input_key = chosen_in.key;
    std::string output_key = "pipe_out_" + std::to_string(++next_symbol_serial);
    std::string pipeline_path = pipe.pipeline_filepath;
    std::string output_time_key;

    if (!inject_fault) {
        // Positive target selection:
        //  0 -> fresh output_key
        //  1 -> existing same-type container (exercises Mode 3 WholesaleReplacement or Bucket 5 frame merge!)
        //  2 -> in-place self-key (output_key == input_key) when output_data_type == chosen_in.data_type
        std::size_t const target_mode = randomIndex(rng, 3U);
        if (target_mode == 2U && pipe.output_data_type == chosen_in.data_type) {
            output_key = chosen_in.key;
        } else if (target_mode >= 1U) {
            std::vector<std::string> compatible_existing;
            for (LiveContainerEntry const & cand: all_live) {
                if (cand.data_type == pipe.output_data_type &&
                    (!single_frame_at_time || cand.time_key == chosen_in.time_key)) {
                    compatible_existing.push_back(cand.key);
                }
            }
            if (!compatible_existing.empty()) {
                output_key =
                        compatible_existing[randomIndex(rng, compatible_existing.size())];
            }
        }

        if (!single_frame_at_time && (rng() % 3ULL) == 0ULL) {
            auto const clocks = collectLiveClockKeys(dm);
            if (!clocks.empty()) {
                output_time_key = clocks[randomIndex(rng, clocks.size())];
            }
        }
    } else {
        // Controlled failure-atomicity fault injection
        switch (randomIndex(rng, 5U)) {
            case 0U:
                input_key = "__missing_pipeline_input__";
                break;
            case 1U:
                pipeline_path = scratch_pool.nonexistentPath(next_symbol_serial);
                break;
            case 2U: {
                // Malformed / invalid-transform pipeline file
                auto const bad_path =
                        scratch_pool.rootDir() /
                        ("bad_pipeline_" + std::to_string(++next_symbol_serial) + ".json");
                std::ofstream ofs(bad_path);
                ofs << R"({"steps":[{"step_id":"bad","transform_name":"__NonexistentTransform__"}]})";
                pipeline_path = bad_path.string();
                break;
            }
            case 3U: {
                // Wrong-type existing output_key collision!
                bool found_mismatch = false;
                for (LiveContainerEntry const & cand: all_live) {
                    if (cand.data_type != pipe.output_data_type) {
                        output_key = cand.key;
                        found_mismatch = true;
                        break;
                    }
                }
                if (!found_mismatch) {
                    output_key.clear();
                }
                break;
            }
            default:
                if (single_frame_at_time) {
                    output_key.clear();
                } else {
                    output_time_key = "__nonexistent_output_clock__";
                }
                break;
        }
    }

    if (single_frame_at_time) {
        // Exercise template substitution ("${current_frame}" / "${mark_frame}") ~40% of the time
        if (!inject_fault && (rng() % 5ULL) < 2ULL) {
            std::string const tmpl = ((rng() & 1ULL) != 0ULL) ? "${current_frame}" : "${mark_frame}";
            return std::string{"{\"input_key\":"} + rfl::json::write(input_key) +
                   ",\"output_key\":" + rfl::json::write(output_key) +
                   R"(,"time":")" + tmpl + "\"" +
                   ",\"pipeline_path\":" + rfl::json::write(pipeline_path) + "}";
        }
        std::int64_t const frame = static_cast<std::int64_t>(randomIndex(rng, 16U));
        return rfl::json::write(commands::RunTransformsV2PipelineAtTimeParams{
                .input_key = std::move(input_key),
                .output_key = std::move(output_key),
                .time = frame,
                .pipeline_path = std::move(pipeline_path)});
    }

    return rfl::json::write(commands::RunTransformsV2PipelineParams{
            .input_key = std::move(input_key),
            .output_key = std::move(output_key),
            .pipeline_path = std::move(pipeline_path),
            .output_time_key = std::move(output_time_key)});
}

std::string synthesizeForEachKeyCommandJson(
        DataManager & dm,
        ScratchArtifactPool & scratch_pool,
        std::mt19937_64 & rng,
        std::uint64_t & next_symbol_serial,
        double const negative_fault_probability) {
    std::uniform_real_distribution<double> u01(0.0, 1.0);
    bool const inject_fault = (u01(rng) < negative_fault_probability);

    auto const all_live = collectNonMediaLiveContainers(dm);
    auto const clocks = collectLiveClockKeys(dm);

    auto make_desc = [](std::string cmd_name, std::string const & json_body) {
        commands::CommandDescriptor d;
        d.command_name = std::move(cmd_name);
        if (auto parsed = rfl::json::read<rfl::Generic>(json_body)) {
            d.parameters = std::move(parsed.value());
        }
        return d;
    };

    if (inject_fault) {
        commands::ForEachKeyParams bad_params;
        bad_params.variable = "item";
        switch (randomIndex(rng, 3U)) {
            case 0U:
                // Unknown sub-command fails atomically on iteration 0
                bad_params.items = {"alpha"};
                bad_params.commands = {make_desc("__UnknownForEachSubCmd__", "{}")};
                break;
            case 1U:
                // Missing container on iteration 0 fails atomically
                bad_params.items = {"__missing_fe_0__", "__missing_fe_1__"};
                bad_params.commands = {
                        make_desc("DeleteData", R"({"data_key":"${item}"})")};
                break;
            default:
                // Partial-batch failure: first item succeeds (if workspace non-empty), second item fails atomically
                if (!all_live.empty()) {
                    bad_params.items = {all_live.front().key, "__missing_fe_second__"};
                } else {
                    bad_params.items = {"__missing_fe_only__"};
                }
                bad_params.commands = {
                        make_desc("SetTimeFrame",
                                  std::string{R"({"data_key":"${item}","time_key":")"} +
                                          (clocks.empty() ? std::string{"time"} : clocks.front()) +
                                          "\"}")};
                break;
        }
        return rfl::json::write(bad_params);
    }

    commands::ForEachKeyParams params;
    params.variable = ((rng() & 1ULL) != 0ULL) ? "item" : "key";
    std::string const placeholder = "${" + params.variable + "}";
    std::uint64_t const batch_id = ++next_symbol_serial;

    // Choose among 5 positive multi-item batch patterns (~50% undoable batches for Law A1!)
    std::size_t pattern = randomIndex(rng, 5U);
    if (all_live.empty()) {
        pattern = 2U;// AddInterval create_if_missing works even on an empty workspace
    }

    if (pattern == 0U && !clocks.empty()) {
        // Undoable batch: SetTimeFrame across 1..2 live containers
        std::size_t const n = std::min<std::size_t>(all_live.size(), 1U + randomIndex(rng, 2U));
        for (std::size_t i = 0U; i < n; ++i) {
            params.items.push_back(all_live[i].key);
        }
        std::string const & target_clk = clocks[randomIndex(rng, clocks.size())];
        params.commands = {make_desc(
                "SetTimeFrame",
                R"({"data_key":")" + placeholder + R"(","time_key":")" + target_clk + "\"}")};
    } else if (pattern == 1U) {
        // Undoable batch: RenameData across 1..2 live containers
        std::size_t const n = std::min<std::size_t>(all_live.size(), 1U + randomIndex(rng, 2U));
        for (std::size_t i = 0U; i < n; ++i) {
            params.items.push_back(all_live[i].key);
        }
        params.commands = {make_desc(
                "RenameData",
                R"({"old_key":")" + placeholder + R"(","new_key":")" + placeholder +
                        "_fe_" + std::to_string(batch_id) + "\"}")};
    } else if (pattern == 2U) {
        // Generative batch: AddInterval creating 2 disjoint interval series using ${mark_frame}..${current_frame}
        params.items = {"a", "b"};
        params.commands = {make_desc(
                "AddInterval",
                R"({"interval_key":"fe_iv_)" + placeholder + "_" + std::to_string(batch_id) +
                        "\",\"start_frame\":\"${mark_frame}\",\"end_frame\":\"${current_frame}\""
                        ",\"create_if_missing\":true}")};
    } else if (pattern == 3U) {
        // Undoable batch: DeleteData on 1 live container (or empty items 20% of the time)
        if ((rng() % 5ULL) == 0ULL) {
            params.items = {};
        } else {
            params.items = {all_live[randomIndex(rng, all_live.size())].key};
        }
        params.commands = {
                make_desc("DeleteData", R"({"data_key":")" + placeholder + "\"}")};
    } else {
        // Sub-pipeline batch: RunTransformsV2Pipeline across 1..2 same-type containers!
        std::vector<LiveContainerEntry> pipe_eligible;
        for (LiveContainerEntry const & e: all_live) {
            if (isPipelineSupportedInputType(e.data_type, false)) {
                pipe_eligible.push_back(e);
            }
        }
        if (!pipe_eligible.empty()) {
            DM_DataType const target_dt =
                    pipe_eligible[randomIndex(rng, pipe_eligible.size())].data_type;
            for (LiveContainerEntry const & e: pipe_eligible) {
                if (e.data_type == target_dt && params.items.size() < 2U) {
                    params.items.push_back(e.key);
                }
            }
            std::string const pipe_file = synthesizeScratchPipelineJsonFile(
                    target_dt, dm, scratch_pool, rng, next_symbol_serial);
            params.commands = {make_desc(
                    "RunTransformsV2Pipeline",
                    R"({"input_key":")" + placeholder + R"(","output_key":")" + placeholder +
                            "_p_" + std::to_string(batch_id) + R"(","pipeline_path":)" +
                            rfl::json::write(pipe_file) + "}")};
        } else {
            params.items = {"x"};
            params.commands = {make_desc(
                    "AddInterval",
                    R"({"interval_key":"fe_iv_)" + placeholder + "_" +
                            std::to_string(batch_id) +
                            R"(","start_frame":0,"end_frame":2,"create_if_missing":true})")};
        }
    }

    return rfl::json::write(params);
}

}// namespace Neuralyzer::Entity::OracleV2
