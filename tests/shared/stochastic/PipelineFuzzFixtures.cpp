/**
 * @file PipelineFuzzFixtures.cpp
 * @brief Implementation of shared `TransformsV2` container builders, typed pipeline decoders,
 *        and framework-agnostic output/provenance verifiers.
 */

#include "stochastic/PipelineFuzzFixtures.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "CoreGeometry/ImageSize.hpp"
#include "CoreGeometry/lines.hpp"
#include "CoreGeometry/masks.hpp"
#include "CoreGeometry/points.hpp"
#include "DataManager/utils/ContainerTypeIndex.hpp"
#include "DataManager/utils/DataTypeIndexBridge.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/Lineage/IndexMappings.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Media/Media_Data.hpp"
#include "Observer/Observer_Data.hpp"
#include "ParameterSchema/ParameterSchema.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/RowDescriptor.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/TimeFrameIndex.hpp"
#include "TimeFrame/TimeIndexStorage.hpp"
#include "TimeFrame/interval_data.hpp"
#include "TransformsV2/core/ElementRegistry.hpp"
#include "TransformsV2/core/RangeReductionRegistry.hpp"
#include "TransformsV2/core/TypeChainResolver.hpp"
#include "stochastic/SchemaParamSynthesizer.hpp"

#include <rfl/Generic.hpp>
#include <rfl/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <type_traits>
#include <typeindex>
#include <utility>
#include <variant>
#include <vector>

