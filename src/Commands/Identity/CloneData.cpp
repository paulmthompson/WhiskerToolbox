/**
 * @file CloneData.cpp
 * @brief Implementation of the CloneData command
 */

#include "CloneData.hpp"

#include "CommandProvenanceHelpers.hpp"
#include "Commands/MutationGuard.hpp"
#include "Core/CommandContext.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "DataManager/DataManager.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Entity/Lineage/ProvenanceDag.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/TensorData.hpp"

#include <rfl/json.hpp>

#include <memory>
#include <ranges>
#include <type_traits>
#include <utility>

namespace commands {

namespace {

template<typename RaggedT, typename ElemT>
[[nodiscard]] std::shared_ptr<RaggedT> cloneRaggedContainer(RaggedT const & src) {
    auto pair_view = src.elementsView() | std::views::transform([](auto const elem) {
                         if constexpr (std::is_trivially_copyable_v<ElemT> &&
                                       sizeof(ElemT) <= sizeof(void *)) {
                             return std::pair<TimeFrameIndex, ElemT>{elem.time(), elem.data()};
                         } else {
                             return std::pair<TimeFrameIndex, ElemT const &>{
                                     elem.time(), elem.data()};
                         }
                     });
    auto cloned = std::make_shared<RaggedT>(pair_view);
    if constexpr (requires { cloned->setImageSize(src.getImageSize()); }) {
        cloned->setImageSize(src.getImageSize());
    }
    return cloned;
}

[[nodiscard]] std::optional<DataTypeVariant> cloneContainerPayload(
        DataTypeVariant const & src_var,
        std::string & out_error) {
    return std::visit(
            [&](auto const & ptr) -> std::optional<DataTypeVariant> {
                if (!ptr) {
                    out_error = "Source container payload is null";
                    return std::nullopt;
                }
                using DataT = std::decay_t<decltype(*ptr)>;
                if constexpr (std::is_same_v<DataT, PointData>) {
                    return DataTypeVariant{cloneRaggedContainer<PointData, Point2D<float>>(*ptr)};
                } else if constexpr (std::is_same_v<DataT, LineData>) {
                    return DataTypeVariant{cloneRaggedContainer<LineData, Line2D>(*ptr)};
                } else if constexpr (std::is_same_v<DataT, MaskData>) {
                    return DataTypeVariant{cloneRaggedContainer<MaskData, Mask2D>(*ptr)};
                } else if constexpr (std::is_same_v<DataT, AnalogTimeSeries> ||
                                     std::is_same_v<DataT, DigitalIntervalSeries>) {
                    return DataTypeVariant{ptr->materialize()};
                } else if constexpr (std::is_same_v<DataT, RaggedAnalogTimeSeries>) {
                    return DataTypeVariant{
                            cloneRaggedContainer<RaggedAnalogTimeSeries, float>(*ptr)};
                } else if constexpr (std::is_same_v<DataT, DigitalEventSeries>) {
                    if (ptr->storesRelativeTimes()) {
                        out_error = "Cannot clone relative-time DigitalEventSeries";
                        return std::nullopt;
                    }
                    return DataTypeVariant{ptr->materialize()};
                } else if constexpr (std::is_same_v<DataT, TensorData>) {
                    return DataTypeVariant{std::make_shared<TensorData>(ptr->materialize())};
                } else {
                    out_error = "Data type does not support CloneData";
                    return std::nullopt;
                }
            },
            src_var);
}

}// namespace

CloneData::CloneData(CloneDataParams p)
    : _params(std::move(p)) {}

std::string CloneData::commandName() const { return "CloneData"; }

std::string CloneData::toJson() const { return rfl::json::write(_params); }

bool CloneData::isUndoable() const { return true; }

CommandResult CloneData::execute(CommandContext const & ctx) {
    if (!ctx.data_manager) {
        return CommandResult::error("DataManager is null");
    }
    auto * reg = ctx.data_manager->getEntityRegistry();
    if (!reg) {
        return CommandResult::error("EntityRegistry is null");
    }
    if (_params.source_key.empty() || _params.destination_key.empty()) {
        return CommandResult::error("source_key and destination_key must be non-empty");
    }

    EntityId const src_cid = ctx.data_manager->resolveDataKey(_params.source_key);
    if (!src_cid.isValid()) {
        return CommandResult::error(
                "Source key '" + _params.source_key + "' not found in DataManager");
    }

    EntityId const existing_dst_cid = ctx.data_manager->resolveDataKey(_params.destination_key);
    if (existing_dst_cid.isValid() && !_params.overwrite) {
        return CommandResult::error(
                "Destination key '" + _params.destination_key +
                "' already exists; set overwrite=true to replace");
    }

    auto const src_var = ctx.data_manager->getDataVariant(src_cid);
    if (!src_var.has_value()) {
        return CommandResult::error("Source container variant not found in DataManager");
    }

    TimeKey const src_tk = ctx.data_manager->getTimeKey(src_cid);
    if (src_tk.empty() || !ctx.data_manager->hasTime(src_tk)) {
        return CommandResult::error("Source container has no hosted TimeFrame clock");
    }

    VersionedEntityId const src_vid = detail::snapshotContainerVersion(*ctx.data_manager, src_cid);
    std::size_t const elem_count = detail::countContainerElementsOrRows(*src_var);

    std::string clone_err;
    auto cloned_var = cloneContainerPayload(*src_var, clone_err);
    if (!cloned_var.has_value()) {
        return CommandResult::error(clone_err);
    }

    _replaced_variant.reset();
    _replaced_clock_id = EntityId{0};
    _replaced_time_key = TimeKey{""};
    _replaced_origin = ContainerOrigin::ManualInMemory;
    _replaced_file_origin.reset();
    _replaced_generator_recipe.reset();
    _replaced_existing = existing_dst_cid.isValid();
    if (_replaced_existing) {
        _replaced_variant = ctx.data_manager->getDataVariant(existing_dst_cid);
        _replaced_clock_id = ctx.data_manager->getClockId(existing_dst_cid);
        _replaced_time_key = ctx.data_manager->getTimeKey(existing_dst_cid);
        _replaced_origin =
                reg->containerOrigin(existing_dst_cid).value_or(ContainerOrigin::ManualInMemory);
        _replaced_file_origin = reg->fileOrigin(existing_dst_cid);
        _replaced_generator_recipe = reg->generatorRecipe(existing_dst_cid);
    }

    CommandGuard const guard;
    ContainerWriteResult const write_res = ctx.data_manager->writeData(
            _params.destination_key,
            std::move(*cloned_var),
            src_tk,
            ContainerWriteOptions{
                    .mode = _params.overwrite ? ContainerWriteMode::WholesaleReplacement
                                              : ContainerWriteMode::NewContainer,
                    .origin = ContainerOrigin::Derived});
    if (!write_res.ok()) {
        _replaced_variant.reset();
        _replaced_file_origin.reset();
        _replaced_generator_recipe.reset();
        _replaced_existing = false;
        return CommandResult::error(
                "Failed to write cloned container '" + _params.destination_key + "'");
    }

    _cloned_container_id = write_res.container_id;
    _executed = true;

    if (src_vid.isValid()) {
        using namespace Neuralyzer::Entity::Lineage;
        VersionedEntityId const dst_vid{
                .id = write_res.container_id,
                .version = write_res.version};
        static_cast<void>(reg->commitOpNode(OpNode{
                .inputs = {OpInputEdge{
                        .source = src_vid,
                        .kind = OpInputKind::DataContainer,
                        .input_slot_idx = 0U}},
                .outputs = {OpOutputEdge{
                        .target = dst_vid,
                        .mapping = AffineBijection1To1{
                                .element_count = elem_count,
                                .src_offset = 0},
                        .stencil = PointwiseCoupling{},
                        .mapping_input_slot = 0U}},
                .steps = {StepRecipe{.operation_name = "CloneData", .params_json = toJson()}}}));
    }

    return CommandResult::ok({_params.destination_key});
}

CommandResult CloneData::undo(CommandContext const & ctx) {
    if (!_executed) {
        return CommandResult::error("CloneData::undo called before execute");
    }
    if (!ctx.data_manager) {
        return CommandResult::error("DataManager is null");
    }
    auto * reg = ctx.data_manager->getEntityRegistry();
    if (!reg) {
        return CommandResult::error("EntityRegistry is null");
    }

    std::string restore_key = _params.destination_key;
    CommandGuard const guard;
    if (_cloned_container_id.isValid() && ctx.data_manager->hasData(_cloned_container_id)) {
        std::string const cur_name = reg->containerName(_cloned_container_id);
        if (!cur_name.empty()) {
            restore_key = cur_name;
        }
        ctx.data_manager->deleteData(_cloned_container_id);
    } else {
        ctx.data_manager->deleteData(restore_key);
    }

    if (_replaced_existing && _replaced_variant.has_value()) {
        TimeKey restore_tk{""};
        if (_replaced_clock_id.isValid() && ctx.data_manager->hasTime(_replaced_clock_id)) {
            restore_tk = TimeKey(reg->containerName(_replaced_clock_id));
        }
        if (restore_tk.empty() && !_replaced_time_key.empty() &&
            ctx.data_manager->hasTime(_replaced_time_key)) {
            restore_tk = _replaced_time_key;
        }
        if (!restore_tk.empty()) {
            ContainerWriteResult const res = ctx.data_manager->writeData(
                    restore_key,
                    *_replaced_variant,
                    restore_tk,
                    ContainerWriteOptions{
                            .mode = ContainerWriteMode::NewContainer,
                            .origin = _replaced_origin});
            if (res.ok()) {
                if (_replaced_file_origin.has_value()) {
                    reg->setFileOrigin(res.container_id, std::move(*_replaced_file_origin));
                } else if (_replaced_generator_recipe.has_value()) {
                    reg->setGeneratorRecipe(
                            res.container_id, std::move(*_replaced_generator_recipe));
                }
            }
        }
    }

    _replaced_variant.reset();
    _replaced_file_origin.reset();
    _replaced_generator_recipe.reset();
    _replaced_existing = false;
    _cloned_container_id = EntityId{0};
    _executed = false;
    return CommandResult::ok({restore_key});
}

}// namespace commands
