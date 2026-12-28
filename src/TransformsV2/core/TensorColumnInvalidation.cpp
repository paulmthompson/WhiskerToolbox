/**
 * @file TensorColumnInvalidation.cpp
 * @brief Implementation of `DataManager` observer invalidation wiring for lazy tensor columns
 */
#include "TensorColumnInvalidation.hpp"

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "DataManager/DataManager.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Media/Media_Data.hpp"
#include "Observer/Observer_Data.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/TensorData.hpp"
#include "Tensors/storage/LazyColumnTensorStorage.hpp"

#include <memory>
#include <utility>
#include <variant>

namespace Neuralyzer::TensorBuilders {

namespace {

[[nodiscard]] std::shared_ptr<ObserverData> resolveObserverTarget(
        DataManager const & dm,
        EntityId source_id) {
    if (!source_id.isValid()) {
        return nullptr;
    }
    auto const var = dm.getDataVariant(source_id);
    if (!var) {
        return nullptr;
    }
    return std::visit(
            [](auto const & ptr) -> std::shared_ptr<ObserverData> {
                return std::static_pointer_cast<ObserverData>(ptr);
            },
            *var);
}

struct ColumnSubscriptionState {
    std::weak_ptr<ObserverData> target;
    int cb_id = -1;
};

void attachColumnObserver(
        DataManager & dm,
        EntityId src_id,
        std::size_t col,
        std::weak_ptr<LazyInvalidationRelay> const & weak_relay,
        std::shared_ptr<ColumnSubscriptionState> const & sub_state,
        std::shared_ptr<ObserverData> const & obs_target) {
    if (!obs_target || !sub_state) {
        return;
    }
    if (auto prev = sub_state->target.lock()) {
        if (sub_state->cb_id >= 0) {
            prev->removeObserver(sub_state->cb_id);
        }
    }
    sub_state->target = obs_target;
    sub_state->cb_id = obs_target->addObserver([&dm, src_id, col, weak_relay, sub_state]() {
        auto live_relay = weak_relay.lock();
        if (!live_relay) {
            return;
        }
        live_relay->triggerColumnInvalidation(col);
        auto latest_target = resolveObserverTarget(dm, src_id);
        if (latest_target && latest_target != sub_state->target.lock()) {
            attachColumnObserver(dm, src_id, col, weak_relay, sub_state, latest_target);
        }
    });
}

void subscribeColumnEntity(
        DataManager & dm,
        EntityId src_id,
        std::size_t col,
        std::shared_ptr<LazyInvalidationRelay> const & relay,
        std::weak_ptr<LazyInvalidationRelay> const & weak_relay) {
    if (!src_id.isValid()) {
        return;
    }
    auto obs_target = resolveObserverTarget(dm, src_id);
    if (!obs_target) {
        return;
    }

    auto sub_state = std::make_shared<ColumnSubscriptionState>();
    attachColumnObserver(dm, src_id, col, weak_relay, sub_state, obs_target);
    if (sub_state->cb_id >= 0) {
        relay->addCleanup([sub_state]() {
            if (auto live = sub_state->target.lock()) {
                if (sub_state->cb_id >= 0) {
                    live->removeObserver(sub_state->cb_id);
                    sub_state->cb_id = -1;
                }
            }
        });
    }
}

}// namespace

InvalidationWiringFn buildInvalidationWiringFnForColumnEntities(
        DataManager & dm,
        std::span<std::vector<EntityId> const> per_column_source_ids) {
    std::vector<std::vector<EntityId>> owned_groups(
            per_column_source_ids.begin(), per_column_source_ids.end());
    return [&dm, groups = std::move(owned_groups)](
                   LazyColumnTensorStorage & /*storage*/,
                   TensorData & tensor) {
        auto relay = tensor.ensureLazyInvalidationRelay();
        if (!relay) {
            return;
        }
        std::weak_ptr<LazyInvalidationRelay> const weak_relay = relay;

        for (std::size_t col = 0; col < groups.size(); ++col) {
            for (EntityId const src_id: groups[col]) {
                subscribeColumnEntity(dm, src_id, col, relay, weak_relay);
            }
        }
    };
}

InvalidationWiringFn buildInvalidationWiringFnForEntities(
        DataManager & dm,
        std::span<EntityId const> source_ids) {
    std::vector<std::vector<EntityId>> per_column;
    per_column.reserve(source_ids.size());
    for (EntityId const id: source_ids) {
        if (id.isValid()) {
            per_column.push_back({id});
        } else {
            per_column.emplace_back();
        }
    }
    return buildInvalidationWiringFnForColumnEntities(dm, per_column);
}

InvalidationWiringFn buildInvalidationWiringFn(
        DataManager & dm,
        std::vector<std::string> const & source_keys) {
    std::vector<EntityId> source_ids;
    source_ids.reserve(source_keys.size());
    for (auto const & key: source_keys) {
        source_ids.push_back(key.empty() ? EntityId{0} : dm.resolveDataKey(key));
    }
    return buildInvalidationWiringFnForEntities(dm, source_ids);
}

}// namespace Neuralyzer::TensorBuilders
