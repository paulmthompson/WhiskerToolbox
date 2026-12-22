/**
 * @file SynthesizeData.cpp
 * @brief Implementation of the SynthesizeData command
 */

#include "DataSynthesizer/Commands/SynthesizeData.hpp"

#include "Commands/Core/CommandContext.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "DataManager/DataManager.hpp"
#include "DataManager/DataManagerTypes.hpp"
#include "DataSynthesizer/GeneratorRegistry.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Entity/Lineage/ProvenanceDag.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Points/Point_Data.hpp"

#include "TimeFrame/StrongTimeTypes.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <algorithm>
#include <numeric>
#include <rfl/json.hpp>

#include <utility>
#include <vector>

namespace {

/// @brief Extract the required TimeFrame length for a generated DataTypeVariant
/// @return Required frame count covering all generated indices, or 0 if empty/unrecognized
std::size_t getSampleCount(DataTypeVariant const & data) {
    return std::visit([](auto const & ptr) -> std::size_t {
        if (!ptr) {
            return 0;
        }
        using T = std::decay_t<decltype(*ptr)>;
        if constexpr (std::is_same_v<T, AnalogTimeSeries>) {
            return ptr->getNumSamples();
        } else if constexpr (std::is_same_v<T, DigitalEventSeries>) {
            if (ptr->size() == 0U || ptr->storesRelativeTimes()) {
                return ptr->size();
            }
            std::int64_t const max_idx = ptr->getStoredEvent(ptr->size() - 1U).getValue();
            return std::max<std::size_t>(
                    ptr->size(),
                    (max_idx >= 0) ? static_cast<std::size_t>(max_idx + 1) : 0U);
        } else if constexpr (std::is_same_v<T, DigitalIntervalSeries>) {
            if (auto const tf = ptr->getTimeFrame(); tf && tf->getTotalFrameCount() > 0) {
                return static_cast<std::size_t>(tf->getTotalFrameCount());
            }
            if (ptr->size() == 0U) {
                return 0U;
            }
            std::int64_t max_end = 0;
            for (std::size_t i = 0U; i < ptr->size(); ++i) {
                max_end = std::max(max_end, ptr->getStoredInterval(i).end.getValue() + 1);
            }
            return std::max<std::size_t>(ptr->size(), static_cast<std::size_t>(max_end));
        } else if constexpr (std::is_same_v<T, MaskData> ||
                             std::is_same_v<T, PointData> ||
                             std::is_same_v<T, LineData>) {
            std::size_t max_frames = ptr->getTimeCount();
            for (auto const elem: ptr->elementsView()) {
                if (elem.time().getValue() >= 0) {
                    max_frames = std::max(
                            max_frames,
                            static_cast<std::size_t>(elem.time().getValue() + 1));
                }
            }
            return max_frames;
        }
        return 0;
    },
                      data);
}

/// @brief Create a TimeFrame with identity mapping [0, 1, 2, ..., n-1]
std::shared_ptr<TimeFrame> createIdentityTimeFrame(std::size_t num_samples) {
    std::vector<int> times(num_samples);
    std::ranges::iota(times, 0);
    return std::make_shared<TimeFrame>(times);
}

}// namespace

