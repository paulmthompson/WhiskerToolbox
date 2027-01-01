/**
 * @file ScratchPipelineSynthesizer.cpp
 * @brief Implementation of TransformsV2 scratch pipeline JSON and ForEachKey command synthesis.
 */

#include "oracle_v2/ScratchPipelineSynthesizer.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "Commands/Core/CommandDescriptor.hpp"
#include "Commands/ForEachKey.hpp"
#include "DataManager.hpp"
#include "DataManager/Replay/OverlayPayloadProvider.hpp"
#include "DataManager/utils/ContainerTypeIndex.hpp"
#include "DataManager/utils/DataTypeIndexBridge.hpp"
#include "Diagnostics/Commands/PropagateUncertainty.hpp"
#include "Diagnostics/ShadowDag/CompiledShadowDag.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Points/Point_Data.hpp"
#include "TensorDesign/Commands/BuildTensorDesign.hpp"
#include "TensorDesign/CompiledTensorDesignPlan.hpp"
#include "TensorDesign/TensorDesignSpec.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"
#include "TransformsV2/Commands/RunTransformsV2Pipeline.hpp"
#include "TransformsV2/Commands/RunTransformsV2PipelineAtTime.hpp"
#include "TransformsV2/core/ElementRegistry.hpp"
#include "TransformsV2/core/TypeChainResolver.hpp"
#include "TransformsV2/io/PipelineLoader.hpp"
#include "oracle_v2/TransformFuzzCatalog.hpp"
#include "stochastic/FuzzRng.hpp"
#include "stochastic/PipelineFuzzFixtures.hpp"
#include "stochastic/SchemaParamSynthesizer.hpp"
#include "stochastic/ScratchArtifactPool.hpp"
#include "stochastic/StochasticWorkspaceSeeder.hpp"
#include "stochastic/TensorDesignFuzzFixtures.hpp"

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

[[nodiscard]] bool isDefaultEligibleFuzzTransform(std::string_view const name) {
    TransformFuzzRule const rule = defaultTransformFuzzCatalog().resolveRule(name);
    return !rule.skip_pipeline_fuzz && !rule.skip_metamorphic_replay && !rule.is_expensive;
}

