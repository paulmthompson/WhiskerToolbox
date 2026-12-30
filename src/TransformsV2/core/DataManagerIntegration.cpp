#include "DataManagerIntegration.hpp"

#include "DataManager/utils/DataManagerMerge.hpp"

#include "DataManager/utils/ContainerElementMapping.hpp"
#include "algorithms/AnalogIntervalPeak/AnalogIntervalPeak.hpp"
#include "algorithms/DigitalIntervalBoolean/DigitalIntervalBoolean.hpp"
#include "algorithms/IntervalReduction/IntervalReduction.hpp"
#include "algorithms/SpikeWaveformExtraction/SpikeWaveformExtraction.hpp"
#include "core/ElementRegistry.hpp"
#include "core/RegisteredTransforms.hpp"
#include "core/TransformCouplingCatalog.hpp"
#include "core/TransformPipeline.hpp"
#include "detail/ContainerMappingDerivation.hpp"
#include "detail/FlatZipView.hpp"
#include "detail/PipelineOutputBuilder.hpp"
#include "io/ParameterIO.hpp"// loadParametersForTransform
#include "io/PipelineLoader.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "DataManager/DataManager.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Media/Media_Data.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "transforms/Lines/Line_Clip/line_clip.hpp"

#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <ranges>
#include <system_error>
#include <type_traits>

#include <nlohmann/json.hpp>
#include <rfl/json.hpp>

