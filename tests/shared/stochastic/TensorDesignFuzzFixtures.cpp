/**
 * @file TensorDesignFuzzFixtures.cpp
 * @brief Shared stochastic `DesignSpec` workspace seeding, registry-driven recipe decoding via
 *        `PipelineFuzzFixtures`, seed corpus collection, and 3-way parity verification.
 */
#include "stochastic/TensorDesignFuzzFixtures.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "Commands/Core/CommandContext.hpp"
#include "DataManager/DataManager.hpp"
#include "DataManager/Replay/OverlayPayloadProvider.hpp"
#include "DataManager/utils/DataTypeIndexBridge.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "Entity/EntityGroupManager.hpp"
#include "Entity/EntityRegistry.hpp"
#include "TensorDesign/CompiledTensorDesignPlan.hpp"
#include "TensorDesign/TensorDesignBuilder.hpp"
#include "TensorDesign/TensorDesignShadowReplay.hpp"
#include "Tensors/RowDescriptor.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/ClockTicks.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/interval_data.hpp"
#include "TransformsV2/Commands/RunTransformsV2Pipeline.hpp"
#include "TransformsV2/core/ElementRegistry.hpp"
#include "TransformsV2/core/TypeChainResolver.hpp"
#include "TransformsV2/extension/PipelineDescriptorBuilder.hpp"
#include "TransformsV2/extension/gatherResult/GatherPipelineExecutor.hpp"
#include "TransformsV2/io/PipelineLoader.hpp"

#include <rfl/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <random>
#include <span>
#include <string>
#include <typeindex>
#include <utility>
#include <vector>