namespace commands {

SynthesizeData::SynthesizeData(SynthesizeDataParams p)
    : _params(std::move(p)) {}

std::string SynthesizeData::commandName() const { return "SynthesizeData"; }

std::string SynthesizeData::toJson() const { return rfl::json::write(_params); }

CommandResult SynthesizeData::execute(CommandContext const & ctx) {
    if (!ctx.data_manager) {
        return CommandResult::error("SynthesizeData requires CommandContext::data_manager");
    }
    if (_params.output_key.empty()) {
        return CommandResult::error("SynthesizeData requires a non-empty output_key");
    }
    if (_params.time_key.has_value() && _params.time_key->empty()) {
        return CommandResult::error("SynthesizeData time_key must not be empty when specified");
    }

    auto & registry = Neuralyzer::DataSynthesizer::GeneratorRegistry::instance();

    if (!registry.hasGenerator(_params.generator_name)) {
        return CommandResult::error(
                "Unknown generator: '" + _params.generator_name + "'");
    }

    auto const mode = _params.time_frame_mode.value_or("create_new");
    if (mode != "use_existing" && mode != "overwrite" && mode != "create_new") {
        return CommandResult::error(
                "Unknown time_frame_mode: '" + mode + "'. Valid modes: create_new, use_existing, overwrite");
    }

    auto const time_key_str = _params.time_key.value_or(_params.output_key + "_time");
    auto const time_key = TimeKey(time_key_str);

    if (mode == "create_new" && ctx.data_manager->hasTime(time_key)) {
        return CommandResult::error(
                "TimeFrame '" + time_key_str + "' already exists (mode=create_new). "
                                               "Use 'overwrite' or 'use_existing' instead.");
    }
    if (mode == "use_existing" && !ctx.data_manager->hasTime(time_key)) {
        return CommandResult::error(
                "TimeFrame '" + time_key_str + "' does not exist (mode=use_existing)");
    }

    auto const params_json = rfl::json::write(_params.parameters);

    auto const gen_ctx = Neuralyzer::DataSynthesizer::GeneratorContext{
            .data_manager = ctx.data_manager.get()};
    auto result = registry.generate(_params.generator_name, params_json, gen_ctx);
    if (!result.has_value()) {
        return CommandResult::error(
                "Generator '" + _params.generator_name + "' failed to produce data");
    }

    auto const num_samples = getSampleCount(*result);

    if (mode == "use_existing") {
        auto existing_tf = ctx.data_manager->getTime(time_key);
        if (!existing_tf) {
            return CommandResult::error(
                    "TimeFrame '" + time_key_str + "' does not exist (mode=use_existing)");
        }
        if (num_samples > 0 && std::cmp_less(existing_tf->getTotalFrameCount(), num_samples)) {
            return CommandResult::error(
                    "TimeFrame '" + time_key_str + "' has " + std::to_string(existing_tf->getTotalFrameCount()) + " frames but data requires " + std::to_string(num_samples) + " (mode=use_existing)");
        }
    } else if (mode == "overwrite") {
        std::size_t const tf_len =
                (num_samples > 0U) ? num_samples : (ctx.data_manager->hasTime(time_key) ? 0U : 1U);
        if (tf_len > 0U) {
            ctx.data_manager->setTime(
                    time_key,
                    createIdentityTimeFrame(tf_len),
                    /*overwrite=*/true,
                    ContainerOrigin::Synthesized);
        }
    } else if (mode == "create_new") {
        std::size_t const tf_len = std::max<std::size_t>(num_samples, 1U);
        if (!ctx.data_manager->setTime(
                    time_key,
                    createIdentityTimeFrame(tf_len),
                    /*overwrite=*/false,
                    ContainerOrigin::Synthesized)) {
            return CommandResult::error(
                    "TimeFrame '" + time_key_str + "' already exists (mode=create_new). "
                                                   "Use 'overwrite' or 'use_existing' instead.");
        }
    }

    ContainerWriteResult const write_res = ctx.data_manager->writeData(
            _params.output_key,
            std::move(*result),
            time_key,
            ContainerWriteOptions{
                    .mode = ContainerWriteMode::WholesaleReplacement,
                    .origin = ContainerOrigin::Synthesized});
    if (!write_res.ok()) {
        return CommandResult::error(
                "SynthesizeData failed to store '" + _params.output_key + "'");
    }

    if (EntityRegistry * entity_reg = ctx.data_manager->getEntityRegistry();
        entity_reg != nullptr && write_res.container_id.isValid()) {
        auto const meta_opt = registry.getMetadata(_params.generator_name);
        entity_reg->setGeneratorRecipe(
                write_res.container_id,
                Neuralyzer::Entity::Lineage::GeneratorRecipeRecord{
                        .generator_name = _params.generator_name,
                        .output_type = meta_opt.has_value() ? meta_opt->output_type : std::string{},
                        .params_json = params_json});
    }

    return CommandResult::ok({_params.output_key});
}

}// namespace commands