namespace Neuralyzer::Transforms::V2 {

using Neuralyzer::TypeTraits::ElementForSafe_t;
using Neuralyzer::TypeTraits::has_element_type_v;

// ============================================================================
// DataManagerPipelineExecutor Implementation
// ============================================================================

DataManagerPipelineExecutor::DataManagerPipelineExecutor(DataManager * data_manager)
    : data_manager_(data_manager) {
    assert(data_manager_ != nullptr && "DataManager cannot be null");
}

bool DataManagerPipelineExecutor::loadFromJson(nlohmann::json const & json_config) {
    if (json_config.is_discarded() || !json_config.is_object()) {
        std::cerr << "Error loading V2 pipeline from JSON: expected JSON object" << std::endl;
        return false;
    }
    clear();
    return parseJsonFormat(json_config);
}

bool DataManagerPipelineExecutor::loadFromJsonFile(std::string const & json_file_path) {
    std::error_code ec;
    if (std::filesystem::is_directory(json_file_path, ec)) {
        std::cerr << "Failed to open JSON file (path is a directory): " << json_file_path << std::endl;
        return false;
    }

    std::ifstream file(json_file_path);
    if (!file.is_open()) {
        std::cerr << "Failed to open JSON file: " << json_file_path << std::endl;
        return false;
    }

    nlohmann::json const json_config =
            nlohmann::json::parse(file, nullptr, /*allow_exceptions=*/false);
    if (json_config.is_discarded()) {
        std::cerr << "Error parsing V2 pipeline JSON file: " << json_file_path << std::endl;
        return false;
    }
    return loadFromJson(json_config);
}

bool DataManagerPipelineExecutor::parseJsonFormat(nlohmann::json const & json_config) {
    // Handle the nested "steps" format (V1-compatible)
    if (json_config.contains("steps") && json_config["steps"].is_array()) {
        // Parse metadata if present
        if (json_config.contains("metadata") && json_config["metadata"].is_object()) {
            auto const & meta_json = json_config["metadata"];
            DataManagerPipelineMetadata meta;
            if (meta_json.contains("name") && meta_json["name"].is_string())
                meta.name = meta_json["name"].get<std::string>();
            if (meta_json.contains("description") && meta_json["description"].is_string())
                meta.description = meta_json["description"].get<std::string>();
            if (meta_json.contains("version") && meta_json["version"].is_string())
                meta.version = meta_json["version"].get<std::string>();
            if (meta_json.contains("author") && meta_json["author"].is_string())
                meta.author = meta_json["author"].get<std::string>();
            metadata_ = meta;
        }

        // Parse steps
        for (auto const & step_json: json_config["steps"]) {
            if (!step_json.is_object()) {
                std::cerr << "Step entry in 'steps' array must be a JSON object" << std::endl;
                return false;
            }
            DataManagerStepDescriptor step;

            // Required fields
            if (!step_json.contains("step_id") || !step_json["step_id"].is_string()) {
                std::cerr << "Step missing required 'step_id' field" << std::endl;
                return false;
            }
            step.step_id = step_json["step_id"].get<std::string>();

            if (!step_json.contains("transform_name") || !step_json["transform_name"].is_string()) {
                std::cerr << "Step '" << step.step_id << "' missing required 'transform_name' field" << std::endl;
                return false;
            }
            step.transform_name = step_json["transform_name"].get<std::string>();

            if (!step_json.contains("input_key") || !step_json["input_key"].is_string()) {
                std::cerr << "Step '" << step.step_id << "' missing required 'input_key' field" << std::endl;
                return false;
            }
            step.input_key = step_json["input_key"].get<std::string>();

            // Optional fields
            if (step_json.contains("output_key") && step_json["output_key"].is_string()) {
                step.output_key = step_json["output_key"].get<std::string>();
            }

            // Parse additional_input_keys for multi-input transforms
            if (step_json.contains("additional_input_keys") && step_json["additional_input_keys"].is_array()) {
                std::vector<std::string> additional_keys;
                for (auto const & key_json: step_json["additional_input_keys"]) {
                    if (key_json.is_string()) {
                        additional_keys.push_back(key_json.get<std::string>());
                    }
                }
                if (!additional_keys.empty()) {
                    step.additional_input_keys = std::move(additional_keys);
                }
            }

            if (step_json.contains("parameters") && step_json["parameters"].is_object()) {
                // Convert nlohmann::json to rfl::Generic
                std::string const params_str = step_json["parameters"].dump();
                auto generic_result = rfl::json::read<rfl::Generic>(params_str);
                if (generic_result) {
                    step.parameters = generic_result.value();
                }
            }

            if (step_json.contains("description") && step_json["description"].is_string()) {
                step.description = step_json["description"].get<std::string>();
            }

            if (step_json.contains("output_time_key") && step_json["output_time_key"].is_string()) {
                step.output_time_key = step_json["output_time_key"].get<std::string>();
            }

            if (step_json.contains("enabled") && step_json["enabled"].is_boolean()) {
                step.enabled = step_json["enabled"].get<bool>();
            }

            if (step_json.contains("phase") && step_json["phase"].is_number_integer()) {
                step.phase = step_json["phase"].get<int>();
            }

            steps_.push_back(std::move(step));
        }

        return true;
    }

    std::cerr << "V2 Pipeline JSON must contain a 'steps' array" << std::endl;
    return false;
}

V2PipelineResult DataManagerPipelineExecutor::execute(V2PipelineProgressCallback const & progress_callback) {
    auto start_time = std::chrono::high_resolution_clock::now();

    V2PipelineResult result;
    result.total_steps = static_cast<int>(steps_.size());
    result.step_results.reserve(steps_.size());

    if (data_manager_ == nullptr) {
        result.success = false;
        result.error_message = "DataManager is null";
        return result;
    }

    temporary_data_.clear();
    temporary_provenance_.clear();

    for (size_t i = 0; i < steps_.size(); ++i) {
        auto const & step = steps_[i];

        if (step.enabled.has_value() && !step.enabled.value()) {
            continue;
        }

        if (progress_callback) {
            int const overall_progress = static_cast<int>((i * 100) / steps_.size());
            progress_callback(static_cast<int>(i), step.transform_name, 0, overall_progress);
        }

        auto step_result = executeStep(i);
        result.step_results.push_back(step_result);

        if (!step_result.success) {
            result.success = false;
            result.error_message = "Step '" + step.step_id + "' failed: " + step_result.error_message;
            break;
        }

        result.steps_completed++;
    }

    if (result.steps_completed == result.total_steps) {
        result.success = true;
    }

    if (progress_callback) {
        progress_callback(result.total_steps - 1, "Complete", 100, 100);
    }

    auto end_time = std::chrono::high_resolution_clock::now();
    result.total_execution_time_ms =
            std::chrono::duration<double, std::milli>(end_time - start_time).count();

    return result;
}

V2StepResult DataManagerPipelineExecutor::executeStep(
        size_t step_index,
        std::function<void(int)> const & /*progress_callback*/) {
    auto start_time = std::chrono::high_resolution_clock::now();

    V2StepResult result;

    if (step_index >= steps_.size()) {
        result.success = false;
        result.error_message = "Step index out of range";
        return result;
    }

    if (data_manager_ == nullptr) {
        result.success = false;
        result.error_message = "DataManager is null";
        return result;
    }

    auto const & step = steps_[step_index];
    result.output_key = step.output_key.value_or("");

    std::optional<DataTypeVariant> output_data;
    PipelineExecutionProvenance step_prov;
    std::uint16_t step_mapping_slot = 0U;

    // Check if this is a multi-input step
    if (step.isMultiInput()) {
        output_data = executeMultiInputStep(
                step_index, &step_prov, &step_mapping_slot, nullptr);
        if (!output_data.has_value()) {
            result.success = false;
            result.error_message = "Multi-input transform '" + step.transform_name + "' failed to execute";
            return result;
        }
    } else {
        auto input_data = getInputData(step.input_key);
        if (!input_data.has_value()) {
            result.success = false;
            result.error_message = "Input data '" + step.input_key + "' not found in DataManager";
            return result;
        }

        output_data = executeTransform(
                step.transform_name, input_data.value(), step.parameters, &step_prov);
        if (!output_data.has_value()) {
            result.success = false;
            result.error_message = "Transform '" + step.transform_name + "' failed to execute";
            return result;
        }
    }

    // Assemble upstream inputs (fusing through unbound temporary_data_ steps when present)
    using namespace Neuralyzer::Entity::Lineage;
    PendingStepProvenance pending;
    pending.execution = std::move(step_prov);
    pending.mapping_input_slot = step_mapping_slot;

    auto const input_keys = step.getAllInputKeys();
    if (input_keys.size() == 1U) {
        if (auto const tmp_it = temporary_provenance_.find(input_keys[0]);
            tmp_it != temporary_provenance_.end()) {
            PendingStepProvenance const & up = tmp_it->second;
            pending.inputs = up.inputs;
            pending.mapping_input_slot = up.mapping_input_slot;

            // Compose flat-index mapping across the unbound temporary hop
            pending.execution.mapping = composeFlatIndexMappings(
                    up.execution.mapping, pending.execution.mapping);

            pending.execution.stencil = composeCouplingStencils(
                    up.execution.stencil, pending.execution.stencil);
            std::vector<StepRecipe> combined_steps = up.execution.steps;
            combined_steps.insert(
                    combined_steps.end(),
                    pending.execution.steps.begin(),
                    pending.execution.steps.end());
            pending.execution.steps = std::move(combined_steps);
        }
    }

    if (pending.inputs.empty()) {
        for (std::size_t slot = 0U; slot < input_keys.size(); ++slot) {
            VersionedEntityId const vid =
                    snapshotHostedContainerVersion(*data_manager_, input_keys[slot]);
            if (vid.isValid()) {
                pending.inputs.push_back(OpInputEdge{
                        .source = vid,
                        .kind = OpInputKind::DataContainer,
                        .input_slot_idx = static_cast<std::uint16_t>(slot)});
            } else if (auto const tmp_it = temporary_provenance_.find(input_keys[slot]);
                       tmp_it != temporary_provenance_.end()) {
                for (OpInputEdge edge: tmp_it->second.inputs) {
                    if (edge.kind == OpInputKind::DataContainer) {
                        edge.input_slot_idx = static_cast<std::uint16_t>(slot);
                    }
                    pending.inputs.push_back(edge);
                }
            }
        }
    }

    if (step.output_time_key.has_value() && !step.output_time_key->empty()) {
        VersionedEntityId const clk_vid =
                snapshotHostedClockVersion(*data_manager_, TimeKey(*step.output_time_key));
        if (clk_vid.isValid()) {
            pending.inputs.push_back(OpInputEdge{
                    .source = clk_vid,
                    .kind = OpInputKind::TimeFrameClock,
                    .input_slot_idx = 0U});
        }
    }

    // Store output data (committing OpNode strictly when stored to a bound DataManager container)
    if (step.output_key.has_value() && !step.output_key->empty()) {
        VersionedEntityId const prev_out_vid =
                snapshotHostedContainerVersion(*data_manager_, *step.output_key);

        auto store_error = storeOutputData(
                *step.output_key, output_data.value(),
                step.step_id, step.input_key, step.output_time_key);
        if (!store_error.empty()) {
            result.success = false;
            result.error_message = store_error;
            return result;
        }

        VersionedEntityId const new_out_vid =
                snapshotHostedContainerVersion(*data_manager_, *step.output_key);
        if (new_out_vid.isValid()) {
            bool const was_in_place_merge =
                    prev_out_vid.isValid() && prev_out_vid.id == new_out_vid.id;
            if (was_in_place_merge && prev_out_vid.version == new_out_vid.version) {
                // No-op merge did not advance container revision
            } else {
                if (was_in_place_merge) {
                    bool already_listed = false;
                    for (OpInputEdge const & e: pending.inputs) {
                        if (e.kind == OpInputKind::DataContainer && e.source == prev_out_vid) {
                            already_listed = true;
                            break;
                        }
                    }
                    if (!already_listed) {
                        pending.inputs.push_back(OpInputEdge{
                                .source = prev_out_vid,
                                .kind = OpInputKind::DataContainer,
                                .input_slot_idx = static_cast<std::uint16_t>(input_keys.size())});
                    }
                    pending.execution.mapping = TimeGroupedMapping{
                            .kind = TimeGroupKind::AllToOneByTime,
                            .retained_src_frame_rle = {}};
                }
                static_cast<void>(commitHostedPipelineOpNode(
                        *data_manager_,
                        *step.output_key,
                        pending.inputs,
                        pending.execution,
                        pending.mapping_input_slot));
            }
        }
    } else {
        // Unbound temporary intermediate: zero EntityRegistry locks or OpNode allocations
        temporary_data_[step.step_id] = output_data.value();
        temporary_provenance_[step.step_id] = std::move(pending);
    }

    result.success = true;

    auto end_time = std::chrono::high_resolution_clock::now();
    result.execution_time_ms = std::chrono::duration<double, std::milli>(end_time - start_time).count();

    return result;
}

std::vector<std::string> DataManagerPipelineExecutor::validate() const {
    std::vector<std::string> errors;

    auto & registry = ElementRegistry::instance();

    for (size_t i = 0; i < steps_.size(); ++i) {
        auto const & step = steps_[i];

        // Check transform exists
        if (!registry.hasTransform(step.transform_name)) {
            errors.push_back("Step " + std::to_string(i) + " ('" + step.step_id +
                             "'): Transform '" + step.transform_name + "' not found in V2 registry");
        }

        // Check input_key is not empty
        if (step.input_key.empty()) {
            errors.push_back("Step " + std::to_string(i) + " ('" + step.step_id +
                             "'): input_key is empty");
        }
    }

    return errors;
}

void DataManagerPipelineExecutor::clear() {
    steps_.clear();
    metadata_.reset();
    temporary_data_.clear();
    temporary_provenance_.clear();
}

std::optional<DataTypeVariant> DataManagerPipelineExecutor::getInputData(std::string const & input_key) {
    // First check temporary data
    auto temp_it = temporary_data_.find(input_key);
    if (temp_it != temporary_data_.end()) {
        return temp_it->second;
    }

    // Then check DataManager
    auto data_variant = data_manager_->getDataVariant(input_key);
    if (data_variant.has_value()) {
        return data_variant;
    }

    return std::nullopt;
}

namespace {

/// @brief Get the sample count from a data variant for size validation.
/// Returns std::nullopt for types where 1:1 sample-to-frame validation is not meaningful.
std::optional<int64_t> getOutputSampleCount(DataTypeVariant const & data) {
    return std::visit([](auto const & data_ptr) -> std::optional<int64_t> {
        if (!data_ptr) {
            return std::nullopt;
        }
        using T = std::remove_cv_t<std::remove_reference_t<decltype(*data_ptr)>>;
        if constexpr (std::is_same_v<T, AnalogTimeSeries>) {
            return static_cast<int64_t>(data_ptr->getNumSamples());
        } else if constexpr (std::is_same_v<T, TensorData>) {
            return static_cast<int64_t>(data_ptr->numRows());
        } else {
            return std::nullopt;
        }
    },
                      data);
}

[[nodiscard]] std::optional<std::size_t> getVariantElementOrRowCount(DataTypeVariant const & data) {
    return std::visit(
            [](auto const & data_ptr) -> std::optional<std::size_t> {
                if (!data_ptr) {
                    return std::nullopt;
                }
                using T = std::remove_cv_t<std::remove_reference_t<decltype(*data_ptr)>>;
                if constexpr (std::is_same_v<T, AnalogTimeSeries>) {
                    return data_ptr->getNumSamples();
                } else if constexpr (std::is_same_v<T, MaskData> ||
                                     std::is_same_v<T, LineData> ||
                                     std::is_same_v<T, PointData> ||
                                     std::is_same_v<T, RaggedAnalogTimeSeries>) {
                    return data_ptr->getTotalEntryCount();
                } else if constexpr (std::is_same_v<T, DigitalEventSeries> ||
                                     std::is_same_v<T, DigitalIntervalSeries>) {
                    return data_ptr->size();
                } else if constexpr (std::is_same_v<T, TensorData>) {
                    return data_ptr->numRows();
                } else {
                    return std::nullopt;
                }
            },
            data);
}

}// anonymous namespace

std::string DataManagerPipelineExecutor::storeOutputData(
        std::string const & output_key,
        DataTypeVariant const & data,
        std::string const & step_id,
        std::string const & input_key,
        std::optional<std::string> const & output_time_key) {

    // Determine the TimeKey to use
    TimeKey time_key("default");

    if (output_time_key.has_value() && !output_time_key->empty()) {
        // Explicit output TimeKey requested — validate it exists
        TimeKey const target_key(output_time_key.value());
        auto target_timeframe = data_manager_->getTime(target_key);
        if (!target_timeframe) {
            return "Step '" + step_id + "': output_time_key '" +
                   output_time_key.value() + "' does not exist in DataManager";
        }

        // Validate output size matches target TimeFrame (for applicable types)
        auto sample_count = getOutputSampleCount(data);
        if (sample_count.has_value()) {
            auto expected = static_cast<int64_t>(target_timeframe->getTotalFrameCount());
            if (sample_count.value() != expected) {
                return "Step '" + step_id + "': output has " +
                       std::to_string(sample_count.value()) +
                       " samples but target TimeFrame '" +
                       output_time_key.value() + "' has " +
                       std::to_string(expected) + " entries";
            }
        }

        time_key = target_key;
    } else {
        // Propagate input's TimeKey (resolving through unbound temporary_data_ steps when present)
        if (!temporary_data_.contains(input_key)) {
            TimeKey const input_time_key = data_manager_->getTimeKey(input_key);
            if (!input_time_key.empty()) {
                time_key = input_time_key;
            }
        } else if (auto const tmp_it = temporary_provenance_.find(input_key);
                   tmp_it != temporary_provenance_.end()) {
            if (auto const * reg = data_manager_->getEntityRegistry()) {
                for (auto const & edge: tmp_it->second.inputs) {
                    if (edge.kind == Neuralyzer::Entity::Lineage::OpInputKind::DataContainer) {
                        auto const meta = reg->containerMeta(edge.source.id);
                        if (meta.has_value() && meta->clock_entity_id.isValid()) {
                            std::string const clk_name = reg->containerName(meta->clock_entity_id);
                            if (!clk_name.empty()) {
                                time_key = TimeKey(clk_name);
                                break;
                            }
                        }
                    }
                }
            }
        }

        if (!data_manager_->getTime(time_key)) {
            std::shared_ptr<TimeFrame> const data_tf = std::visit(
                    [](auto const & ptr) -> std::shared_ptr<TimeFrame> {
                        if (!ptr) {
                            return nullptr;
                        }
                        using T = std::decay_t<decltype(*ptr)>;
                        if constexpr (requires(T const & obj) { obj.getTimeFrame(); }) {
                            return ptr->getTimeFrame();
                        } else {
                            return nullptr;
                        }
                    },
                    data);
            auto const registered_tks = data_manager_->getTimeFrameKeys();
            if (data_tf != nullptr) {
                for (TimeKey const & tk: registered_tks) {
                    if (data_manager_->getTime(tk) == data_tf) {
                        time_key = tk;
                        break;
                    }
                }
            }
            if (!data_manager_->getTime(time_key) && registered_tks.size() == 1U) {
                time_key = registered_tks.front();
            }
        }
    }

    auto const existing = data_manager_->getDataVariant(output_key);
    if (existing.has_value()) {
        if (existing->index() != data.index()) {
            return "Step '" + step_id + "': output_key '" + output_key +
                   "' already exists with a different data type";
        }

        if (supportsMergeOverwrite(data)) {
            std::string merge_error;
            auto const merged =
                    mergeOverwriteData(*data_manager_, output_key, data, merge_error);
            if (!merged.has_value()) {
                if (merge_error.empty()) {
                    merge_error = "mergeOverwriteData failed";
                }
                return "Step '" + step_id + "': " + merge_error;
            }
            return {};
        }
    }

    auto const write_res = data_manager_->writeData(
            output_key,
            data,
            time_key,
            ContainerWriteOptions{
                    .mode = ContainerWriteMode::WholesaleReplacement,
                    .origin = ContainerOrigin::Derived});
    if (!write_res.ok()) {
        return "Step '" + step_id + "': failed to store output '" + output_key +
               "' under TimeKey '" + time_key.str() + "'";
    }

    return {};
}

ComputeContext DataManagerPipelineExecutor::makeComputeContext() const noexcept {
    ComputeContext ctx;
    if (data_manager_ != nullptr) {
        ctx.property_cache = &data_manager_->propertyCache();
        ctx.payload_provider = data_manager_;
        ctx.entity_registry = data_manager_->getEntityRegistry();
    }
    return ctx;
}

std::optional<DataTypeVariant> DataManagerPipelineExecutor::executeTransform(
        std::string const & transform_name,
        DataTypeVariant const & input_data,
        std::optional<rfl::Generic> const & parameters,
        PipelineExecutionProvenance * out_provenance) const {

    auto & registry = ElementRegistry::instance();

    // Check if this is a container transform first
    if (registry.isContainerTransform(transform_name)) {
        return executeContainerTransformDynamic(
                transform_name, input_data, parameters, out_provenance);
    }

    // Get element transform metadata
    auto const * meta = registry.getMetadata(transform_name);
    if (!meta) {
        std::cerr << "Transform '" << transform_name << "' not found in V2 registry" << std::endl;
        return std::nullopt;
    }

    // Build a single-step pipeline
    TransformPipeline pipeline;

    std::string const params_json =
            parameters.has_value() ? rfl::json::write(parameters.value()) : std::string{"{}"};
    auto params_any = Examples::loadParametersForTransform(transform_name, params_json);
    if (!params_any.has_value()) {
        std::cerr << "Failed to load parameters for transform '" << transform_name << "'" << std::endl;
        return std::nullopt;
    }

    auto step_res = Examples::createPipelineStepFromRegistry(registry, transform_name, params_any);
    if (!step_res.has_value()) {
        std::cerr << "Failed to create pipeline step: " << formatPipelineError(step_res.error()) << std::endl;
        return std::nullopt;
    }
    pipeline.addStep(std::move(*step_res));

    // Execute pipeline on the input data
    ComputeContext const ctx = makeComputeContext();
    auto exec_res = (out_provenance != nullptr)
                            ? executePipelineWithProvenance(input_data, pipeline, *out_provenance, ctx)
                            : executePipeline(input_data, pipeline, ctx);
    if (!exec_res.has_value()) {
        std::cerr << "Pipeline execution failed: " << formatPipelineError(exec_res.error()) << std::endl;
        return std::nullopt;
    }
    return std::move(*exec_res);
}

std::optional<DataTypeVariant> DataManagerPipelineExecutor::executeContainerTransformDynamic(
        std::string const & transform_name,
        DataTypeVariant const & input_data,
        std::optional<rfl::Generic> const & parameters,
        PipelineExecutionProvenance * out_provenance) const {

    auto & registry = ElementRegistry::instance();

    // Get container transform metadata
    auto const * meta = registry.getContainerMetadata(transform_name);
    if (!meta) {
        std::cerr << "Container transform '" << transform_name << "' metadata not found" << std::endl;
        return std::nullopt;
    }

    std::string const params_json =
            parameters.has_value() ? rfl::json::write(parameters.value()) : std::string{"{}"};
    std::any const params_any = Examples::loadParametersForTransform(transform_name, params_json);
    if (!params_any.has_value()) {
        std::cerr << "Failed to load parameters for container transform '" << transform_name << "'" << std::endl;
        return std::nullopt;
    }

    ComputeContext ctx = makeComputeContext();
    std::optional<Neuralyzer::Entity::Lineage::MappingDescriptor> emitted_mapping;
    if (out_provenance != nullptr) {
        ctx.output_mapping = &emitted_mapping;
    }
    auto result = registry.executeContainerTransformDynamic(transform_name, input_data, params_any, ctx);
    if (!result.has_value()) {
        std::cerr << "Container transform execution failed: " << formatPipelineError(result.error()) << std::endl;
        return std::nullopt;
    }

    if (out_provenance != nullptr) {
        using namespace Neuralyzer::Entity::Lineage;
        out_provenance->mapping = emitted_mapping.has_value()
                                          ? std::move(*emitted_mapping)
                                          : deriveContainerTransformMapping(input_data, *result);
        out_provenance->stencil =
                TransformCouplingCatalog::instance().resolveStencil(transform_name, params_json);
        out_provenance->steps = {StepRecipe{
                .operation_name = transform_name,
                .params_json = params_json}};
    }
    return std::move(*result);
}

// ============================================================================
// Multi-Input Pipeline Execution Helpers
// ============================================================================

namespace {

[[nodiscard]] Neuralyzer::Entity::Lineage::MappingDescriptor buildZipSlot0Mapping(
        std::size_t slot0_total_count,
        std::span<std::size_t const> surviving_slot0_indices) {
    using namespace Neuralyzer::Entity::Lineage;
    if (surviving_slot0_indices.size() == slot0_total_count) {
        bool identity = true;
        for (std::size_t i = 0U; i < slot0_total_count; ++i) {
            if (surviving_slot0_indices[i] != i) {
                identity = false;
                break;
            }
        }
        if (identity) {
            return AffineBijection1To1{.element_count = slot0_total_count, .src_offset = 0};
        }
    }
    bool strictly_increasing = true;
    for (std::size_t i = 0U; i < surviving_slot0_indices.size(); ++i) {
        if (surviving_slot0_indices[i] >= slot0_total_count ||
            (i > 0U && surviving_slot0_indices[i] <= surviving_slot0_indices[i - 1U])) {
            strictly_increasing = false;
            break;
        }
    }
    if (strictly_increasing) {
        return BitmaskSurvivor1To1::fromSurvivorIndices(
                slot0_total_count, surviving_slot0_indices);
    }
    std::vector<ContiguousIndexRun> runs;
    std::size_t d = 0U;
    while (d < surviving_slot0_indices.size()) {
        std::size_t const run_dst = d;
        std::size_t const run_src = surviving_slot0_indices[d];
        std::size_t count = 1U;
        while (d + count < surviving_slot0_indices.size() &&
               surviving_slot0_indices[d + count] == run_src + count) {
            ++count;
        }
        runs.push_back(ContiguousIndexRun{
                .dst_start = run_dst,
                .src_start = run_src,
                .count = count});
        d += count;
    }
    return PiecewiseRunMap(std::move(runs));
}

/**
 * @brief Helper to execute binary transform on two containers with elements()
 */
template<typename Container1, typename Container2>
auto executeBinaryTransformImpl(
        std::shared_ptr<Container1> const & data1_ptr,
        std::shared_ptr<Container2> const & data2_ptr,
        std::string const & transform_name,
        std::any const & params_any,
        std::vector<DataManagerStepDescriptor> const & steps,
        size_t step_index,
        DataManagerPipelineExecutor const & executor,
        PipelineExecutionProvenance * out_provenance,
        size_t * out_steps_consumed)
        -> std::enable_if_t<
                has_element_type_v<Container1> && has_element_type_v<Container2>,
                std::optional<DataTypeVariant>> {
    auto & registry = ElementRegistry::instance();

    using Element1 = ElementForSafe_t<Container1>;
    using Element2 = ElementForSafe_t<Container2>;
    using TupleType = std::tuple<Element1, Element2>;

    if constexpr (std::is_same_v<Container1, LineData> && std::is_same_v<Container2, LineData>) {
        if (transform_name == "ClipLineAtReference" || transform_name == "ExtendLineAtReference") {
            if (!validateLineClipImageSizes(data1_ptr.get(), data2_ptr.get())) {
                return std::nullopt;
            }
        }
    }

    FlatZipView zip_view(data1_ptr->elements(), data2_ptr->elements());
    if (auto const zip_ok = zip_view.validateBroadcastable(); !zip_ok.has_value()) {
        std::cerr << zip_ok.error().message << std::endl;
        return std::nullopt;
    }

    // Build pipeline - include this step (unless following steps also have explicit output_key in step-by-step mode)
    TransformPipeline pipeline;
    auto pipeline_step = Examples::createPipelineStepFromRegistry(
            registry, transform_name, params_any);
    if (!pipeline_step.has_value()) {
        std::cerr << "Failed to create pipeline step: " << formatPipelineError(pipeline_step.error()) << std::endl;
        return std::nullopt;
    }
    pipeline.addStep(std::move(*pipeline_step));

    // Only fuse subsequent steps when the caller requested multi-step segment consumption
    if (out_steps_consumed != nullptr) {
        for (size_t i = step_index + 1; i < steps.size(); ++i) {
            if (!executor.canFuseStep(i)) break;
            if (!executor.stepsAreChained(i - 1, i)) break;

            auto const & next_step = steps[i];
            std::string const next_json = next_step.parameters.has_value()
                                                  ? rfl::json::write(next_step.parameters.value())
                                                  : std::string{"{}"};
            std::any const next_params =
                    Examples::loadParametersForTransform(next_step.transform_name, next_json);
            if (!next_params.has_value()) break;

            auto next_pipeline_step = Examples::createPipelineStepFromRegistry(
                    registry, next_step.transform_name, next_params);
            if (!next_pipeline_step.has_value()) {
                break;
            }
            pipeline.addStep(std::move(*next_pipeline_step));
        }
        *out_steps_consumed = pipeline.size();
    }

    auto const & head_step = pipeline.getStep(0);
    auto const * head_meta = registry.getMetadata(head_step.transform_name);
    if (!head_meta) {
        return std::nullopt;
    }
    auto head_exec = registry.createTypedExecutor(
            head_step.transform_name,
            TypeTriple{.input_type = std::type_index(typeid(TupleType)),
                       .output_type = head_meta->output_type,
                       .params_type = head_meta->params_type},
            head_step.params);
    if (!head_exec.has_value()) {
        std::cerr << "Failed to create binary head executor: " << formatPipelineError(head_exec.error()) << std::endl;
        return std::nullopt;
    }

    std::vector<std::pair<std::string, std::unique_ptr<IParamExecutor>>> tail_execs;
    tail_execs.reserve(pipeline.size() - 1U);
    for (size_t s = 1U; s < pipeline.size(); ++s) {
        auto const & tstep = pipeline.getStep(s);
        auto const * tmeta = registry.getMetadata(tstep.transform_name);
        if (!tmeta) {
            return std::nullopt;
        }
        auto tail_exec = registry.createTypedExecutor(
                tstep.transform_name,
                TypeTriple{.input_type = tmeta->input_type, .output_type = tmeta->output_type, .params_type = tmeta->params_type},
                tstep.params);
        if (!tail_exec.has_value()) {
            std::cerr << "Failed to create fused tail executor: " << formatPipelineError(tail_exec.error()) << std::endl;
            return std::nullopt;
        }
        tail_execs.emplace_back(tstep.transform_name, std::move(*tail_exec));
    }

    auto const * last_meta = registry.getMetadata(pipeline.getStep(pipeline.size() - 1U).transform_name);
    if (!last_meta) {
        return std::nullopt;
    }

    auto populate_binary_provenance = [&](std::span<std::size_t const> surviving_src1) {
        if (out_provenance == nullptr) {
            return;
        }
        out_provenance->mapping = buildZipSlot0Mapping(zip_view.size1(), surviving_src1);
        out_provenance->steps.clear();
        Neuralyzer::Entity::Lineage::CouplingStencil composed{
                Neuralyzer::Entity::Lineage::PointwiseCoupling{}};
        auto const & catalog = TransformCouplingCatalog::instance();
        for (size_t s = 0U; s < pipeline.size(); ++s) {
            auto const & pstep = pipeline.getStep(s);
            std::string const pjson =
                    registry.serializeParameters(pstep.transform_name, pstep.params);
            composed = composeCouplingStencils(
                    composed, catalog.resolveStencil(pstep.transform_name, pjson));
            out_provenance->steps.push_back(Neuralyzer::Entity::Lineage::StepRecipe{
                    .operation_name = pstep.transform_name,
                    .params_json = pjson});
        }
        out_provenance->stencil = composed;
    };

    auto run_and_collect = [&]<typename OutContainer, typename OutElem>() -> std::optional<DataTypeVariant> {
        PipelineOutputBuilder<OutContainer, OutElem> builder(
                data1_ptr->getTimeFrame(), zip_view.size1());
        std::vector<std::size_t> surviving_src1;
        if (out_provenance != nullptr) {
            surviving_src1.reserve(zip_view.size1());
        }

        for (auto it = zip_view.begin(); it != zip_view.end(); ++it) {
            auto const & [time, e1, e2] = *it;
            std::any tuple_any{std::make_tuple(e1, e2)};
            auto head_out = (*head_exec)->executeAny(head_step.transform_name, tuple_any);
            if (!head_out.has_value()) {
                std::cerr << "Binary pipeline execution failed: " << formatPipelineError(head_out.error()) << std::endl;
                return std::nullopt;
            }
            ElementVariant current = std::move(*head_out);
            for (auto const & [tname, texec]: tail_execs) {
                auto tail_out = texec->execute(tname, current);
                if (!tail_out.has_value()) {
                    std::cerr << "Binary pipeline tail execution failed: " << formatPipelineError(tail_out.error()) << std::endl;
                    return std::nullopt;
                }
                current = std::move(*tail_out);
            }
            if (auto const * val = std::get_if<OutElem>(&current)) {
                std::size_t const before = builder.size();
                builder.add(time, *val);
                if (out_provenance != nullptr && builder.size() > before) {
                    surviving_src1.push_back(it.currentSourceIndex1());
                }
            }
        }

        populate_binary_provenance(surviving_src1);
        auto output = builder.finalize();
        if constexpr (requires { data1_ptr->getImageSize(); output->setImageSize(data1_ptr->getImageSize()); }) {
            output->setImageSize(data1_ptr->getImageSize());
        }
        return DataTypeVariant{std::move(output)};
    };

    if (last_meta->output_type == typeid(float)) {
        return run_and_collect.template operator()<RaggedAnalogTimeSeries, float>();
    }
    if (last_meta->output_type == typeid(Line2D)) {
        return run_and_collect.template operator()<LineData, Line2D>();
    }
    if (last_meta->output_type == typeid(Point2D<float>)) {
        return run_and_collect.template operator()<PointData, Point2D<float>>();
    }
    if (last_meta->output_type == typeid(Mask2D)) {
        return run_and_collect.template operator()<MaskData, Mask2D>();
    }

    std::cerr << "Unsupported output type for multi-input transform" << std::endl;
    return std::nullopt;
}

/**
 * @brief Fallback for unsupported container types
 */
template<typename Container1, typename Container2>
auto executeBinaryTransformImpl(
        std::shared_ptr<Container1> const &,
        std::shared_ptr<Container2> const &,
        std::string const &,
        std::any const &,
        std::vector<DataManagerStepDescriptor> const &,
        size_t,
        DataManagerPipelineExecutor const &,
        PipelineExecutionProvenance *,
        size_t *)
        -> std::enable_if_t<
                !(has_element_type_v<Container1> && has_element_type_v<Container2>),
                std::optional<DataTypeVariant>> {
    std::cerr << "Container types do not support element-level transforms" << std::endl;
    return std::nullopt;
}

// ============================================================================
// Binary Container Transform Execution Helper
// ============================================================================

/**
 * @brief Execute a binary container transform with type dispatch
 * 
 * This helper handles binary container transforms (like DigitalIntervalBoolean)
 * that operate on two whole containers rather than element-by-element.
 * 
 * Uses std::visit to dispatch to the correct typed execution.
 */
/**
 * @brief Try to execute a binary container transform with a specific output type.
 *
 * The output type must be known at compile time to instantiate the template.
 * Returns std::nullopt if the output_container_type doesn't match Output.
 */
template<typename Container1, typename Container2, typename Output, typename Params>
std::optional<DataTypeVariant> tryExecuteWithOutput(
        ElementRegistry & registry,
        std::string const & transform_name,
        Container1 & data1,
        Container2 & data2,
        Params const & params,
        ComputeContext const & ctx,
        ContainerTransformMetadata const * meta) {

    if (meta->output_container_type != std::type_index(typeid(Output))) {
        return std::nullopt;
    }

    auto result = registry.executeBinaryContainerTransform<
            Container1, Container2, Output, Params>(
            transform_name, data1, data2, params, ctx);
    if (result) {
        return DataTypeVariant{std::move(result)};
    }
    return std::nullopt;
}

template<typename Container1, typename Container2, typename Params>
std::optional<DataTypeVariant> tryExecuteBinaryContainerTransform(
        std::shared_ptr<Container1> const & data1_ptr,
        std::shared_ptr<Container2> const & data2_ptr,
        std::string const & transform_name,
        Params const & params,
        ComputeContext const & ctx) {

    auto & registry = ElementRegistry::instance();

    // Check if this specific combination is registered
    auto const * meta = registry.getContainerMetadata(transform_name);
    if (!meta || !meta->is_multi_input || meta->input_arity != 2) {
        return std::nullopt;
    }

    // Verify input types match what's registered
    bool types_match = false;
    if (meta->individual_input_types.size() >= 2) {
        types_match =
                (meta->individual_input_types[0] == std::type_index(typeid(Container1))) &&
                (meta->individual_input_types[1] == std::type_index(typeid(Container2)));
    }

    if (!types_match) {
        return std::nullopt;
    }

    // DigitalIntervalSeries x DigitalIntervalSeries -> DIS or TensorData
    if constexpr (std::is_same_v<Container1, DigitalIntervalSeries> &&
                  std::is_same_v<Container2, DigitalIntervalSeries>) {
        if (auto r = tryExecuteWithOutput<Container1, Container2, DigitalIntervalSeries, Params>(
                    registry, transform_name, *data1_ptr, *data2_ptr, params, ctx, meta)) {
            return r;
        }
        if (auto r = tryExecuteWithOutput<Container1, Container2, TensorData, Params>(
                    registry, transform_name, *data1_ptr, *data2_ptr, params, ctx, meta)) {
            return r;
        }
    }

    // DigitalIntervalSeries x AnalogTimeSeries -> DES or TensorData
    if constexpr (std::is_same_v<Container1, DigitalIntervalSeries> &&
                  std::is_same_v<Container2, AnalogTimeSeries>) {
        if (auto r = tryExecuteWithOutput<Container1, Container2, DigitalEventSeries, Params>(
                    registry, transform_name, *data1_ptr, *data2_ptr, params, ctx, meta)) {
            return r;
        }
        if (auto r = tryExecuteWithOutput<Container1, Container2, TensorData, Params>(
                    registry, transform_name, *data1_ptr, *data2_ptr, params, ctx, meta)) {
            return r;
        }
    }

    // DigitalIntervalSeries x DigitalEventSeries -> TensorData
    if constexpr (std::is_same_v<Container1, DigitalIntervalSeries> &&
                  std::is_same_v<Container2, DigitalEventSeries>) {
        if (auto r = tryExecuteWithOutput<Container1, Container2, TensorData, Params>(
                    registry, transform_name, *data1_ptr, *data2_ptr, params, ctx, meta)) {
            return r;
        }
    }

    // TensorData x DigitalEventSeries -> TensorData
    if constexpr (std::is_same_v<Container1, TensorData> &&
                  std::is_same_v<Container2, DigitalEventSeries>) {
        if (auto r = tryExecuteWithOutput<Container1, Container2, TensorData, Params>(
                    registry, transform_name, *data1_ptr, *data2_ptr, params, ctx, meta)) {
            return r;
        }
    }

    return std::nullopt;
}

/**
 * @brief Overload for type-erased params (std::any)
 */
template<typename Container1, typename Container2>
std::optional<DataTypeVariant> tryExecuteBinaryContainerTransformAny(
        std::shared_ptr<Container1> const & data1_ptr,
        std::shared_ptr<Container2> const & data2_ptr,
        std::string const & transform_name,
        std::any const & params_any,
        ComputeContext const & ctx) {

    // Try known parameter types for each input type combination

    // DIS x DIS: DigitalIntervalBooleanParams, IntervalReductionParams
    if constexpr (std::is_same_v<Container1, DigitalIntervalSeries> &&
                  std::is_same_v<Container2, DigitalIntervalSeries>) {
        if (auto const * params = std::any_cast<DigitalIntervalBooleanParams>(&params_any)) {
            if (auto r = tryExecuteBinaryContainerTransform(data1_ptr, data2_ptr, transform_name, *params, ctx)) {
                return r;
            }
        }
        if (auto const * params = std::any_cast<IntervalReductionParams>(&params_any)) {
            if (auto r = tryExecuteBinaryContainerTransform(data1_ptr, data2_ptr, transform_name, *params, ctx)) {
                return r;
            }
        }
    }

    // DIS x ATS: AnalogIntervalPeakParams, IntervalReductionParams
    if constexpr (std::is_same_v<Container1, DigitalIntervalSeries> &&
                  std::is_same_v<Container2, AnalogTimeSeries>) {
        if (auto const * params = std::any_cast<AnalogIntervalPeakParams>(&params_any)) {
            if (auto r = tryExecuteBinaryContainerTransform(data1_ptr, data2_ptr, transform_name, *params, ctx)) {
                return r;
            }
        }
        if (auto const * params = std::any_cast<IntervalReductionParams>(&params_any)) {
            if (auto r = tryExecuteBinaryContainerTransform(data1_ptr, data2_ptr, transform_name, *params, ctx)) {
                return r;
            }
        }
    }

    // DIS x DES: IntervalReductionParams
    if constexpr (std::is_same_v<Container1, DigitalIntervalSeries> &&
                  std::is_same_v<Container2, DigitalEventSeries>) {
        if (auto const * params = std::any_cast<IntervalReductionParams>(&params_any)) {
            if (auto r = tryExecuteBinaryContainerTransform(data1_ptr, data2_ptr, transform_name, *params, ctx)) {
                return r;
            }
        }
    }

    // TensorData x DES: SpikeWaveformExtractionParams
    if constexpr (std::is_same_v<Container1, TensorData> &&
                  std::is_same_v<Container2, DigitalEventSeries>) {
        if (auto const * params = std::any_cast<SpikeWaveformExtractionParams>(&params_any)) {
            if (auto r = tryExecuteBinaryContainerTransform(data1_ptr, data2_ptr, transform_name, *params, ctx)) {
                return r;
            }
        }
    }

    return std::nullopt;
}

}// anonymous namespace

// ============================================================================
// Multi-Input Pipeline Execution
// ============================================================================

std::optional<DataTypeVariant> DataManagerPipelineExecutor::executeMultiInputStep(
        size_t step_index,
        PipelineExecutionProvenance * out_provenance,
        std::uint16_t * out_mapping_input_slot,
        size_t * out_steps_consumed) {
    if (step_index >= steps_.size()) {
        return std::nullopt;
    }

    auto const & step = steps_[step_index];
    auto & registry = ElementRegistry::instance();

    auto input_keys = step.getAllInputKeys();
    if (input_keys.size() < 2) {
        std::cerr << "Multi-input step requires at least 2 inputs, got " << input_keys.size() << std::endl;
        return std::nullopt;
    }

    if (input_keys.size() > 2) {
        std::cerr << "Currently only binary (2-input) transforms are supported" << std::endl;
        return std::nullopt;
    }

    auto input1_opt = getInputData(input_keys[0]);
    auto input2_opt = getInputData(input_keys[1]);

    if (!input1_opt.has_value()) {
        std::cerr << "Input data '" << input_keys[0] << "' not found" << std::endl;
        return std::nullopt;
    }
    if (!input2_opt.has_value()) {
        std::cerr << "Input data '" << input_keys[1] << "' not found" << std::endl;
        return std::nullopt;
    }

    std::any params_any;
    std::string params_json = "{}";
    if (step.parameters.has_value()) {
        params_json = rfl::json::write(step.parameters.value());
        params_any = Examples::loadParametersForTransform(step.transform_name, params_json);
    } else {
        params_any = Examples::loadParametersForTransform(step.transform_name, "{}");
    }

    if (!params_any.has_value()) {
        std::cerr << "Failed to load parameters for transform '" << step.transform_name << "'" << std::endl;
        return std::nullopt;
    }

    auto const * container_meta = registry.getContainerMetadata(step.transform_name);
    bool const is_binary_container_transform = container_meta &&
                                               container_meta->is_multi_input &&
                                               container_meta->input_arity == 2;

    if (out_mapping_input_slot != nullptr) {
        *out_mapping_input_slot = 0U;
    }

    return std::visit([&](auto const & data1_ptr) -> std::optional<DataTypeVariant> {
        return std::visit([&](auto const & data2_ptr) -> std::optional<DataTypeVariant> {
            if (!data1_ptr || !data2_ptr) {
                return std::nullopt;
            }

            if (is_binary_container_transform) {
                ComputeContext const ctx = makeComputeContext();
                auto result = tryExecuteBinaryContainerTransformAny(
                        data1_ptr, data2_ptr,
                        step.transform_name, params_any, ctx);
                if (result.has_value()) {
                    if (out_steps_consumed != nullptr) {
                        *out_steps_consumed = 1U;
                    }
                    if (out_provenance != nullptr) {
                        using namespace Neuralyzer::Entity::Lineage;
                        auto const out_count = getVariantElementOrRowCount(*result);
                        auto const in0_count = getVariantElementOrRowCount(*input1_opt);
                        auto const in1_count = getVariantElementOrRowCount(*input2_opt);
                        if (out_count.has_value() && in0_count.has_value() && *out_count == *in0_count) {
                            out_provenance->mapping = AffineBijection1To1{.element_count = *out_count};
                            if (out_mapping_input_slot != nullptr) {
                                *out_mapping_input_slot = 0U;
                            }
                        } else if (out_count.has_value() && in1_count.has_value() && *out_count == *in1_count) {
                            out_provenance->mapping = AffineBijection1To1{.element_count = *out_count};
                            if (out_mapping_input_slot != nullptr) {
                                *out_mapping_input_slot = 1U;
                            }
                        } else {
                            out_provenance->mapping = TimeGroupedMapping{
                                    .kind = TimeGroupKind::AllToOneByTime,
                                    .retained_src_frame_rle = {}};
                            if (out_mapping_input_slot != nullptr) {
                                *out_mapping_input_slot = kAllElementInputSlots;
                            }
                        }
                        out_provenance->stencil =
                                TransformCouplingCatalog::instance().resolveStencil(
                                        step.transform_name, params_json);
                        out_provenance->steps = {StepRecipe{
                                .operation_name = step.transform_name,
                                .params_json = params_json}};
                    }
                    return result;
                }
            }

            return executeBinaryTransformImpl(
                    data1_ptr, data2_ptr,
                    step.transform_name, params_any,
                    steps_, step_index, *this,
                    out_provenance, out_steps_consumed);
        },
                          *input2_opt);
    },
                      *input1_opt);
}

bool DataManagerPipelineExecutor::canFuseStep(size_t step_index) const {
    if (step_index >= steps_.size()) return false;

    auto const & step = steps_[step_index];
    auto & registry = ElementRegistry::instance();

    // Multi-input steps cannot be fused (they start new segments)
    if (step.isMultiInput()) return false;

    // Container transforms cannot be fused
    if (registry.isContainerTransform(step.transform_name)) return false;

    // Check element transform metadata
    auto const * meta = registry.getMetadata(step.transform_name);
    if (!meta) return false;

    // Time-grouped transforms cannot be fused (need all values at a time)
    if (meta->is_time_grouped) return false;

    // Element-level transform - can fuse!
    return true;
}

bool DataManagerPipelineExecutor::stepsAreChained(size_t prev_step, size_t curr_step) const {
    if (prev_step >= steps_.size() || curr_step >= steps_.size()) return false;
    if (curr_step <= prev_step) return false;

    auto const & prev = steps_[prev_step];
    auto const & curr = steps_[curr_step];

    // Current step's input must come from previous step
    std::string const prev_output = prev.output_key.value_or(prev.step_id);
    return curr.input_key == prev_output;
}

std::vector<DataManagerPipelineExecutor::PipelineSegment> DataManagerPipelineExecutor::buildSegments() const {
    std::vector<PipelineSegment> segments;
    auto & registry = ElementRegistry::instance();

    size_t i = 0;
    while (i < steps_.size()) {
        PipelineSegment seg;
        seg.start_step = i;
        seg.is_multi_input = steps_[i].isMultiInput();
        seg.input_keys = steps_[i].getAllInputKeys();

        // Check if first step requires materialization
        bool first_requires_mat = registry.isContainerTransform(steps_[i].transform_name);
        if (auto const * meta = registry.getMetadata(steps_[i].transform_name)) {
            first_requires_mat = first_requires_mat || meta->is_time_grouped;
        }

        // Greedily extend segment while steps are fusible
        size_t j = i + 1;
        while (j < steps_.size() && canFuseStep(j) && stepsAreChained(j - 1, j)) {
            ++j;
        }

        seg.end_step = j;
        seg.output_key = steps_[j - 1].output_key.value_or(steps_[j - 1].step_id);
        seg.requires_materialization = first_requires_mat || (j == i + 1);

        segments.push_back(seg);
        i = j;
    }

    return segments;
}

std::optional<DataTypeVariant> DataManagerPipelineExecutor::executeSegment(
        PipelineSegment const & segment) {
    // For now, delegate to existing step-by-step execution
    // Full segment fusion will be implemented in a future iteration

    if (segment.is_multi_input) {
        size_t consumed = 0U;
        return executeMultiInputStep(segment.start_step, nullptr, nullptr, &consumed);
    }

    // Get input data for first step
    auto input_data = getInputData(steps_[segment.start_step].input_key);
    if (!input_data.has_value()) {
        return std::nullopt;
    }

    // Execute transforms in segment
    DataTypeVariant current_data = *input_data;
    for (size_t i = segment.start_step; i < segment.end_step; ++i) {
        auto const & step = steps_[i];
        auto result = executeTransform(step.transform_name, current_data, step.parameters);
        if (!result.has_value()) {
            return std::nullopt;
        }
        current_data = *result;
    }

    return current_data;
}

// ============================================================================
// V2 Load Data From JSON Config
// ============================================================================

std::vector<DataInfo> load_data_from_json_config_v2(
        DataManager * dm,
        std::string const & json_filepath) {
    std::error_code ec;
    if (std::filesystem::is_directory(json_filepath, ec)) {
        std::cerr << "Failed to open JSON file (path is a directory): " << json_filepath << std::endl;
        return {};
    }

    // Open JSON file
    std::ifstream ifs(json_filepath);
    if (!ifs.is_open()) {
        std::cerr << "Failed to open JSON file: " << json_filepath << std::endl;
        return {};
    }

    // Parse JSON without throwing on malformed files
    nlohmann::json const j = nlohmann::json::parse(ifs, nullptr, /*allow_exceptions=*/false);
    if (j.is_discarded()) {
        std::cerr << "Failed to parse JSON file: " << json_filepath << std::endl;
        return {};
    }

    // Get base path of filepath
    std::string const base_path = std::filesystem::path(json_filepath).parent_path().string();
    return load_data_from_json_config_v2(dm, j, base_path);
}

std::vector<DataInfo> load_data_from_json_config_v2(
        DataManager * dm,
        nlohmann::json const & j,
        std::string const & /*base_path*/) {
    std::vector<DataInfo> data_info_list;
    if (dm == nullptr || j.is_discarded() || !j.is_array()) {
        return data_info_list;
    }

    // Process transformation objects in the JSON array
    for (auto const & item: j) {
        if (item.is_object() && item.contains("transformations")) {
            std::cout << "[V2] Found transformations section, executing pipeline..." << std::endl;

            DataManagerPipelineExecutor executor(dm);

            if (!executor.loadFromJson(item["transformations"])) {
                std::cerr << "[V2] Failed to load pipeline configuration from JSON" << std::endl;
                continue;
            }

            auto errors = executor.validate();
            if (!errors.empty()) {
                std::cerr << "[V2] Pipeline validation errors:" << std::endl;
                for (auto const & error: errors) {
                    std::cerr << "  - " << error << std::endl;
                }
                continue;
            }

            auto result = executor.execute([](int step_index, std::string const & step_name, int step_progress, int overall_progress) {
                std::cout << "[V2] Step " << step_index << " ('" << step_name << "'): "
                          << step_progress << "% (Overall: " << overall_progress << "%)" << std::endl;
            });

            if (result.success) {
                std::cout << "[V2] Pipeline executed successfully!" << std::endl;
                std::cout << "[V2] Steps completed: " << result.steps_completed << "/" << result.total_steps << std::endl;
                std::cout << "[V2] Total execution time: " << result.total_execution_time_ms << " ms" << std::endl;

                for (auto const & step: executor.getSteps()) {
                    if (step.output_key.has_value() && !step.output_key.value().empty()) {
                        data_info_list.push_back({step.output_key.value(), "V2Transform", ""});
                    }
                }
            } else {
                std::cerr << "[V2] Pipeline execution failed: " << result.error_message << std::endl;
            }
        }
    }

    return data_info_list;
}

// ============================================================================
// Bound Provenance OpNode Recording Helpers
// ============================================================================

VersionedEntityId snapshotHostedContainerVersion(
        DataManager const & dm,
        std::string const & data_key) {
    if (data_key.empty()) {
        return {};
    }
    EntityId const cid = dm.resolveDataKey(data_key);
    if (!cid.isValid()) {
        return {};
    }
    EntityRegistry const * reg = dm.getEntityRegistry();
    std::uint32_t const ver = (reg != nullptr) ? reg->editVersion(cid) : 0U;
    return VersionedEntityId{.id = cid, .version = ver};
}

VersionedEntityId snapshotHostedClockVersion(
        DataManager const & dm,
        TimeKey const & time_key) {
    if (time_key.empty()) {
        return {};
    }
    EntityId const clk_id = dm.resolveTimeKey(time_key);
    if (!clk_id.isValid()) {
        return {};
    }
    EntityRegistry const * reg = dm.getEntityRegistry();
    std::uint32_t const ver = (reg != nullptr) ? reg->editVersion(clk_id) : 0U;
    return VersionedEntityId{.id = clk_id, .version = ver};
}

Neuralyzer::Entity::Lineage::OpNodeId commitBoundPipelineOpNode(
        EntityRegistry * registry,
        ContainerIdentity const & target_identity,
        std::span<Neuralyzer::Entity::Lineage::OpInputEdge const> inputs,
        PipelineExecutionProvenance const & provenance,
        std::uint16_t mapping_input_slot) {
    using namespace Neuralyzer::Entity::Lineage;
    if (registry == nullptr || !target_identity.isBound()) {
        return 0U;
    }

    VersionedEntityId const target_vid{
            .id = target_identity.container_id,
            .version = target_identity.edit_version};

    std::vector<OpInputEdge> clean_inputs;
    clean_inputs.reserve(inputs.size());
    for (OpInputEdge const & edge: inputs) {
        if (!edge.source.isValid()) {
            continue;
        }
        if (edge.kind != OpInputKind::ConditionFactor && edge.source == target_vid) {
            return 0U;
        }
        clean_inputs.push_back(edge);
    }

    return registry->commitOpNode(OpNode{
            .inputs = std::move(clean_inputs),
            .outputs = {OpOutputEdge{
                    .target = target_vid,
                    .mapping = provenance.mapping,
                    .stencil = provenance.stencil,
                    .mapping_input_slot = mapping_input_slot}},
            .steps = provenance.steps});
}

Neuralyzer::Entity::Lineage::OpNodeId commitHostedPipelineOpNode(
        DataManager & dm,
        std::string const & output_key,
        std::span<Neuralyzer::Entity::Lineage::OpInputEdge const> inputs,
        PipelineExecutionProvenance const & provenance,
        std::uint16_t mapping_input_slot) {
    if (output_key.empty()) {
        return 0U;
    }
    auto const stored_var = dm.getDataVariant(output_key);
    if (!stored_var.has_value()) {
        return 0U;
    }
    ContainerIdentity const * id_ptr = std::visit(
            [](auto const & ptr) -> ContainerIdentity const * {
                return ptr ? &ptr->containerIdentity() : nullptr;
            },
            *stored_var);
    if (id_ptr == nullptr || !id_ptr->isBound()) {
        return 0U;
    }
    return commitBoundPipelineOpNode(
            dm.getEntityRegistry(), *id_ptr, inputs, provenance, mapping_input_slot);
}

}// namespace Neuralyzer::Transforms::V2