namespace Neuralyzer::TestStochastic {

namespace {

using TensorDesign::ColumnSpec;
using TensorDesign::CompiledTensorDesignPlan;
using TensorDesign::CompiledTensorDesignShadowOp;
using TensorDesign::DesignSpec;
using TensorDesign::RowSourceKind;
using TensorDesign::RowSourceSpec;
using Transforms::V2::ElementRegistry;
using Transforms::V2::makePipelineStepDescriptor;
using Transforms::V2::RowInputDescriptor;
using Transforms::V2::Examples::PipelineDescriptor;
using TypeTraits::tryDmDataTypeToContainerTypeIndex;

[[nodiscard]] bool sameFloatValueOrNaN(float const a, float const b) noexcept {
    return (std::isnan(a) && std::isnan(b)) || (a == b);
}

[[nodiscard]] std::optional<std::string> compareFlatVectors(
        std::span<float const> const lhs,
        std::span<float const> const rhs,
        char const * const label) {
    if (lhs.size() != rhs.size()) {
        return std::string(label) + ": flat size mismatch (" + std::to_string(lhs.size()) +
               " vs " + std::to_string(rhs.size()) + ")";
    }
    for (std::size_t i = 0U; i < lhs.size(); ++i) {
        if (!sameFloatValueOrNaN(lhs[i], rhs[i])) {
            return std::string(label) + ": cell[" + std::to_string(i) + "] mismatch (" +
                   std::to_string(lhs[i]) + " vs " + std::to_string(rhs[i]) + ")";
        }
    }
    return std::nullopt;
}

[[nodiscard]] std::vector<std::string> collectKeysOfType(
        std::span<LiveContainerEntry const> const live,
        DM_DataType const target_type) {
    std::vector<std::string> keys;
    for (LiveContainerEntry const & entry: live) {
        if (entry.data_type == target_type) {
            keys.push_back(entry.key);
        }
    }
    return keys;
}

void seedCrossClockAndUpstreamHop(
        DataManager & dm,
        FuzzTensorDesignWorkspaceSpec const & ws_spec) {
    std::vector<float> fast_vals(24, 0.0f);
    std::vector<TimeFrameIndex> fast_tfi;
    fast_tfi.reserve(24);
    for (int i = 0; i < 24; ++i) {
        fast_vals[static_cast<std::size_t>(i)] = static_cast<float>(i) * 1.5f + 3.0f;
        fast_tfi.emplace_back(i * 3);
    }
    dm.setData(
            "ana_fast",
            std::make_shared<AnalogTimeSeries>(std::move(fast_vals), std::move(fast_tfi)),
            TimeKey("fast_clk"));
    dm.setData(
            "ev_fast",
            std::make_shared<DigitalEventSeries>(std::vector<TimeFrameIndex>{
                    TimeFrameIndex{2}, TimeFrameIndex{9}, TimeFrameIndex{17},
                    TimeFrameIndex{31}, TimeFrameIndex{55}}),
            TimeKey("fast_clk"));

    if (ws_spec.extra_clock_mode % 3U == 1U) {
        dm.setTime(TimeKey("stub_clk"), std::make_shared<TimeFrame>(std::vector<int>{}));
    } else if (ws_spec.extra_clock_mode % 3U == 2U) {
        dm.setTime(
                TimeKey("offset_clk"),
                std::make_shared<TimeFrame>(std::vector<int>{15, 45, 95, 165, 255}));
        dm.setData(
                "ana_offset",
                std::make_shared<AnalogTimeSeries>(
                        std::vector<float>{11.0f, 22.0f, 33.0f, 44.0f, 55.0f},
                        std::vector<TimeFrameIndex>{
                                TimeFrameIndex{0}, TimeFrameIndex{1}, TimeFrameIndex{2},
                                TimeFrameIndex{3}, TimeFrameIndex{4}}),
                TimeKey("offset_clk"));
    }

    if ((ws_spec.upstream_hop_mode % 4U) == 0U) {
        return;
    }
    std::vector<LiveContainerEntry> hop_roots;
    for (LiveContainerEntry const & e: collectLiveContainers(dm)) {
        if (e.data_type == DM_DataType::DigitalEvent ||
            e.data_type == DM_DataType::DigitalInterval ||
            e.data_type == DM_DataType::Mask || e.data_type == DM_DataType::Line) {
            hop_roots.push_back(e);
        }
    }
    if (hop_roots.empty()) {
        return;
    }
    auto const & root = hop_roots[ws_spec.upstream_hop_mode % hop_roots.size()];
    auto const payload = dm.getDataVariant(root.key);
    if (!payload.has_value()) {
        return;
    }
    auto desc = decodeTypedPipelineDescriptor(
            *payload, {FuzzStepSpec{.transform_selector = ws_spec.upstream_hop_mode}});
    if (!desc.has_value()) {
        return;
    }
    auto inline_generic =
            rfl::json::read<rfl::Generic>(Transforms::V2::Examples::savePipelineToJson(*desc));
    if (!inline_generic) {
        return;
    }
    commands::CommandContext ctx;
    ctx.data_manager = std::shared_ptr<DataManager>(&dm, [](DataManager *) {});
    commands::RunTransformsV2Pipeline cmd(commands::RunTransformsV2PipelineParams{
            .input_key = root.key,
            .output_key = "hop_derived",
            .inline_pipeline = std::move(inline_generic.value())});
    static_cast<void>(cmd.execute(ctx));
}

void seedWorkspaceEntityGroups(DataManager & dm) {
    EntityRegistry * const reg = dm.getEntityRegistry();
    if (reg == nullptr) {
        return;
    }
    auto & groups = reg->groupManager();
    auto const live = collectLiveContainers(dm);

    GroupId const elem_gid = groups.createGroup("elem_grp");
    std::vector<EntityId> line_members;
    for (std::string const & key: collectKeysOfType(live, DM_DataType::Line)) {
        for (EntityId const eid: collectOwnedDiscreteElements(dm, dm.resolveDataKey(key))) {
            line_members.push_back(eid);
            if (line_members.size() >= 5U) {
                break;
            }
        }
    }
    if (!line_members.empty()) {
        static_cast<void>(groups.addEntitiesToGroup(elem_gid, line_members));
    }

    GroupId const cohort_gid =
            groups.createContainerCohort("cohort_ev", DM_DataType::DigitalEvent);
    std::vector<EntityId> cohort_cids;
    for (std::string const & key: collectKeysOfType(live, DM_DataType::DigitalEvent)) {
        EntityId const cid = dm.resolveDataKey(key);
        if (cid.isValid()) {
            cohort_cids.push_back(cid);
        }
    }
    if (!cohort_cids.empty()) {
        static_cast<void>(groups.addEntitiesToGroup(cohort_gid, cohort_cids));
    }
}

[[nodiscard]] RowSourceSpec selectFuzzRowSource(
        DataManager & dm,
        FuzzTensorDesignInput const & input) {
    if ((input.row_kind_selector % 16U) == 15U) {
        return RowSourceSpec{.kind = RowSourceKind::None};
    }
    std::uint8_t const mode = input.row_kind_selector % 5U;
    if (mode == 3U) {
        auto const clocks = collectLiveClockKeys(dm);
        if (!clocks.empty()) {
            return RowSourceSpec{
                    .kind = RowSourceKind::TimeFrame,
                    .time_key = clocks[input.row_source_selector % clocks.size()]};
        }
    }
    if (mode == 4U) {
        if (EntityRegistry const * const reg = dm.getEntityRegistry(); reg != nullptr) {
            auto gids = reg->groupManager().getAllGroupIds();
            if (!gids.empty()) {
                std::ranges::sort(gids);
                return RowSourceSpec{
                        .kind = RowSourceKind::EntityGroup,
                        .group_id = gids[input.row_source_selector % gids.size()].id};
            }
        }
    }
    auto live = collectLiveContainers(dm);
    std::erase_if(live, [](LiveContainerEntry const & e) {
        return e.data_type == DM_DataType::Media || e.data_type == DM_DataType::Unknown;
    });
    if (live.empty()) {
        return RowSourceSpec{.kind = RowSourceKind::None};
    }
    return RowSourceSpec{
            .kind = RowSourceKind::DataContainer,
            .data_key = live[input.row_source_selector % live.size()].key};
}

[[nodiscard]] ColumnSpec decodeFuzzColumnSpec(
        DataManager & dm,
        std::span<LiveContainerEntry const> const live,
        RowSourceSpec const & row_source,
        std::optional<RowInputDescriptor> const & row_input_opt,
        std::size_t const col_idx,
        FuzzColumnPipelineSpec const & spec) {
    ColumnSpec col;
    col.name = "col_" + std::to_string(col_idx);

    if (spec.allow_type_mismatch || !row_input_opt.has_value()) {
        bool const is_iv =
                row_input_opt.has_value() &&
                row_input_opt->dereferenced_value_type == std::type_index(typeid(ClockTicksInterval));
        if (auto bad = makePipelineStepDescriptor(is_iv ? "CalculateLineLength" : "IntervalMetric")) {
            col.pipeline.steps.push_back(std::move(*bad));
        }
        return col;
    }

    RowInputDescriptor const & row_input = *row_input_opt;
    std::type_index const val_t = row_input.dereferenced_value_type;
    std::uint8_t const proj = spec.projection_selector % 4U;

    // Shape 1: Bulk ClockTicks sampling or external [N, K] TensorData block on matching TensorData rows
    if (proj == 1U && val_t == std::type_index(typeid(ClockTicks))) {
        if (row_source.kind == RowSourceKind::DataContainer &&
            dm.getType(row_source.data_key) == DM_DataType::Tensor &&
            (spec.target_slot_selector % 2U == 1U)) {
            RowInputDescriptor const tensor_in{
                    .entity_kind = EntityKind::ContainerEntity,
                    .dereferenced_value_type = typeid(TensorData)};
            if (auto blk = decodeTypedRowPipelineDescriptor(
                        tensor_in, spec.pipeline_steps, typeid(TensorData))) {
                col.source_key = row_source.data_key;
                col.pipeline = std::move(*blk);
                return col;
            }
        }
        auto const analog_keys = collectKeysOfType(live, DM_DataType::Analog);
        if (!analog_keys.empty()) {
            col.source_key = analog_keys[spec.target_slot_selector % analog_keys.size()];
            return col;
        }
    }

    // Shape 2: External viewable container sliced via GatherResult
    if ((proj == 2U || proj == 3U) && row_input.entity_kind != EntityKind::ContainerEntity) {
        std::vector<std::pair<std::string, std::type_index>> viewable;
        for (LiveContainerEntry const & e: live) {
            auto const ctype = tryDmDataTypeToContainerTypeIndex(e.data_type);
            if (ctype.has_value() && Gather::supportsIntervalGather(*ctype)) {
                viewable.emplace_back(e.key, *ctype);
            }
        }
        if (!viewable.empty()) {
            auto const & [tkey, ttype] = viewable[spec.target_slot_selector % viewable.size()];
            bool const direct_iv =
                    (val_t == std::type_index(typeid(ClockTicksInterval))) && !spec.use_window_pipeline;
            auto win = direct_iv ? std::nullopt
                                 : decodeTypedRowPipelineDescriptor(
                                           row_input, spec.window_steps, typeid(ClockTicksInterval));
            auto slice = decodeTypedContainerToScalarDescriptor(
                    ttype, spec.pipeline_steps, spec.reduction_selector);
            if ((direct_iv || win.has_value()) && slice.has_value()) {
                col.source_key = tkey;
                col.half_open = spec.half_open;
                col.window_pipeline = std::move(win);
                col.pipeline = std::move(*slice);
                return col;
            }
        }
    }

    // Shape 0 (default): Direct $row element batch, cohort container reduction, or [N, K] TensorData block
    std::type_index const target_out =
            (val_t == std::type_index(typeid(TensorData))) ? std::type_index(typeid(TensorData))
                                                           : std::type_index(typeid(float));
    auto const analog_keys = collectKeysOfType(live, DM_DataType::Analog);
    if (auto direct = decodeTypedRowPipelineDescriptor(
                row_input, spec.pipeline_steps, target_out, analog_keys)) {
        col.pipeline = std::move(*direct);
    }
    return col;
}

[[nodiscard]] std::optional<std::string> verifyDerivedRowDescriptor(
        DataManager & dm,
        DesignSpec const & spec,
        TensorData const & tensor) {
    switch (spec.row_source.kind) {
        case RowSourceKind::TimeFrame:
            return (tensor.rowType() == ::RowType::TimeFrameIndex)
                           ? std::nullopt
                           : std::optional<std::string>{"Expected TimeFrameIndex rows for TimeFrame"};
        case RowSourceKind::EntityGroup:
            return (tensor.rowType() == ::RowType::EntityId)
                           ? std::nullopt
                           : std::optional<std::string>{"Expected EntityId rows for EntityGroup"};
        case RowSourceKind::DataContainer: {
            DM_DataType const dt = dm.getType(spec.row_source.data_key);
            if (dt == DM_DataType::Analog && tensor.rowType() != ::RowType::TimeFrameIndex) {
                return "Expected TimeFrameIndex rows for AnalogTimeSeries row source";
            }
            if (dt == DM_DataType::Tensor) {
                auto const src_t = dm.getData<TensorData>(spec.row_source.data_key);
                if (src_t && tensor.rowType() != src_t->rowType()) {
                    return "Expected TensorData row source to preserve source RowType";
                }
                return std::nullopt;
            }
            if (dt != DM_DataType::Analog && tensor.rowType() != ::RowType::EntityId) {
                return "Expected EntityId rows for hosted discrete DataContainer row source";
            }
            return std::nullopt;
        }
        case RowSourceKind::None:
            return "Unexpected built tensor for RowSourceKind::None";
    }
    return std::nullopt;
}

}// namespace

void populateFuzzTensorDesignWorkspace(
        DataManager & dm,
        FuzzTensorDesignWorkspaceSpec const & ws_spec) {
    std::mt19937_64 rng(ws_spec.rng_seed == 0ULL ? 1ULL : ws_spec.rng_seed);
    std::uint64_t next_serial = 1ULL;
    std::vector<HostedDataSlot> slots;
    static_cast<void>(seedAllWorkspaceFamilies(dm, rng, next_serial, slots));
    seedCrossClockAndUpstreamHop(dm, ws_spec);
    seedWorkspaceEntityGroups(dm);
}

DesignSpec decodeFuzzTensorDesignSpec(
        DataManager & dm,
        FuzzTensorDesignInput const & input) {
    DesignSpec spec;
    spec.tensor_key = "fuzz_designed_tensor";
    if (input.explicit_output_time_key) {
        auto const clocks = collectLiveClockKeys(dm);
        if (!clocks.empty()) {
            spec.output_time_key = clocks[input.row_source_selector % clocks.size()];
        }
    }
    spec.row_source = selectFuzzRowSource(dm, input);

    auto const row_desc_res = CompiledTensorDesignPlan::describeRowSource(dm, spec.row_source);
    std::optional<RowInputDescriptor> const row_input_opt =
            row_desc_res.has_value() ? std::optional<RowInputDescriptor>{*row_desc_res}
                                     : std::nullopt;
    auto const live = collectLiveContainers(dm);

    std::size_t const col_count = std::clamp<std::size_t>(input.columns.size(), 0U, 6U);
    spec.columns.reserve(col_count);
    for (std::size_t c = 0U; c < col_count; ++c) {
        spec.columns.push_back(decodeFuzzColumnSpec(
                dm, live, spec.row_source, row_input_opt, c, input.columns[c]));
    }
    return spec;
}

std::vector<std::tuple<std::string, FuzzTensorDesignWorkspaceSpec>>
collectTensorDesignJsonSeeds() {
    std::vector<std::tuple<std::string, FuzzTensorDesignWorkspaceSpec>> seeds;
    for (std::uint8_t hop = 0U; hop < 4U; ++hop) {
        FuzzTensorDesignWorkspaceSpec const ws{
                .rng_seed = 42ULL + hop,
                .extra_clock_mode = static_cast<std::uint8_t>(hop % 3U),
                .upstream_hop_mode = hop};
        DataManager dm;
        populateFuzzTensorDesignWorkspace(dm, ws);

        for (std::uint8_t rk = 0U; rk < 5U; ++rk) {
            FuzzTensorDesignInput const inp{
                    .row_kind_selector = rk,
                    .row_source_selector = static_cast<std::uint8_t>(rk * 3U + hop),
                    .explicit_output_time_key = (rk % 2U == 1U),
                    .columns = {
                            FuzzColumnPipelineSpec{
                                    .projection_selector = 0U,
                                    .target_slot_selector = rk,
                                    .pipeline_steps = {FuzzStepSpec{.transform_selector = hop}}},
                            FuzzColumnPipelineSpec{
                                    .projection_selector = static_cast<std::uint8_t>((rk % 3U) + 1U),
                                    .target_slot_selector = static_cast<std::uint8_t>(hop + 1U),
                                    .use_window_pipeline = (rk % 2U == 0U),
                                    .half_open = (hop % 2U == 1U),
                                    .window_steps = {FuzzStepSpec{.transform_selector = rk}},
                                    .pipeline_steps = {FuzzStepSpec{.transform_selector = hop}},
                                    .reduction_selector = rk}}};
            DesignSpec const spec = decodeFuzzTensorDesignSpec(dm, inp);
            if (auto const plan = CompiledTensorDesignPlan::compile(dm, spec);
                plan.has_value() && plan->materialize(dm).has_value()) {
                seeds.emplace_back(TensorDesign::serializeDesignSpecJson(spec), ws);
            }
        }
    }
    return seeds;
}

std::optional<std::string> verifyDesignedTensorInvariants(
        DataManager & dm,
        DesignSpec const & spec,
        TensorData & lazy_tensor,
        CompiledTensorDesignPlan const * const precompiled_plan,
        std::string const * const keep_registered_key) {
    if (lazy_tensor.ndim() != 2U || lazy_tensor.numRows() == 0U ||
        lazy_tensor.numColumns() == 0U) {
        return "Built TensorData must be a non-empty 2D matrix";
    }
    if (auto const rd_err = verifyDerivedRowDescriptor(dm, spec, lazy_tensor)) {
        return rd_err;
    }
    for (std::size_t c = 0U; c < lazy_tensor.numColumns(); ++c) {
        if (lazy_tensor.getColumn(c).size() != lazy_tensor.numRows()) {
            return "getColumn(" + std::to_string(c) + ") length mismatch";
        }
    }
    std::vector<float> const lazy_flat = lazy_tensor.materializeFlat();
    if (lazy_flat.size() != lazy_tensor.numRows() * lazy_tensor.numColumns()) {
        return "materializeFlat() size does not equal numRows * numColumns";
    }

    // 1. Eager materialize(dm) parity
    std::optional<CompiledTensorDesignPlan> owned_plan;
    CompiledTensorDesignPlan const * plan = precompiled_plan;
    if (plan == nullptr) {
        auto compiled = CompiledTensorDesignPlan::compile(dm, spec);
        if (!compiled.has_value()) {
            return "CompiledTensorDesignPlan::compile failed on a successfully built DesignSpec";
        }
        owned_plan.emplace(std::move(*compiled));
        plan = &*owned_plan;
    }
    auto const eager = plan->materialize(dm);
    if (!eager.has_value()) {
        if (eager.error().code == Transforms::V2::PipelineErrorCode::NullContainerOutput) {
            // Data-dependent empty-slice container transform rejection (e.g. AnalogDifference on a
            // 0-sample trial window): lazy evaluation must degrade that column cleanly to NaN.
            bool const has_nan_fallback = std::ranges::any_of(
                    lazy_flat, [](float const v) { return std::isnan(v); });
            return has_nan_fallback
                           ? std::nullopt
                           : std::optional<std::string>{
                                     "Lazy tensor did not emit NaN fallback when materialize returned NullContainerOutput"};
        }
        return "CompiledTensorDesignPlan::materialize(dm) failed: " +
               Transforms::V2::formatPipelineError(eager.error());
    }
    if (eager->rows() != lazy_tensor.rows()) {
        return "Eager materialize(dm) RowDescriptor differs from buildLazy(dm)";
    }
    if (auto const diff =
                compareFlatVectors(lazy_flat, eager->materializeFlat(), "buildLazy vs materialize(dm)")) {
        return diff;
    }

    // 2. OpNode registration + CompiledTensorDesignShadowOp::evaluate(unperturbed_overlay) parity
    bool const keep_registered =
            (keep_registered_key != nullptr && !keep_registered_key->empty());
    DesignSpec reg_spec = spec;
    reg_spec.tensor_key = keep_registered ? *keep_registered_key : std::string{"__fuzz_td_registered__"};
    auto const out_tk = TensorDesign::resolveOutputTimeKey(dm, reg_spec);
    if (!out_tk.has_value()) {
        return "resolveOutputTimeKey returned nullopt on populated fuzz workspace";
    }
    if (!TensorDesign::registerDesignedTensor(
                dm, std::make_shared<TensorData>(*eager), reg_spec, *out_tk)) {
        return "registerDesignedTensor failed for compiled DesignSpec";
    }

    std::optional<std::string> shadow_err;
    if (EntityRegistry const * const reg = dm.getEntityRegistry(); reg != nullptr) {
        auto const hosted = dm.getData<TensorData>(reg_spec.tensor_key);
        if (!hosted) {
            shadow_err = "Hosted registered tensor missing from DataManager";
        } else if (auto const op = reg->findProducerOp(reg->versionedId(hosted->containerId()));
                   !op.has_value()) {
            shadow_err = "Registered designed tensor did not commit a 'TensorDesign' OpNode";
        } else if (auto const shadow_op = CompiledTensorDesignShadowOp::compile(*op, dm);
                   !shadow_op.has_value()) {
            shadow_err = "CompiledTensorDesignShadowOp::compile failed: " +
                         Transforms::V2::formatPipelineError(shadow_op.error());
        } else {
            OverlayPayloadProvider const overlay(&dm);
            auto const replayed = shadow_op->evaluate(overlay);
            if (!replayed.has_value() || !*replayed) {
                shadow_err = "CompiledTensorDesignShadowOp::evaluate(unperturbed_overlay) failed";
            } else {
                shadow_err = compareFlatVectors(
                        lazy_flat,
                        (*replayed)->materializeFlat(),
                        "buildLazy vs CompiledTensorDesignShadowOp::evaluate(overlay)");
            }
        }
    }
    if (!keep_registered || shadow_err.has_value()) {
        static_cast<void>(dm.deleteData(reg_spec.tensor_key));
    }
    return shadow_err;
}

}// namespace Neuralyzer::TestStochastic