namespace Neuralyzer::TestStochastic {

namespace {

using Entity::Lineage::AffineBijection1To1;
using Entity::Lineage::BitmaskSurvivor1To1;
using Entity::Lineage::PiecewiseRunMap;
using Entity::Lineage::TimeGroupedMapping;
using Transforms::V2::ElementRegistry;
using Transforms::V2::NoReductionParams;
using Transforms::V2::PipelineExecutionProvenance;
using Transforms::V2::RangeReductionRegistry;
using Transforms::V2::resolveTypeChain;
using Transforms::V2::Examples::PipelineDescriptor;
using Transforms::V2::Examples::PipelineMetadata;
using Transforms::V2::Examples::PipelineStepDescriptor;
using Transforms::V2::Examples::PreReductionStepDescriptor;
using Transforms::V2::Examples::savePipelineToJson;
using TypeTraits::tryDmDataTypeToContainerTypeIndex;
using TypeTraits::TypeIndexMapper;
using TypeTraits::variantContainerTypeIndex;
using TypeTraits::variantElementCount;

constexpr std::int64_t kClockFrameCount = 700;
constexpr std::int32_t kMaskCanvasExtent = 32;

[[nodiscard]] std::shared_ptr<TimeFrame> makeFuzzedTimeFrame(std::uint8_t const clock_mode) {
    std::vector<int> ticks;
    ticks.reserve(static_cast<std::size_t>(kClockFrameCount));
    int running = 0;
    for (int i = 0; i < static_cast<int>(kClockFrameCount); ++i) {
        ticks.push_back(running);
        switch (clock_mode % 3U) {
            case 0U:
                running += 1;
                break;
            case 1U:
                running += 10;
                break;
            default:
                running += 1 + ((i * 7 + 3) % 9);
                break;
        }
    }
    return std::make_shared<TimeFrame>(std::move(ticks));
}

[[nodiscard]] std::int64_t clampFrameOffset(std::int64_t const raw) noexcept {
    return std::clamp<std::int64_t>(raw, 0, 560);
}

[[nodiscard]] std::vector<std::string> collectNumericFieldNames(ParameterSchema const * schema) {
    std::vector<std::string> names;
    if (schema == nullptr) {
        return names;
    }
    for (ParameterFieldDescriptor const & f: schema->fields) {
        if (!f.is_vector && !f.is_variant &&
            (f.type_name == "float" || f.type_name == "double" ||
             f.type_name == "int" || f.type_name == "int64_t")) {
            names.push_back(f.name);
        }
    }
    return names;
}

}// namespace

DataTypeVariant buildFuzzContainer(FuzzContainerSpec const & spec) {
    auto clock = makeFuzzedTimeFrame(spec.clock_mode);
    std::size_t const n = std::min<std::size_t>(spec.samples.size(), 32U);

    switch (spec.data_type) {
        case DM_DataType::Analog: {
            if ((spec.clock_mode & 1U) == 0U) {
                std::vector<float> vals;
                vals.reserve(n);
                for (std::size_t i = 0U; i < n; ++i) {
                    vals.push_back(spec.samples[i].primary);
                }
                auto series = std::make_shared<AnalogTimeSeries>(std::move(vals), n);
                series->setTimeFrame(clock);
                return series;
            }
            std::map<std::int64_t, float> time_to_val;
            for (std::size_t i = 0U; i < n; ++i) {
                time_to_val[clampFrameOffset(spec.samples[i].time_offset)] = spec.samples[i].primary;
            }
            std::vector<float> vals;
            std::vector<TimeFrameIndex> times;
            vals.reserve(time_to_val.size());
            times.reserve(time_to_val.size());
            for (auto const & [t, v]: time_to_val) {
                times.emplace_back(t);
                vals.push_back(v);
            }
            auto series = std::make_shared<AnalogTimeSeries>(std::move(vals), std::move(times));
            series->setTimeFrame(clock);
            return series;
        }
        case DM_DataType::RaggedAnalog: {
            auto ragged = std::make_shared<RaggedAnalogTimeSeries>();
            ragged->setTimeFrame(clock);
            for (std::size_t i = 0U; i < n; ++i) {
                ragged->addAtTime(
                        TimeFrameIndex{clampFrameOffset(spec.samples[i].time_offset)},
                        spec.samples[i].primary,
                        NotifyObservers::No);
            }
            return ragged;
        }
        case DM_DataType::DigitalEvent: {
            std::vector<TimeFrameIndex> events;
            events.reserve(n);
            for (std::size_t i = 0U; i < n; ++i) {
                events.emplace_back(clampFrameOffset(spec.samples[i].time_offset));
            }
            auto ev_series = std::make_shared<DigitalEventSeries>(std::move(events));
            ev_series->setTimeFrame(clock);
            return ev_series;
        }
        case DM_DataType::DigitalInterval: {
            std::vector<TimeFrameInterval> intervals;
            intervals.reserve(n);
            for (std::size_t i = 0U; i < n; ++i) {
                std::int64_t const start = clampFrameOffset(spec.samples[i].time_offset);
                std::int64_t const width =
                        std::isfinite(spec.samples[i].primary)
                                ? std::clamp<std::int64_t>(
                                          std::abs(static_cast<std::int64_t>(spec.samples[i].primary)),
                                          0,
                                          64)
                                : 0;
                intervals.emplace_back(TimeFrameIndex{start}, TimeFrameIndex{start + width});
            }
            if ((spec.clock_mode & 1U) != 0U) {
                return DigitalIntervalSeries::createOverlapping(std::move(intervals), clock);
            }
            auto iv_series = std::make_shared<DigitalIntervalSeries>();
            iv_series->setTimeFrame(clock);
            for (TimeFrameInterval const & iv: intervals) {
                iv_series->addEvent(iv);
            }
            return iv_series;
        }
        case DM_DataType::Points: {
            auto points = std::make_shared<PointData>();
            points->setImageSize(ImageSize{.width = kMaskCanvasExtent, .height = kMaskCanvasExtent});
            points->setTimeFrame(clock);
            for (std::size_t i = 0U; i < n; ++i) {
                points->addAtTime(
                        TimeFrameIndex{clampFrameOffset(spec.samples[i].time_offset)},
                        Point2D<float>{spec.samples[i].primary, spec.samples[i].secondary},
                        NotifyObservers::No);
            }
            return points;
        }
        case DM_DataType::Line: {
            auto lines = std::make_shared<LineData>();
            lines->setImageSize(ImageSize{.width = kMaskCanvasExtent, .height = kMaskCanvasExtent});
            lines->setTimeFrame(clock);
            for (std::size_t i = 0U; i < n; ++i) {
                std::size_t const v_count = std::min<std::size_t>(spec.samples[i].sub_count, 16U);
                std::vector<float> xs;
                std::vector<float> ys;
                xs.reserve(v_count);
                ys.reserve(v_count);
                float const x0 = spec.samples[i].primary;
                float const step = spec.samples[i].secondary;
                for (std::size_t v = 0U; v < v_count; ++v) {
                    xs.push_back(x0 + static_cast<float>(v) * step);
                    ys.push_back(step - static_cast<float>(v) * 0.5f);
                }
                lines->addAtTime(
                        TimeFrameIndex{clampFrameOffset(spec.samples[i].time_offset)},
                        Line2D{xs, ys},
                        NotifyObservers::No);
            }
            return lines;
        }
        case DM_DataType::Mask: {
            auto masks = std::make_shared<MaskData>();
            masks->setImageSize(ImageSize{.width = kMaskCanvasExtent, .height = kMaskCanvasExtent});
            masks->setTimeFrame(clock);
            for (std::size_t i = 0U; i < n; ++i) {
                std::size_t const p_count = std::min<std::size_t>(spec.samples[i].sub_count, 16U);
                std::vector<std::uint32_t> xs;
                std::vector<std::uint32_t> ys;
                xs.reserve(p_count);
                ys.reserve(p_count);
                std::uint32_t const base_x =
                        std::isfinite(spec.samples[i].primary)
                                ? (static_cast<std::uint32_t>(std::abs(spec.samples[i].primary)) %
                                   static_cast<std::uint32_t>(kMaskCanvasExtent))
                                : 0U;
                std::uint32_t const base_y =
                        std::isfinite(spec.samples[i].secondary)
                                ? (static_cast<std::uint32_t>(std::abs(spec.samples[i].secondary)) %
                                   static_cast<std::uint32_t>(kMaskCanvasExtent))
                                : 0U;
                for (std::size_t p = 0U; p < p_count; ++p) {
                    xs.push_back((base_x + static_cast<std::uint32_t>(p % 4U)) %
                                 static_cast<std::uint32_t>(kMaskCanvasExtent));
                    ys.push_back((base_y + static_cast<std::uint32_t>(p / 4U)) %
                                 static_cast<std::uint32_t>(kMaskCanvasExtent));
                }
                masks->addAtTime(
                        TimeFrameIndex{clampFrameOffset(spec.samples[i].time_offset)},
                        Mask2D{xs, ys},
                        NotifyObservers::No);
            }
            return masks;
        }
        case DM_DataType::Tensor:
        default: {
            if (n == 0U) {
                return std::make_shared<TensorData>();
            }
            std::size_t const cols = std::clamp<std::size_t>(spec.tensor_cols, 1U, 8U);
            std::vector<std::string> col_names;
            col_names.reserve(cols);
            for (std::size_t c = 0U; c < cols; ++c) {
                col_names.push_back("c" + std::to_string(c));
            }

            if ((spec.clock_mode % 3U) == 1U) {
                std::map<std::int64_t, FuzzSamplePayload const *> unique_rows;
                for (std::size_t r = 0U; r < n; ++r) {
                    unique_rows[clampFrameOffset(spec.samples[r].time_offset)] = &spec.samples[r];
                }
                std::size_t const rows = unique_rows.size();
                std::vector<TimeFrameIndex> row_times;
                std::vector<float> flat(rows * cols, 0.0f);
                row_times.reserve(rows);
                std::size_t r_idx = 0U;
                for (auto const & [t, sample]: unique_rows) {
                    row_times.emplace_back(t);
                    for (std::size_t c = 0U; c < cols; ++c) {
                        flat[r_idx * cols + c] =
                                (c % 2U == 0U)
                                        ? (sample->primary + static_cast<float>(c) * 0.25f)
                                        : (sample->secondary - static_cast<float>(c) * 0.25f);
                    }
                    ++r_idx;
                }
                auto ts = TimeIndexStorageFactory::createFromTimeIndices(std::move(row_times));
                return std::make_shared<TensorData>(TensorData::createTimeSeries2D(
                        flat, rows, cols, std::move(ts), clock, std::move(col_names)));
            }

            std::vector<float> flat(n * cols, 0.0f);
            for (std::size_t r = 0U; r < n; ++r) {
                for (std::size_t c = 0U; c < cols; ++c) {
                    flat[r * cols + c] =
                            (c % 2U == 0U)
                                    ? (spec.samples[r].primary + static_cast<float>(c) * 0.25f)
                                    : (spec.samples[r].secondary - static_cast<float>(c) * 0.25f);
                }
            }

            if ((spec.clock_mode % 3U) == 2U) {
                std::vector<TimeFrameInterval> row_ivs;
                row_ivs.reserve(n);
                for (std::size_t r = 0U; r < n; ++r) {
                    std::int64_t const start = clampFrameOffset(spec.samples[r].time_offset);
                    std::int64_t const width =
                            static_cast<std::int64_t>(spec.samples[r].sub_count % 16U);
                    row_ivs.emplace_back(TimeFrameIndex{start}, TimeFrameIndex{start + width});
                }
                return std::make_shared<TensorData>(TensorData::createFromIntervals(
                        flat, n, cols, row_ivs, clock, std::move(col_names)));
            }

            return std::make_shared<TensorData>(
                    TensorData::createOrdinal2D(flat, n, cols, std::move(col_names)));
        }
    }
}

std::optional<PipelineDescriptor> decodeTypedPipelineDescriptor(
        DataTypeVariant const & input,
        std::vector<FuzzStepSpec> const & step_specs,
        std::vector<FuzzPreReductionSpec> const & pre_reduction_specs) {
    if (step_specs.empty()) {
        return std::nullopt;
    }

    auto const & reg = ElementRegistry::instance();
    std::type_index const start_container = variantContainerTypeIndex(input);
    std::type_index running_container = start_container;

    std::vector<std::string> chosen_names;
    chosen_names.reserve(step_specs.size());
    bool used_expensive_step = false;

    for (FuzzStepSpec const & step_spec: step_specs) {
        auto candidates =
                reg.getCompatibleTransformsForContainer(running_container, /*include_multi_input=*/false);
        if (used_expensive_step) {
            std::erase_if(candidates, [&](std::string const & name) {
                return reg.isExpensiveTransform(name);
            });
        }
        if (candidates.empty()) {
            break;
        }

        std::size_t const start_pick =
                static_cast<std::size_t>(step_spec.transform_selector) % candidates.size();
        bool appended = false;
        for (std::size_t offset = 0U; offset < candidates.size(); ++offset) {
            std::string const & cand = candidates[(start_pick + offset) % candidates.size()];
            std::vector<std::string> trial = chosen_names;
            trial.push_back(cand);
            auto const chain = resolveTypeChain(start_container, trial);
            if (chain.all_valid && chain.output_container_type != std::type_index(typeid(void))) {
                chosen_names.push_back(cand);
                running_container = chain.output_container_type;
                if (reg.isExpensiveTransform(cand)) {
                    used_expensive_step = true;
                }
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

    PipelineDescriptor descriptor;
    descriptor.metadata = PipelineMetadata{
            .name = "FuzzTypedTransformsV2Pipeline",
            .version = "1.0"};

    for (std::size_t s = 0U; s < chosen_names.size(); ++s) {
        PipelineStepDescriptor step_desc;
        step_desc.step_id = "step_" + std::to_string(s);
        step_desc.transform_name = chosen_names[s];

        ParameterSchema const * schema = reg.getParameterSchema(chosen_names[s]);
        if (schema != nullptr && !schema->fields.empty() &&
            (!step_specs[s].numeric_knobs.empty() || !step_specs[s].choice_knobs.empty())) {
            std::string const params_json = SchemaParamSynthesizer::synthesizeJsonFromKnobs(
                    *schema,
                    DeterministicKnobSlice{
                            .numeric_knobs = step_specs[s].numeric_knobs,
                            .choice_knobs = step_specs[s].choice_knobs,
                            .fallback_seed = step_specs[s].transform_selector,
                            .allow_out_of_range = step_specs[s].allow_out_of_range_params});
            if (auto parsed = rfl::json::read<rfl::Generic>(params_json)) {
                step_desc.parameters = std::move(parsed.value());
            }
        }

        descriptor.steps.push_back(std::move(step_desc));
    }

    // TransformPipeline::execute runs pre_reductions over AnalogTimeSeries (float) and
    // RaggedTimeSeries::getData() spans (Point2D, Line2D, Mask2D, float).
    if (!pre_reduction_specs.empty() &&
        start_container != std::type_index(typeid(DigitalEventSeries))) {
        if (auto const red_elem_opt = TypeIndexMapper::tryContainerToElement(start_container)) {
            auto const & red_reg = RangeReductionRegistry::instance();
            auto red_names = red_reg.getReductionsForInputType(*red_elem_opt);
            std::ranges::sort(red_names);
            if (!red_names.empty()) {
                std::vector<PreReductionStepDescriptor> pre_steps;
                std::map<std::string, std::string> step0_bindings;
                auto const bindable_fields =
                        collectNumericFieldNames(reg.getParameterSchema(chosen_names[0]));

                for (std::size_t r = 0U; r < pre_reduction_specs.size(); ++r) {
                    auto const & rg = pre_reduction_specs[r];
                    std::string const & r_name =
                            red_names[static_cast<std::size_t>(rg.reduction_selector) %
                                      red_names.size()];
                    std::string const store_key = "fuzz_val_" + std::to_string(r);

                    PreReductionStepDescriptor pre_desc;
                    pre_desc.reduction_name = r_name;
                    pre_desc.output_key = store_key;
                    if (!rg.reduction_knobs.empty()) {
                        auto const * red_meta = red_reg.getMetadata(r_name);
                        bool const has_custom_params =
                                red_meta != nullptr &&
                                red_meta->params_type != std::type_index(typeid(NoReductionParams));
                        if (has_custom_params || step_specs[0].allow_out_of_range_params) {
                            double const k0 =
                                    std::isfinite(rg.reduction_knobs[0])
                                            ? std::clamp(rg.reduction_knobs[0], -100.0, 100.0)
                                            : 0.0;
                            rfl::Generic::Object red_obj;
                            red_obj["threshold"] = rfl::Generic{k0};
                            std::string const cand_json = rfl::json::write(rfl::Generic{red_obj});
                            if (step_specs[0].allow_out_of_range_params ||
                                !red_reg.validateParametersJson(r_name, cand_json).has_value()) {
                                pre_desc.parameters = rfl::Generic{std::move(red_obj)};
                            }
                        }
                    }
                    pre_steps.push_back(std::move(pre_desc));

                    if (!bindable_fields.empty()) {
                        std::string const & field_name =
                                bindable_fields[static_cast<std::size_t>(rg.target_field_selector) %
                                                bindable_fields.size()];
                        step0_bindings[field_name] = store_key;
                    }
                }
                descriptor.pre_reductions = std::move(pre_steps);
                if (!step0_bindings.empty()) {
                    descriptor.steps[0].param_bindings = std::move(step0_bindings);
                }
            }
        }
    }

    return descriptor;
}

std::vector<std::tuple<std::string, FuzzContainerSpec>> collectRegisteredUnaryPipelineJsonSeeds() {
    std::vector<std::tuple<std::string, FuzzContainerSpec>> seeds;
    auto const & reg = ElementRegistry::instance();

    auto const make_default_root = [](DM_DataType const dt) {
        return FuzzContainerSpec{
                .data_type = dt,
                .clock_mode = 0U,
                .tensor_cols = 2U,
                .samples = {
                        FuzzSamplePayload{.time_offset = 0, .primary = 1.0f, .secondary = 2.0f, .sub_count = 3},
                        FuzzSamplePayload{.time_offset = 5, .primary = 3.5f, .secondary = 1.5f, .sub_count = 4},
                        FuzzSamplePayload{.time_offset = 12, .primary = -2.0f, .secondary = 4.0f, .sub_count = 3},
                        FuzzSamplePayload{.time_offset = 20, .primary = 6.0f, .secondary = 0.5f, .sub_count = 2}}};
    };

    std::set<std::string> emitted;
    for (DM_DataType const dt: kPipelineContainerDataTypes) {
        auto const ctype_opt = tryDmDataTypeToContainerTypeIndex(dt);
        if (!ctype_opt.has_value()) {
            continue;
        }
        for (std::string const & tname:
             reg.getCompatibleTransformsForContainer(*ctype_opt, /*include_multi_input=*/false)) {
            std::vector<std::string> const one_step{tname};
            auto const chain = resolveTypeChain(*ctype_opt, one_step);
            if (!chain.all_valid || !emitted.insert(tname).second) {
                continue;
            }
            PipelineDescriptor desc;
            desc.steps = {PipelineStepDescriptor{.step_id = "seed_0", .transform_name = tname}};
            seeds.emplace_back(savePipelineToJson(desc), make_default_root(dt));
        }
    }

    if (reg.hasTransform("ZScoreNormalizeV2")) {
        PipelineDescriptor bound_desc;
        bound_desc.pre_reductions = {
                PreReductionStepDescriptor{
                        .reduction_name = "MeanValueRaw",
                        .output_key = "computed_mean"},
                PreReductionStepDescriptor{
                        .reduction_name = "StdValueRaw",
                        .output_key = "computed_std"}};
        bound_desc.steps = {
                PipelineStepDescriptor{
                        .step_id = "zscore",
                        .transform_name = "ZScoreNormalizeV2",
                        .param_bindings = std::map<std::string, std::string>{
                                {"mean", "computed_mean"},
                                {"std_dev", "computed_std"}}}};
        seeds.emplace_back(savePipelineToJson(bound_desc), make_default_root(DM_DataType::Analog));
    }

    return seeds;
}

std::optional<std::string> verifyPipelineOutputAndProvenance(
        DataTypeVariant const & input,
        DataTypeVariant const & output,
        PipelineExecutionProvenance const & provenance) {
    auto struct_err = std::visit(
            [](auto const & ptr) -> std::optional<std::string> {
                if (!ptr) {
                    return "Output container shared_ptr is null";
                }
                using T = std::decay_t<decltype(*ptr)>;
                if constexpr (std::is_same_v<T, AnalogTimeSeries>) {
                    if (!ptr->getTimeStorage()) {
                        return "AnalogTimeSeries output has null TimeIndexStorage";
                    }
                    if (ptr->getTimeStorage()->size() != ptr->getNumSamples()) {
                        return "AnalogTimeSeries TimeIndexStorage size mismatch";
                    }
                    auto const & ts = *ptr->getTimeStorage();
                    for (std::size_t i = 1U; i < ts.size(); ++i) {
                        if (ts.getTimeFrameIndexAt(i - 1U) > ts.getTimeFrameIndexAt(i)) {
                            return "AnalogTimeSeries timestamps are not sorted";
                        }
                    }
                } else if constexpr (std::is_same_v<T, DigitalEventSeries>) {
                    std::size_t const n = ptr->size();
                    bool const rel = ptr->storesRelativeTimes();
                    for (std::size_t i = 1U; i < n; ++i) {
                        bool const ordered =
                                rel ? (ptr->getStoredRelativeEvent(i - 1U) <=
                                       ptr->getStoredRelativeEvent(i))
                                    : (ptr->getStoredEvent(i - 1U) <= ptr->getStoredEvent(i));
                        if (!ordered) {
                            return "DigitalEventSeries events are not sorted";
                        }
                    }
                } else if constexpr (std::is_same_v<T, DigitalIntervalSeries>) {
                    std::size_t const n = ptr->size();
                    for (std::size_t i = 0U; i < n; ++i) {
                        TimeFrameInterval const iv = ptr->getStoredInterval(i);
                        if (iv.start > iv.end) {
                            return "DigitalIntervalSeries interval has start > end";
                        }
                        if (ptr->layout() == IntervalLayout::Disjoint && i > 0U) {
                            TimeFrameInterval const prev = ptr->getStoredInterval(i - 1U);
                            if (prev.end > iv.start) {
                                return "Disjoint DigitalIntervalSeries contains overlapping intervals";
                            }
                        }
                    }
                } else if constexpr (std::is_same_v<T, TensorData>) {
                    if (!ptr->isEmpty()) {
                        if (ptr->ndim() < 1U) {
                            return "Non-empty TensorData has ndim < 1";
                        }
                        if (ptr->numRows() != ptr->rows().count()) {
                            return "TensorData numRows() != RowDescriptor::count()";
                        }
                    }
                }
                return std::nullopt;
            },
            output);
    if (struct_err.has_value()) {
        return struct_err;
    }

    if (provenance.steps.empty()) {
        return "PipelineExecutionProvenance::steps is empty";
    }

    std::size_t const in_count = variantElementCount(input).value_or(0U);
    std::size_t const out_count = variantElementCount(output).value_or(0U);

    return std::visit(
            [&](auto const & m) -> std::optional<std::string> {
                using M = std::decay_t<decltype(m)>;
                if constexpr (std::is_same_v<M, AffineBijection1To1>) {
                    if (m.element_count != out_count) {
                        return "AffineBijection1To1::element_count != output count";
                    }
                    if (out_count > 0U) {
                        auto const first_src = m.mapDstToSrc(0U);
                        auto const last_src = m.mapDstToSrc(out_count - 1U);
                        if (!first_src.has_value() || !last_src.has_value() ||
                            *first_src >= in_count || *last_src >= in_count) {
                            return "AffineBijection1To1 maps output index outside [0, input_count)";
                        }
                    }
                } else if constexpr (std::is_same_v<M, BitmaskSurvivor1To1>) {
                    if (m.sourceCount() != in_count || m.survivorCount() != out_count) {
                        return "BitmaskSurvivor1To1 source/survivor counts mismatch container sizes";
                    }
                } else if constexpr (std::is_same_v<M, PiecewiseRunMap>) {
                    for (auto const & run: m.runs()) {
                        if (run.count > 0U &&
                            (run.dst_start + run.count > out_count ||
                             run.src_start + run.count > in_count)) {
                            return "PiecewiseRunMap run exceeds input/output bounds";
                        }
                    }
                    for (auto const & outlier: m.outliers()) {
                        if (outlier.dst_idx >= out_count || outlier.src_idx >= in_count) {
                            return "PiecewiseRunMap outlier exceeds input/output bounds";
                        }
                    }
                } else if constexpr (std::is_same_v<M, TimeGroupedMapping>) {
                    std::size_t rle_total = 0U;
                    for (std::size_t i = 0U; i < m.retained_src_frame_rle.size(); ++i) {
                        auto const & blk = m.retained_src_frame_rle[i];
                        rle_total += static_cast<std::size_t>(blk.frame_run_length) *
                                     static_cast<std::size_t>(blk.elements_per_frame);
                        if (i > 0U) {
                            auto const & prev = m.retained_src_frame_rle[i - 1U];
                            if (prev.start_frame.getValue() +
                                        static_cast<std::int64_t>(prev.frame_run_length) >
                                blk.start_frame.getValue()) {
                                return "TimeGroupedMapping RLE blocks are not ascending";
                            }
                        }
                    }
                    if (rle_total > in_count) {
                        return "TimeGroupedMapping RLE element total exceeds input count";
                    }
                }
                return std::nullopt;
            },
            provenance.mapping);
}

}// namespace Neuralyzer::TestStochastic