[[nodiscard]] std::vector<std::string> candidateTransformsForContainer(
        ElementRegistry const & reg,
        std::type_index const current_container,
        TransformEligibilityFn const & eligibility_predicate) {
    auto const is_eligible = [&](std::string const & name) {
        return eligibility_predicate ? eligibility_predicate(name)
                                     : isDefaultEligibleFuzzTransform(name);
    };
    auto candidates =
            reg.getCompatibleTransformsForContainer(current_container, /*include_multi_input=*/false);
    std::erase_if(candidates, [&](std::string const & name) { return !is_eligible(name); });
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
        return entry.key == "media" || entry.data_type == DM_DataType::Media ||
               entry.data_type == DM_DataType::Unknown;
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

    if (chosen_names.empty()) {
        return std::nullopt;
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
    auto const synth = synthesizeTransformPipeline(
            chosen_in.data_type, dm, rng, next_symbol_serial, 3U, prefer_mergeable);
    DM_DataType const output_data_type =
            synth.has_value() ? synth->output_data_type : DM_DataType::Unknown;

    std::string input_key = chosen_in.key;
    std::string output_key = "pipe_out_" + std::to_string(++next_symbol_serial);
    std::string pipeline_path;
    std::string output_time_key;
    bool need_pipeline_file = synth.has_value();

    if (!inject_fault) {
        // Positive target selection:
        //  0 -> fresh output_key
        //  1 -> existing same-type container (exercises Mode 3 WholesaleReplacement or Bucket 5 frame merge!)
        //  2 -> in-place self-key (output_key == input_key) when output_data_type == chosen_in.data_type
        std::size_t const target_mode = randomIndex(rng, 3U);
        if (target_mode == 2U && output_data_type == chosen_in.data_type) {
            output_key = chosen_in.key;
        } else if (target_mode >= 1U) {
            std::vector<std::string> compatible_existing;
            for (LiveContainerEntry const & cand: all_live) {
                if (cand.data_type == output_data_type &&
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
                need_pipeline_file = false;
                break;
            case 2U: {
                // Malformed / invalid-transform pipeline file
                auto const bad_path =
                        scratch_pool.rootDir() /
                        ("bad_pipeline_" + std::to_string(++next_symbol_serial) + ".json");
                std::ofstream ofs(bad_path);
                ofs << R"({"steps":[{"step_id":"bad","transform_name":"__NonexistentTransform__"}]})";
                pipeline_path = bad_path.string();
                need_pipeline_file = false;
                break;
            }
            case 3U: {
                // Wrong-type existing output_key collision!
                bool found_mismatch = false;
                for (LiveContainerEntry const & cand: all_live) {
                    if (cand.data_type != output_data_type) {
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

    bool const use_inline = !inject_fault && ((rng() % 3ULL) == 0ULL);
    std::optional<rfl::Generic> inline_obj;
    if (use_inline && synth.has_value()) {
        std::string const raw_json = rfl::json::write(synth->descriptor);
        if (auto parsed = rfl::json::read<rfl::Generic>(raw_json)) {
            inline_obj = std::move(parsed.value());
            need_pipeline_file = false;
        }
    }

    if (need_pipeline_file && synth.has_value()) {
        auto const filepath =
                scratch_pool.rootDir() /
                ("pipeline_" + std::to_string(++next_symbol_serial) + ".json");
        (void) savePipelineToFile(filepath.string(), synth->descriptor);
        pipeline_path = filepath.string();
    }

    if (single_frame_at_time) {
        // Exercise template substitution ("${current_frame}" / "${mark_frame}") ~40% of the time
        if (!inject_fault && !inline_obj.has_value() && (rng() % 5ULL) < 2ULL) {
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
                .pipeline_path = inline_obj.has_value()
                                         ? std::nullopt
                                         : std::optional<std::string>{std::move(pipeline_path)},
                .inline_pipeline = std::move(inline_obj)});
    }

    return rfl::json::write(commands::RunTransformsV2PipelineParams{
            .input_key = std::move(input_key),
            .output_key = std::move(output_key),
            .pipeline_path = inline_obj.has_value()
                                     ? std::nullopt
                                     : std::optional<std::string>{std::move(pipeline_path)},
            .inline_pipeline = std::move(inline_obj),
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

std::string synthesizeBuildTensorDesignCommandJson(
        DataManager & dm,
        ScratchArtifactPool & scratch_pool,
        std::mt19937_64 & rng,
        std::uint64_t & next_symbol_serial,
        double const negative_fault_probability,// NOLINT(bugprone-easily-swappable-parameters)
        std::uint8_t const allowed_row_kind_mask) {
    using Neuralyzer::TensorDesign::CompiledTensorDesignPlan;
    using Neuralyzer::TensorDesign::DesignSpec;
    using Neuralyzer::TensorDesign::serializeDesignSpecJson;
    using Neuralyzer::TestStochastic::decodeFuzzTensorDesignSpec;
    using Neuralyzer::TestStochastic::FuzzColumnPipelineSpec;
    using Neuralyzer::TestStochastic::FuzzStepSpec;
    using Neuralyzer::TestStochastic::FuzzTensorDesignInput;

    std::uniform_real_distribution<double> u01(0.0, 1.0);
    bool const inject_fault = (u01(rng) < negative_fault_probability);

    // Build weighted row_kind_selector pool matching selectFuzzRowSource():
    // modes {0, 1, 2} -> DataContainer, mode 3 -> TimeFrame, mode 4 -> EntityGroup.
    std::uint8_t const eff_mask = (allowed_row_kind_mask & 0x07U) != 0U
                                          ? static_cast<std::uint8_t>(allowed_row_kind_mask & 0x07U)
                                          : std::uint8_t{0x07U};
    std::vector<std::uint8_t> allowed_row_modes;
    if ((eff_mask & 0x01U) != 0U) {
        allowed_row_modes.push_back(0U);
        allowed_row_modes.push_back(1U);
        allowed_row_modes.push_back(2U);
    }
    if ((eff_mask & 0x02U) != 0U) {
        allowed_row_modes.push_back(3U);
    }
    if ((eff_mask & 0x04U) != 0U) {
        allowed_row_modes.push_back(4U);
    }

    auto draw_step = [&rng]() {
        FuzzStepSpec s;
        s.transform_selector = static_cast<std::uint16_t>(rng() & 0xFFFFU);
        s.numeric_knobs = {
                static_cast<double>(static_cast<int>(rng() % 21ULL) - 10),
                static_cast<double>(1ULL + (rng() % 15ULL))};
        s.choice_knobs = {static_cast<std::uint8_t>(rng() & 0xFFU)};
        return s;
    };

    auto draw_input = [&](bool const force_mismatch) {
        FuzzTensorDesignInput in;
        in.row_kind_selector =
                allowed_row_modes[randomIndex(rng, allowed_row_modes.size())];
        in.row_source_selector = static_cast<std::uint8_t>(rng() & 0xFFU);
        in.explicit_output_time_key = (rng() % 3ULL == 0ULL);
        std::size_t const n_cols = 1U + (rng() % 3ULL);
        for (std::size_t c = 0U; c < n_cols; ++c) {
            FuzzColumnPipelineSpec col;
            col.projection_selector = static_cast<std::uint8_t>(rng() & 0xFFU);
            col.target_slot_selector = static_cast<std::uint8_t>(rng() & 0xFFU);
            col.use_window_pipeline = (rng() & 1ULL) != 0ULL;
            col.half_open = (rng() & 1ULL) != 0ULL;
            col.allow_type_mismatch = force_mismatch && (c == 0U);
            col.window_steps = {draw_step(), draw_step()};
            col.pipeline_steps = {draw_step(), draw_step()};
            col.reduction_selector = static_cast<std::uint16_t>(rng() & 0xFFFFU);
            in.columns.push_back(std::move(col));
        }
        return in;
    };

    if (inject_fault) {
        commands::BuildTensorDesignParams bad;
        bad.output_key = "td_bad_" + std::to_string(++next_symbol_serial);
        switch (randomIndex(rng, 5U)) {
            case 0U:
                // Zero sources specified -> mutually exclusive source count != 1
                break;
            case 1U:
                // Two sources specified simultaneously
                bad.design_json_path = scratch_pool.nonexistentPath(next_symbol_serial);
                bad.inline_design_json = "{}";
                break;
            case 2U:
                // Nonexistent design_json_path
                bad.design_json_path = scratch_pool.nonexistentPath(next_symbol_serial);
                break;
            case 3U: {
                // Type-mismatched column rejected by CompiledTensorDesignPlan::compile
                DesignSpec bad_spec = decodeFuzzTensorDesignSpec(dm, draw_input(true));
                if (bad_spec.columns.empty()) {
                    bad_spec.row_source.kind = Neuralyzer::TensorDesign::RowSourceKind::None;
                }
                bad.inline_design_json = serializeDesignSpecJson(bad_spec);
                break;
            }
            default: {
                // Empty destination key in both output_key and JSON tensor_key
                DesignSpec no_key = decodeFuzzTensorDesignSpec(dm, draw_input(false));
                no_key.tensor_key.clear();
                bad.output_key.clear();
                bad.inline_design_json = serializeDesignSpecJson(no_key);
                break;
            }
        }
        return rfl::json::write(bad);
    }

    DesignSpec spec = decodeFuzzTensorDesignSpec(dm, draw_input(false));
    for (int attempt = 0; attempt < 3 && !CompiledTensorDesignPlan::compile(dm, spec).has_value();
         ++attempt) {
        spec = decodeFuzzTensorDesignSpec(dm, draw_input(false));
    }

    std::string dest_key = "td_out_" + std::to_string(++next_symbol_serial);
    if ((rng() % 3ULL) == 0ULL) {
        auto const all_live = collectNonMediaLiveContainers(dm);
        std::vector<std::string> candidate_tensors;
        for (LiveContainerEntry const & entry: all_live) {
            if (entry.data_type != DM_DataType::Tensor || entry.key == spec.row_source.data_key) {
                continue;
            }
            bool const used_by_col = std::ranges::any_of(
                    spec.columns, [&](auto const & col) { return col.source_key == entry.key; });
            if (!used_by_col) {
                candidate_tensors.push_back(entry.key);
            }
        }
        if (!candidate_tensors.empty()) {
            dest_key = candidate_tensors[randomIndex(rng, candidate_tensors.size())];
        }
    }

    bool const use_embedded_tensor_key = ((rng() % 4ULL) == 0ULL);
    spec.tensor_key = dest_key;

    commands::BuildTensorDesignParams params;
    params.output_key = use_embedded_tensor_key ? std::string{} : dest_key;
    params.materialize = ((rng() & 1ULL) != 0ULL);
    if ((rng() % 3ULL) == 0ULL) {
        auto const clocks = collectLiveClockKeys(dm);
        if (!clocks.empty()) {
            params.output_time_key = clocks[randomIndex(rng, clocks.size())];
        }
    }

    std::string const spec_json = serializeDesignSpecJson(spec);
    switch (randomIndex(rng, 3U)) {
        case 0U: {
            auto const path = scratch_pool.rootDir() /
                              ("tensor_design_" + std::to_string(++next_symbol_serial) + ".json");
            std::ofstream ofs(path);
            ofs << spec_json;
            params.design_json_path = path.string();
            break;
        }
        case 1U:
            if (auto parsed = rfl::json::read<rfl::Generic>(spec_json)) {
                params.inline_design = std::move(parsed.value());
            } else {
                params.inline_design_json = spec_json;
            }
            break;
        default:
            params.inline_design_json = spec_json;
            break;
    }

    return rfl::json::write(params);
}

std::string synthesizePropagateUncertaintyCommandJson(
        DataManager & dm,
        std::mt19937_64 & rng,
        std::uint64_t & next_symbol_serial,
        double const negative_fault_probability) {
    using Neuralyzer::Diagnostics::CompiledShadowDag;
    using Neuralyzer::Entity::Lineage::OpInputKind;

    std::uniform_real_distribution<double> u01(0.0, 1.0);
    bool const inject_fault = (u01(rng) < negative_fault_probability);

    auto const all_live = collectNonMediaLiveContainers(dm);
    EntityRegistry const * reg = dm.getEntityRegistry();

    auto emit_negative_fault = [&](std::string const & target_key_hint) -> std::string {
        commands::PropagateUncertaintyParams bad;
        bad.target_key = target_key_hint.empty()
                                 ? (all_live.empty() ? std::string{"__missing_unc_target__"}
                                                     : all_live.front().key)
                                 : target_key_hint;
        bad.output_key = "unc_bad_" + std::to_string(++next_symbol_serial);
        bad.num_draws = 4U;
        bad.root_uncertainties = {
                commands::RootUncertaintyInput{.data_key = bad.target_key, .isotropic_sd = 0.05}};

        switch (randomIndex(rng, 6U)) {
            case 0U:
                bad.target_key = "__missing_unc_target__";
                break;
            case 1U:
                bad.output_key.clear();
                bad.output_draws_key = std::nullopt;
                break;
            case 2U:
                bad.output_draws_key = bad.output_key;
                break;
            case 3U:
                bad.confidence_level = 1.25;
                break;
            case 4U:
                bad.feature_col = 9999U;
                break;
            default:
                bad.root_uncertainties.clear();
                break;
        }
        return rfl::json::write(bad);
    };

    if (inject_fault) {
        std::string hint;
        for (LiveContainerEntry const & entry: all_live) {
            if (entry.data_type == DM_DataType::Tensor || entry.data_type == DM_DataType::Analog) {
                hint = entry.key;
                break;
            }
        }
        return emit_negative_fault(hint);
    }

    auto is_perturbable_live_root = [&](EntityId const cid) -> bool {
        if (!cid.isValid() || !dm.hasData(cid)) {
            return false;
        }
        switch (dm.getType(cid)) {
            case DM_DataType::Points: {
                auto const p = dm.getData<PointData>(cid);
                return p != nullptr && p->getTotalEntryCount() > 0U;
            }
            case DM_DataType::Analog: {
                auto const a = dm.getData<AnalogTimeSeries>(cid);
                return a != nullptr && a->getNumSamples() > 0U;
            }
            case DM_DataType::Tensor: {
                auto const t = dm.getData<TensorData>(cid);
                return t != nullptr && t->ndim() == 2U && t->numRows() > 0U &&
                       t->numColumns() > 0U;
            }
            default:
                return false;
        }
    };

    struct UncertaintyCandidate {
        std::string target_key;
        EntityId target_id{0};
        std::size_t num_cols = 1U;
        std::vector<std::string> root_keys;
        std::vector<EntityId> root_ids;
        bool has_temporal_or_global_coupling = false;
    };

    std::optional<UncertaintyCandidate> chosen_candidate;
    if (reg != nullptr) {
        // Shuffle eligible Analog/Tensor entries and stop on the first replayable DAG candidate
        // instead of compiling & evaluating every container in the workspace.
        std::vector<std::size_t> order;
        order.reserve(all_live.size());
        for (std::size_t idx = 0U; idx < all_live.size(); ++idx) {
            if (all_live[idx].data_type == DM_DataType::Analog ||
                all_live[idx].data_type == DM_DataType::Tensor) {
                order.push_back(idx);
            }
        }
        std::ranges::shuffle(order, rng);

        for (std::size_t const idx: order) {
            LiveContainerEntry const & entry = all_live[idx];
            std::size_t target_cols = 0U;
            if (entry.data_type == DM_DataType::Analog) {
                auto const a = dm.getData<AnalogTimeSeries>(entry.container_id);
                if (a == nullptr || a->getNumSamples() == 0U) {
                    continue;
                }
                target_cols = 1U;
            } else {
                auto const t = dm.getData<TensorData>(entry.container_id);
                if (t == nullptr || t->ndim() != 2U || t->numRows() == 0U ||
                    t->numColumns() == 0U) {
                    continue;
                }
                target_cols = t->numColumns();
            }

            auto const prod = reg->findProducerOp(
                    VersionedEntityId{.id = entry.container_id, .version = 0U});
            if (!prod.has_value() || prod->steps.empty() ||
                prod->steps.front().operation_name == "PropagateUncertainty") {
                continue;
            }

            std::vector<VersionedEntityId> queue{
                    VersionedEntityId{.id = entry.container_id, .version = 0U}};
            std::vector<EntityId> visited{entry.container_id};
            std::vector<EntityId> leaf_source_roots;
            std::vector<EntityId> all_perturbable_roots;

            while (!queue.empty()) {
                VersionedEntityId const cur = queue.back();
                queue.pop_back();
                auto const op = reg->findProducerOp(cur);
                if (!op.has_value()) {
                    continue;
                }
                for (auto const & in_edge: op->inputs) {
                    if (in_edge.kind != OpInputKind::DataContainer ||
                        !in_edge.source.id.isValid()) {
                        continue;
                    }
                    EntityId const src_id = in_edge.source.id;
                    if (std::ranges::find(visited, src_id) != visited.end()) {
                        continue;
                    }
                    visited.push_back(src_id);
                    bool const has_upstream_op = reg->findProducerOp(in_edge.source).has_value();
                    if (is_perturbable_live_root(src_id) && !reg->containerName(src_id).empty()) {
                        all_perturbable_roots.push_back(src_id);
                        if (!has_upstream_op) {
                            leaf_source_roots.push_back(src_id);
                        }
                    }
                    queue.push_back(in_edge.source);
                }
            }

            if (all_perturbable_roots.empty()) {
                continue;
            }

            // Prefer true upstream source roots so CompiledShadowDag exercises multi-hop subgraphs
            // instead of halting at 1-hop perturbable intermediates; fall back if only intermediates
            // are perturbable or replayable.
            auto dag_res =
                    !leaf_source_roots.empty()
                            ? CompiledShadowDag::compile(
                                      dm,
                                      VersionedEntityId{.id = entry.container_id, .version = 0U},
                                      leaf_source_roots)
                            : std::expected<CompiledShadowDag, std::string>{
                                      std::unexpected(std::string{"no leaf source roots"})};
            if (!dag_res.has_value()) {
                dag_res = CompiledShadowDag::compile(
                        dm,
                        VersionedEntityId{.id = entry.container_id, .version = 0U},
                        all_perturbable_roots);
            }
            if (!dag_res.has_value()) {
                continue;
            }
            OverlayPayloadProvider probe(&dm);
            if (!dag_res->evaluateOnce(probe).has_value()) {
                continue;
            }

            UncertaintyCandidate cand;
            cand.target_key = entry.key;
            cand.target_id = entry.container_id;
            cand.num_cols = target_cols;
            cand.has_temporal_or_global_coupling = dag_res->hasTemporalOrGlobalCoupling();
            for (VersionedEntityId const r_vid: dag_res->matchedRootVids()) {
                std::string const r_name = reg->containerName(r_vid.id);
                if (!r_name.empty()) {
                    cand.root_keys.push_back(r_name);
                    cand.root_ids.push_back(r_vid.id);
                }
            }
            if (!cand.root_keys.empty()) {
                chosen_candidate = std::move(cand);
                break;
            }
        }
    }

    if (!chosen_candidate.has_value()) {
        return emit_negative_fault({});
    }

    UncertaintyCandidate const & cand = *chosen_candidate;
    commands::PropagateUncertaintyParams params;
    params.target_key = cand.target_key;
    params.strategy = (!cand.has_temporal_or_global_coupling && ((rng() % 3ULL) == 0ULL))
                              ? "interval"
                              : "ensemble";
    params.num_draws = 3U + randomIndex(rng, 4U);
    params.seed = rng();
    params.confidence_level = ((rng() & 1ULL) != 0ULL) ? 0.95 : 0.90;
    params.feature_col = randomIndex(rng, cand.num_cols);
    params.source_label =
            ((rng() % 3ULL) == 0ULL) ? "tracker_keypoint_jitter" : "input_measurement";

    std::size_t const n_roots =
            1U + randomIndex(rng, std::min<std::size_t>(cand.root_keys.size(), 3U));
    for (std::size_t i = 0U; i < n_roots; ++i) {
        bool const zero_noise = ((rng() % 6ULL) == 0ULL);
        double const iso_sd =
                zero_noise ? 0.0 : (0.01 * static_cast<double>(1U + randomIndex(rng, 10U)));
        double const shared_sd =
                (zero_noise || ((rng() & 1ULL) == 0ULL))
                        ? 0.0
                        : (0.01 * static_cast<double>(1U + randomIndex(rng, 5U)));
        params.root_uncertainties.push_back(commands::RootUncertaintyInput{
                .data_key = cand.root_keys[i],
                .isotropic_sd = iso_sd,
                .shared_offset_sd = shared_sd});
    }

    std::vector<std::string> reusable_tensors;
    for (LiveContainerEntry const & entry: all_live) {
        if (entry.data_type != DM_DataType::Tensor || entry.container_id == cand.target_id) {
            continue;
        }
        if (std::ranges::find(cand.root_ids, entry.container_id) == cand.root_ids.end()) {
            reusable_tensors.push_back(entry.key);
        }
    }

    std::string sum_key = "unc_sum_" + std::to_string(++next_symbol_serial);
    std::string draws_key = "unc_draws_" + std::to_string(++next_symbol_serial);
    if (!reusable_tensors.empty() && ((rng() % 4ULL) == 0ULL)) {
        sum_key = reusable_tensors[randomIndex(rng, reusable_tensors.size())];
    }

    switch (randomIndex(rng, 3U)) {
        case 0U:
            params.output_key = std::move(sum_key);
            params.output_draws_key = std::nullopt;
            break;
        case 1U:
            params.output_key.clear();
            params.output_draws_key = std::move(draws_key);
            break;
        default:
            params.output_key = std::move(sum_key);
            params.output_draws_key = std::move(draws_key);
            break;
    }

    return rfl::json::write(params);
}

}// namespace Neuralyzer::Entity::OracleV2
