/**
 * @file CompiledShadowDag.cpp
 * @brief Implementation of provenance-DAG compilation and single-pass detached replay.
 */

#include "Diagnostics/ShadowDag/CompiledShadowDag.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "DataManager/DataManagerTypes.hpp"
#include "DataManager/Replay/OverlayPayloadProvider.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Entity/Lineage/ProvenanceDag.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Points/Point_Data.hpp"
#include "TensorDesign/TensorDesignBuilder.hpp"
#include "TensorDesign/TensorDesignShadowReplay.hpp"
#include "TensorDesign/TensorDesignSpec.hpp"
#include "Tensors/RowDescriptor.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/ClockTicks.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/TimeIndexStorage.hpp"
#include "TransformsV2/core/ElementRegistry.hpp"
#include "TransformsV2/core/TensorColumnBuilders.hpp"
#include "TransformsV2/core/TransformPipeline.hpp"
#include "TransformsV2/io/ParameterIO.hpp"
#include "TransformsV2/io/PipelineLoader.hpp"

#include <cstddef>
#include <cstdint>
#include <exception>
#include <expected>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

namespace Neuralyzer::Diagnostics {

namespace {

using Neuralyzer::Entity::Lineage::OpInputEdge;
using Neuralyzer::Entity::Lineage::OpInputKind;
using Neuralyzer::Entity::Lineage::OpNode;
using Neuralyzer::TensorDesign::TensorDesignSpec;
using Neuralyzer::Transforms::V2::ElementRegistry;
using Neuralyzer::Transforms::V2::TransformPipeline;

struct CompiledTensorDesignColumn {
    std::string name;
    VersionedEntityId source_vid{};
    std::optional<Neuralyzer::TensorBuilders::IntervalProperty> interval_property;
    TransformPipeline pipeline;
    bool has_pipeline{false};
};

struct CompiledTensorDesignNode {
    VersionedEntityId output_vid{};
    Neuralyzer::TensorDesign::RowType row_type{Neuralyzer::TensorDesign::RowType::None};
    VersionedEntityId row_source_vid{};
    EntityId row_clock_id{0};
    std::vector<CompiledTensorDesignColumn> columns;
};

struct CompiledTransformsV2Node {
    VersionedEntityId input_vid{};
    VersionedEntityId output_vid{};
    TransformPipeline pipeline;
};

struct CompiledTensorDesignShadowNode {
    VersionedEntityId output_vid{};
    Neuralyzer::TensorDesign::CompiledTensorDesignShadowOp shadow_op;
};

using CompiledNode = std::variant<
        CompiledTensorDesignShadowNode,
        CompiledTensorDesignNode,
        CompiledTransformsV2Node>;

[[nodiscard]] std::optional<VersionedEntityId> findSlotDataEdge(
        OpNode const & op,
        std::uint16_t slot_idx) noexcept {
    for (OpInputEdge const & edge: op.inputs) {
        if (edge.kind == OpInputKind::DataContainer && edge.input_slot_idx == slot_idx) {
            return edge.source;
        }
    }
    return std::nullopt;
}

[[nodiscard]] std::optional<EntityId> findSlotClockEdge(
        OpNode const & op,
        std::uint16_t slot_idx) noexcept {
    for (OpInputEdge const & edge: op.inputs) {
        if (edge.kind == OpInputKind::TimeFrameClock && edge.input_slot_idx == slot_idx) {
            return edge.source.id;
        }
    }
    return std::nullopt;
}

[[nodiscard]] std::expected<CompiledTensorDesignNode, std::string> compileTensorDesignOp(
        OpNode const & op,
        VersionedEntityId output_vid) {
    auto const spec_opt = Neuralyzer::TensorDesign::parseDesignJson(op.steps.front().params_json);
    if (!spec_opt.has_value()) {
        return std::unexpected("CompiledShadowDag: failed to parse TensorDesign OpNode params_json");
    }
    TensorDesignSpec const & spec = spec_opt.value();
    if (spec.columns.empty()) {
        return std::unexpected("CompiledShadowDag: TensorDesign OpNode has zero columns");
    }

    CompiledTensorDesignNode node;
    node.output_vid = output_vid;
    node.row_type = spec.row_type;

    if (spec.row_type == Neuralyzer::TensorDesign::RowType::TimeFrame) {
        auto const clk = findSlotClockEdge(op, 0U);
        if (!clk.has_value()) {
            return std::unexpected("CompiledShadowDag: TensorDesign TimeFrame row source missing clock edge");
        }
        node.row_clock_id = clk.value();
    } else {
        auto const row_src = findSlotDataEdge(op, 0U);
        if (!row_src.has_value()) {
            return std::unexpected("CompiledShadowDag: TensorDesign row source missing slot-0 input edge");
        }
        node.row_source_vid = row_src.value();
    }

    node.columns.reserve(spec.columns.size());
    for (std::size_t c = 0; c < spec.columns.size(); ++c) {
        auto const & recipe = spec.columns[c];
        if (!recipe.row_pipeline_json.empty() || !recipe.pipeline_value_bindings.empty()) {
            return std::unexpected(
                    "CompiledShadowDag: TensorDesign column '" + recipe.column_name +
                    "' uses row_pipeline_json or pipeline_value_bindings which are not supported in shadow replay");
        }

        CompiledTensorDesignColumn col;
        col.name = recipe.column_name;
        col.interval_property = recipe.interval_property;

        if (!recipe.interval_property.has_value()) {
            auto const col_src = findSlotDataEdge(op, static_cast<std::uint16_t>(c + 1U));
            if (!col_src.has_value()) {
                return std::unexpected(
                        "CompiledShadowDag: TensorDesign column '" + recipe.column_name +
                        "' missing OpInputEdge at slot " + std::to_string(c + 1U));
            }
            col.source_vid = col_src.value();

            if (!recipe.pipeline_json.empty()) {
                auto pipe_res = Neuralyzer::Transforms::V2::Examples::loadPipelineFromJson(recipe.pipeline_json);
                if (!pipe_res) {
                    return std::unexpected(
                            "CompiledShadowDag: failed to compile TensorDesign column '" +
                            recipe.column_name + "' pipeline: " + pipe_res.error().what());
                }
                col.pipeline = std::move(pipe_res.value());
                col.has_pipeline = !col.pipeline.empty() || col.pipeline.hasRangeReduction();
            }
        }

        node.columns.push_back(std::move(col));
    }

    return node;
}

[[nodiscard]] std::expected<CompiledTransformsV2Node, std::string> compileTransformsV2Op(
        OpNode const & op,
        VersionedEntityId output_vid) {
    if (op.steps.empty()) {
        return std::unexpected("CompiledShadowDag: encountered OpNode with empty steps");
    }

    std::vector<VersionedEntityId> data_inputs;
    for (OpInputEdge const & edge: op.inputs) {
        if (edge.kind == OpInputKind::DataContainer) {
            data_inputs.push_back(edge.source);
        }
    }
    if (data_inputs.size() != 1U) {
        return std::unexpected(
                "CompiledShadowDag: expected 1 DataContainer input for TransformsV2 OpNode '" +
                op.steps.front().operation_name + "', got " + std::to_string(data_inputs.size()));
    }

    CompiledTransformsV2Node node;
    node.input_vid = data_inputs.front();
    node.output_vid = output_vid;

    auto const & elem_reg = ElementRegistry::instance();
    for (auto const & step: op.steps) {
        std::string const params_json = step.params_json.empty() ? "{}" : step.params_json;
        auto params_any = Neuralyzer::Transforms::V2::Examples::loadParametersForTransform(
                step.operation_name, params_json);
        if (!params_any.has_value()) {
            return std::unexpected(
                    "CompiledShadowDag: failed to load parameters for transform '" +
                    step.operation_name + "'");
        }
        auto step_res = Neuralyzer::Transforms::V2::Examples::createPipelineStepFromRegistry(
                elem_reg, step.operation_name, params_any);
        if (!step_res.has_value()) {
            return std::unexpected(
                    "CompiledShadowDag: failed to compile TransformsV2 OpNode: " +
                    Neuralyzer::Transforms::V2::formatPipelineError(step_res.error()));
        }
        node.pipeline.addStep(std::move(*step_res));
    }

    return node;
}

[[nodiscard]] std::optional<DataTypeVariant> resolveOverlayPayload(
        OverlayPayloadProvider const & overlay,
        VersionedEntityId vid) {
    if (auto p = overlay.getPayload(vid); p.has_value()) {
        return p;
    }
    return overlay.getLatestPayload(vid.id);
}

struct ExtractedRowAxis {
    std::vector<TimeFrameIndex> row_times;
    std::shared_ptr<DigitalIntervalSeries const> intervals;
    RowDescriptor row_desc = RowDescriptor::ordinal(0);
    std::shared_ptr<TimeFrame> time_frame;
    std::size_t num_rows{0};
};

[[nodiscard]] std::expected<ExtractedRowAxis, std::string> extractRowAxisFromPayload(
        OverlayPayloadProvider const & overlay,
        CompiledTensorDesignNode const & node) {
    ExtractedRowAxis axis;

    if (node.row_type == Neuralyzer::TensorDesign::RowType::TimeFrame) {
        auto tf = overlay.getClock(node.row_clock_id);
        if (!tf || tf->getTotalFrameCount() <= 0) {
            return std::unexpected("CompiledShadowDag: TimeFrame row source clock unavailable or empty");
        }
        auto const count = static_cast<std::size_t>(tf->getTotalFrameCount());
        axis.row_times.reserve(count);
        for (std::size_t i = 0; i < count; ++i) {
            axis.row_times.emplace_back(static_cast<std::int64_t>(i));
        }
        axis.num_rows = count;
        axis.time_frame = tf;
        axis.row_desc = RowDescriptor::fromTimeIndices(
                TimeIndexStorageFactory::createDenseFromZero(count), std::move(tf));
        return axis;
    }

    auto const row_var = resolveOverlayPayload(overlay, node.row_source_vid);
    if (!row_var.has_value()) {
        return std::unexpected("CompiledShadowDag: TensorDesign row source payload missing in overlay");
    }

    if (node.row_type == Neuralyzer::TensorDesign::RowType::Interval) {
        auto const * dis_ptr = std::get_if<std::shared_ptr<DigitalIntervalSeries>>(&row_var.value());
        if (dis_ptr == nullptr || !(*dis_ptr) || (*dis_ptr)->size() == 0) {
            return std::unexpected("CompiledShadowDag: TensorDesign Interval row source missing or empty");
        }
        axis.intervals = *dis_ptr;
        axis.num_rows = axis.intervals->size();
        std::vector<TimeFrameInterval> tfi;
        tfi.reserve(axis.num_rows);
        for (std::size_t i = 0; i < axis.num_rows; ++i) {
            tfi.push_back(axis.intervals->getStoredInterval(i));
        }
        axis.time_frame = axis.intervals->getTimeFrame();
        axis.row_desc = RowDescriptor::fromIntervals(std::move(tfi), axis.time_frame);
        return axis;
    }

    if (node.row_type == Neuralyzer::TensorDesign::RowType::Timestamp) {
        auto const * des_ptr = std::get_if<std::shared_ptr<DigitalEventSeries>>(&row_var.value());
        if (des_ptr == nullptr || !(*des_ptr) || (*des_ptr)->size() == 0) {
            return std::unexpected("CompiledShadowDag: TensorDesign Timestamp row source missing or empty");
        }
        axis.num_rows = (*des_ptr)->size();
        axis.row_times.reserve(axis.num_rows);
        for (std::size_t i = 0; i < axis.num_rows; ++i) {
            axis.row_times.push_back((*des_ptr)->getStoredEvent(i));
        }
        axis.time_frame = (*des_ptr)->getTimeFrame();
        axis.row_desc = RowDescriptor::fromTimeIndices(
                TimeIndexStorageFactory::createFromTimeIndices(axis.row_times), axis.time_frame);
        return axis;
    }

    if (node.row_type == Neuralyzer::TensorDesign::RowType::DerivedFromSource) {
        std::visit(
                [&](auto const & ptr) {
                    if (!ptr) {
                        return;
                    }
                    using T = std::decay_t<decltype(*ptr)>;
                    if constexpr (std::is_same_v<T, AnalogTimeSeries>) {
                        axis.row_times = ptr->getTimeSeries();
                        axis.time_frame = ptr->getTimeFrame();
                    } else if constexpr (std::is_same_v<T, DigitalEventSeries>) {
                        axis.row_times.reserve(ptr->size());
                        for (std::size_t i = 0; i < ptr->size(); ++i) {
                            axis.row_times.push_back(ptr->getStoredEvent(i));
                        }
                        axis.time_frame = ptr->getTimeFrame();
                    } else if constexpr (std::is_same_v<T, DigitalIntervalSeries>) {
                        axis.row_times.reserve(ptr->size());
                        for (std::size_t i = 0; i < ptr->size(); ++i) {
                            axis.row_times.push_back(ptr->getStoredInterval(i).start);
                        }
                        axis.time_frame = ptr->getTimeFrame();
                    } else if constexpr (std::is_same_v<T, PointData> ||
                                         std::is_same_v<T, LineData> ||
                                         std::is_same_v<T, MaskData>) {
                        auto const times = ptr->getTimesWithData();
                        axis.row_times.assign(times.begin(), times.end());
                        axis.time_frame = ptr->getTimeFrame();
                    }
                },
                row_var.value());

        if (axis.row_times.empty()) {
            return std::unexpected("CompiledShadowDag: DerivedFromSource row source produced zero timestamps");
        }
        axis.num_rows = axis.row_times.size();
        axis.row_desc = RowDescriptor::fromTimeIndices(
                TimeIndexStorageFactory::createFromTimeIndices(axis.row_times), axis.time_frame);
        return axis;
    }

    return std::unexpected("CompiledShadowDag: unsupported TensorDesign RowType in shadow replay");
}

[[nodiscard]] std::expected<std::vector<float>, std::string> sampleFloatSeriesAtRowTimes(
        DataTypeVariant const & series_var,
        std::vector<TimeFrameIndex> const & row_times) {
    float const kNaN = std::numeric_limits<float>::quiet_NaN();

    return std::visit(
            [&](auto const & ptr) -> std::expected<std::vector<float>, std::string> {
                if (!ptr) {
                    return std::unexpected("CompiledShadowDag: null column pipeline output");
                }
                using T = std::decay_t<decltype(*ptr)>;

                if constexpr (std::is_same_v<T, AnalogTimeSeries>) {
                    std::size_t const n_rows = row_times.size();
                    auto const span = ptr->getAnalogTimeSeries();
                    auto const ts = ptr->getTimeStorage();

                    if (span.size() == n_rows && ts != nullptr && ts->size() == n_rows) {
                        bool exact_match = true;
                        for (std::size_t i = 0; i < n_rows; ++i) {
                            if (ts->getTimeFrameIndexAt(i) != row_times[i]) {
                                exact_match = false;
                                break;
                            }
                        }
                        if (exact_match) {
                            return std::vector<float>(span.begin(), span.end());
                        }
                    }

                    std::vector<float> out;
                    out.reserve(n_rows);
                    auto const output_tf = ptr->getTimeFrame();
                    int const frame_count = output_tf ? output_tf->getTotalFrameCount() : 0;
                    for (TimeFrameIndex const t: row_times) {
                        if (frame_count > 0) {
                            if (t.getValue() < 0 || t.getValue() >= frame_count) {
                                out.push_back(kNaN);
                                continue;
                            }
                            out.push_back(
                                    ptr->getAtTime(output_tf->getTimeAtIndex(t), ClockLookupMode::Exact)
                                            .value_or(kNaN));
                        } else {
                            out.push_back(
                                    ptr->getAtTime(ClockTicks{t.getValue()}, ClockLookupMode::Exact)
                                            .value_or(kNaN));
                        }
                    }
                    return out;

                } else if constexpr (std::is_same_v<T, RaggedAnalogTimeSeries>) {
                    std::vector<float> out;
                    out.reserve(row_times.size());
                    auto const output_tf = ptr->getTimeFrame();
                    int const frame_count = output_tf ? output_tf->getTotalFrameCount() : 0;
                    for (TimeFrameIndex const t: row_times) {
                        if (frame_count > 0) {
                            if (t.getValue() < 0 || t.getValue() >= frame_count) {
                                out.push_back(kNaN);
                                continue;
                            }
                            auto const ticks = output_tf->getTimeAtIndex(t);
                            auto const vals = ptr->getSpanAtTime(ticks, ClockLookupMode::Exact);
                            out.push_back(vals.empty() ? kNaN : vals[0]);
                        } else {
                            auto const vals = ptr->getSpanAtTime(
                                    ClockTicks{t.getValue()}, ClockLookupMode::Exact);
                            out.push_back(vals.empty() ? kNaN : vals[0]);
                        }
                    }
                    return out;

                } else {
                    return std::unexpected(
                            "CompiledShadowDag: TensorDesign column pipeline did not produce AnalogTimeSeries or RaggedAnalogTimeSeries");
                }
            },
            series_var);
}

[[nodiscard]] std::expected<void, std::string> executeTensorDesignNode(
        CompiledTensorDesignNode const & node,
        OverlayPayloadProvider & overlay) {
    auto axis_res = extractRowAxisFromPayload(overlay, node);
    if (!axis_res.has_value()) {
        return std::unexpected(axis_res.error());
    }
    auto & axis = axis_res.value();
    std::size_t const n_rows = axis.num_rows;
    std::size_t const n_cols = node.columns.size();
    if (n_rows == 0 || n_cols == 0) {
        return std::unexpected("CompiledShadowDag: TensorDesign node has zero rows or columns");
    }

    std::vector<float> flat_row_major(n_rows * n_cols, std::numeric_limits<float>::quiet_NaN());
    std::vector<std::string> col_names;
    col_names.reserve(n_cols);

    for (std::size_t c = 0; c < n_cols; ++c) {
        auto const & col = node.columns[c];
        col_names.push_back(col.name);

        std::vector<float> col_vals;
        if (col.interval_property.has_value()) {
            auto provider = Neuralyzer::TensorBuilders::buildIntervalPropertyProvider(
                    axis.intervals, col.interval_property.value());
            if (!provider.has_value()) {
                return std::unexpected(
                        "CompiledShadowDag: TensorDesign column '" + col.name + "' failed: " +
                        Neuralyzer::Transforms::V2::formatPipelineError(provider.error()));
            }
            col_vals = (*provider)();
        } else if (node.row_type == Neuralyzer::TensorDesign::RowType::Interval) {
            auto provider = Neuralyzer::TensorBuilders::buildIntervalPipelineProvider(
                    overlay, col.source_vid.id, axis.intervals, col.pipeline);
            if (!provider.has_value()) {
                return std::unexpected(
                        "CompiledShadowDag: TensorDesign column '" + col.name + "' failed: " +
                        Neuralyzer::Transforms::V2::formatPipelineError(provider.error()));
            }
            col_vals = (*provider)();
        } else {
            auto const src_var = resolveOverlayPayload(overlay, col.source_vid);
            if (!src_var.has_value()) {
                return std::unexpected(
                        "CompiledShadowDag: TensorDesign column '" + col.name +
                        "' source payload missing in overlay");
            }
            DataTypeVariant evaluated = src_var.value();
            if (col.has_pipeline) {
                auto pipe_res = Neuralyzer::Transforms::V2::executePipeline(
                        src_var.value(), col.pipeline);
                if (!pipe_res.has_value()) {
                    return std::unexpected(
                            "CompiledShadowDag: TensorDesign column '" + col.name + "' failed: " +
                            Neuralyzer::Transforms::V2::formatPipelineError(pipe_res.error()));
                }
                evaluated = std::move(*pipe_res);
            }
            auto sampled = sampleFloatSeriesAtRowTimes(evaluated, axis.row_times);
            if (!sampled.has_value()) {
                return std::unexpected(sampled.error());
            }
            col_vals = std::move(sampled.value());
        }

        if (col_vals.size() != n_rows) {
            return std::unexpected(
                    "CompiledShadowDag: TensorDesign column '" + col.name + "' size mismatch (" +
                    std::to_string(col_vals.size()) + " != " + std::to_string(n_rows) + ")");
        }

        for (std::size_t r = 0; r < n_rows; ++r) {
            flat_row_major[r * n_cols + c] = col_vals[r];
        }
    }

    auto tensor = std::make_shared<TensorData>(TensorData::create2D(
            flat_row_major,
            n_rows,
            n_cols,
            std::move(axis.row_desc),
            std::move(col_names),
            axis.time_frame));
    overlay.putPayload(node.output_vid, DataTypeVariant{std::move(tensor)});

    return {};
}

[[nodiscard]] std::expected<void, std::string> executeTransformsV2Node(
        CompiledTransformsV2Node const & node,
        OverlayPayloadProvider & overlay) {
    auto const in_var = resolveOverlayPayload(overlay, node.input_vid);
    if (!in_var.has_value()) {
        return std::unexpected("CompiledShadowDag: TransformsV2 node input payload missing in overlay");
    }

    auto out_var = Neuralyzer::Transforms::V2::executePipeline(in_var.value(), node.pipeline);
    if (!out_var.has_value()) {
        return std::unexpected(
                "CompiledShadowDag: TransformsV2 replay failed: " +
                Neuralyzer::Transforms::V2::formatPipelineError(out_var.error()));
    }
    overlay.putPayload(node.output_vid, std::move(*out_var));

    return {};
}

}// namespace

struct CompiledShadowDag::Impl {
    VersionedEntityId target_vid{};
    std::vector<VersionedEntityId> matched_root_vids;
    std::vector<CompiledNode> nodes;
};

CompiledShadowDag::CompiledShadowDag(std::unique_ptr<Impl> impl) noexcept
    : _impl(std::move(impl)) {}

CompiledShadowDag::~CompiledShadowDag() = default;
CompiledShadowDag::CompiledShadowDag(CompiledShadowDag &&) noexcept = default;
CompiledShadowDag & CompiledShadowDag::operator=(CompiledShadowDag &&) noexcept = default;

std::expected<CompiledShadowDag, std::string> CompiledShadowDag::compile(
        IPayloadProvider const & base_payloads,
        VersionedEntityId target,
        std::span<EntityId const> affected_root_ids) {
    EntityRegistry const * reg = base_payloads.entityRegistry();
    if (reg == nullptr) {
        return std::unexpected("CompiledShadowDag: base_payloads has no EntityRegistry");
    }

    if (!target.id.isValid()) {
        return std::unexpected("CompiledShadowDag: target EntityId is invalid");
    }
    if (target.version == 0U) {
        std::uint32_t const cur_ver = reg->editVersion(target.id);
        if (cur_ver == 0U) {
            return std::unexpected("CompiledShadowDag: target container is not alive in EntityRegistry");
        }
        target.version = cur_ver;
    }

    if (affected_root_ids.empty()) {
        return std::unexpected("CompiledShadowDag: affected_root_ids must not be empty");
    }

    std::unordered_set<EntityId> root_id_set;
    root_id_set.reserve(affected_root_ids.size());
    for (EntityId const id: affected_root_ids) {
        if (!id.isValid()) {
            return std::unexpected("CompiledShadowDag: affected_root_ids contains an invalid EntityId");
        }
        if (!root_id_set.insert(id).second) {
            return std::unexpected("CompiledShadowDag: duplicate EntityId in affected_root_ids");
        }
    }

    // Iterative post-order DFS backward to collect only OpNodes reachable from affected_root_ids.
    struct VisitState {
        bool affected{false};
        bool in_progress{false};
        bool done{false};
    };
    struct DfsFrame {
        VersionedEntityId vid{};
        std::optional<OpNode> op;
        std::size_t next_edge_idx{0};
        bool any_affected{false};
    };

    std::unordered_map<VersionedEntityId, VisitState> states;
    std::vector<std::pair<VersionedEntityId, OpNode>> ordered_ops;
    std::unordered_map<EntityId, VersionedEntityId> matched_roots;

    std::vector<DfsFrame> stack;
    stack.push_back(DfsFrame{.vid = target});

    while (!stack.empty()) {
        auto & frame = stack.back();
        auto & st = states[frame.vid];

        if (!st.in_progress && !st.done) {
            st.in_progress = true;

            if (root_id_set.contains(frame.vid.id)) {
                matched_roots.emplace(frame.vid.id, frame.vid);
                st.in_progress = false;
                st.done = true;
                st.affected = true;
                stack.pop_back();
                continue;
            }

            frame.op = reg->findProducerOp(frame.vid);
            if (!frame.op.has_value()) {
                st.in_progress = false;
                st.done = true;
                st.affected = false;
                stack.pop_back();
                continue;
            }
        }

        if (st.done) {
            stack.pop_back();
            continue;
        }

        auto const & inputs = frame.op.value().inputs;
        bool pushed_child = false;
        while (frame.next_edge_idx < inputs.size()) {
            OpInputEdge const & edge = inputs[frame.next_edge_idx++];
            if (edge.kind != OpInputKind::DataContainer) {
                continue;
            }
            auto const child_it = states.find(edge.source);
            if (child_it != states.end()) {
                if (child_it->second.in_progress) {
                    return std::unexpected("CompiledShadowDag: cycle detected in provenance DAG");
                }
                if (child_it->second.affected) {
                    frame.any_affected = true;
                }
                continue;
            }
            --frame.next_edge_idx;
            stack.push_back(DfsFrame{.vid = edge.source});
            pushed_child = true;
            break;
        }

        if (pushed_child) {
            continue;
        }

        if (frame.any_affected) {
            ordered_ops.emplace_back(frame.vid, std::move(frame.op.value()));
        }
        st.in_progress = false;
        st.done = true;
        st.affected = frame.any_affected;
        stack.pop_back();
    }

    if (!states[target].affected) {
        return std::unexpected(
                "CompiledShadowDag: target container does not depend on any specified root");
    }

    auto impl = std::make_unique<Impl>();
    impl->target_vid = target;

    impl->matched_root_vids.reserve(matched_roots.size());
    for (EntityId const id: affected_root_ids) {
        if (auto const it = matched_roots.find(id); it != matched_roots.end()) {
            impl->matched_root_vids.push_back(it->second);
        }
    }

    impl->nodes.reserve(ordered_ops.size());
    for (auto const & [out_vid, op]: ordered_ops) {
        if (op.steps.size() == 1U && op.steps.front().operation_name == "TensorDesign") {
            if (auto v2_shadow = Neuralyzer::TensorDesign::CompiledTensorDesignShadowOp::compile(
                        op, base_payloads);
                v2_shadow.has_value()) {
                impl->nodes.emplace_back(CompiledTensorDesignShadowNode{
                        .output_vid = out_vid,
                        .shadow_op = std::move(*v2_shadow)});
                continue;
            }
            auto compiled = compileTensorDesignOp(op, out_vid);
            if (!compiled.has_value()) {
                return std::unexpected(compiled.error());
            }
            impl->nodes.emplace_back(std::move(compiled.value()));
        } else {
            auto compiled = compileTransformsV2Op(op, out_vid);
            if (!compiled.has_value()) {
                return std::unexpected(compiled.error());
            }
            impl->nodes.emplace_back(std::move(compiled.value()));
        }
    }

    return CompiledShadowDag(std::move(impl));
}

VersionedEntityId CompiledShadowDag::targetVid() const noexcept {
    return _impl ? _impl->target_vid : VersionedEntityId{};
}

std::span<VersionedEntityId const> CompiledShadowDag::matchedRootVids() const noexcept {
    if (!_impl) {
        return {};
    }
    return _impl->matched_root_vids;
}

std::size_t CompiledShadowDag::nodeCount() const noexcept {
    return _impl ? _impl->nodes.size() : 0U;
}

std::expected<void, std::string> CompiledShadowDag::evaluateOnce(
        OverlayPayloadProvider & overlay) const {
    if (!_impl) {
        return std::unexpected("CompiledShadowDag: cannot evaluate moved-from CompiledShadowDag");
    }

    for (CompiledNode const & node: _impl->nodes) {
        auto step_res = std::visit(
                [&overlay](auto const & concrete_node) -> std::expected<void, std::string> {
                    using NodeT = std::decay_t<decltype(concrete_node)>;
                    if constexpr (std::is_same_v<NodeT, CompiledTensorDesignShadowNode>) {
                        auto out = concrete_node.shadow_op.evaluate(overlay);
                        if (!out.has_value()) {
                            return std::unexpected(
                                    "CompiledShadowDag: TensorDesign shadow replay failed: " +
                                    Neuralyzer::Transforms::V2::formatPipelineError(out.error()));
                        }
                        overlay.putPayload(concrete_node.output_vid, DataTypeVariant{std::move(*out)});
                        return {};
                    } else if constexpr (std::is_same_v<NodeT, CompiledTensorDesignNode>) {
                        return executeTensorDesignNode(concrete_node, overlay);
                    } else {
                        return executeTransformsV2Node(concrete_node, overlay);
                    }
                },
                node);
        if (!step_res.has_value()) {
            return std::unexpected(step_res.error());
        }
    }

    return {};
}

}// namespace Neuralyzer::Diagnostics
