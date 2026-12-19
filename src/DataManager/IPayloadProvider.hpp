/**
 * @file IPayloadProvider.hpp
 * @brief Minimal read-only payload and clock resolution interface (`IPayloadProvider`)
 *        implemented by `DataManager` and thread-local `OverlayPayloadProvider` replay overlays.
 */
#ifndef NEURALYZER_DATAMANAGER_IPAYLOAD_PROVIDER_HPP
#define NEURALYZER_DATAMANAGER_IPAYLOAD_PROVIDER_HPP

#include "DataManagerTypes.hpp"
#include "Entity/EntityTypes.hpp"
#include "TimeFrame/ClockTicks.hpp"

#include <memory>
#include <optional>
#include <unordered_map>
#include <utility>

class EntityRegistry;
class TimeFrame;

/**
 * @brief Minimal read-only interface for resolving materialized `DataObject` payloads and
 *        `TimeFrame` clocks by `VersionedEntityId` / `EntityId` without `DataManager` coupling.
 *
 * Version semantics:
 * - `getPayload({id, version})`:
 *   - If `version == 0`, returns the latest materialized payload for `id` (if present).
 *   - If `version > 0`, returns the payload **iff** revision `version` of `id` is currently
 *     materialized; returns `std::nullopt` when `id` has been evicted or mutated in place past `version`.
 * - `getClock(clock_id)` / `getClock({clock_id, version})`:
 *   - Resolves the materialized `TimeFrame` for a `TimeFrameEntity` ID.
 */
class IPayloadProvider {
public:
    IPayloadProvider() = default;
    virtual ~IPayloadProvider() = default;

    IPayloadProvider(IPayloadProvider const &) = default;
    IPayloadProvider & operator=(IPayloadProvider const &) = default;
    IPayloadProvider(IPayloadProvider &&) noexcept = default;
    IPayloadProvider & operator=(IPayloadProvider &&) noexcept = default;

    /**
     * @brief Resolve a materialized `DataTypeVariant` payload by `(container_id, version)`.
     */
    [[nodiscard]] virtual std::optional<DataTypeVariant>
    getPayload(VersionedEntityId id) const = 0;

    /**
     * @brief Resolve the latest materialized `DataTypeVariant` payload for @p container_id.
     */
    [[nodiscard]] virtual std::optional<DataTypeVariant>
    getLatestPayload(EntityId container_id) const {
        return getPayload(VersionedEntityId{.id = container_id, .version = 0U});
    }

    /**
     * @brief Resolve a materialized `TimeFrame` clock by `TimeFrameEntity` @p clock_id.
     */
    [[nodiscard]] virtual std::shared_ptr<TimeFrame>
    getClock(EntityId clock_id) const = 0;

    /**
     * @brief Resolve a materialized `TimeFrame` clock matching exact `(clock_id, version)`
     *        (or latest when `clock_rev.version == 0`).
     */
    [[nodiscard]] virtual std::shared_ptr<TimeFrame>
    getClock(VersionedEntityId clock_rev) const;

    /**
     * @brief Return the associated `EntityRegistry` catalog (may be `nullptr` on standalone overlays).
     */
    [[nodiscard]] virtual EntityRegistry const *
    entityRegistry() const noexcept {
        return nullptr;
    }

    /**
     * @brief Resolve a live temporal entity (`Point`, `Line`, `Mask`, `Event`, `Interval`, or
     *        `TimeEntity`) directly to physical `ClockTicks` via its owning `TimeFrame` clock.
     *
     * Enforces the cross-object `ClockTicks` boundary rule without leaking raw `TimeFrameIndex`es:
     * - Returns `std::nullopt` if @p entity_id is unknown, tombstoned (`!isAlive`), or a
     *   `ContainerEntity` / `TimeFrameEntity`.
     * - Automatically consults `this->getClock(clock_id)` so `OverlayPayloadProvider` shadow
     *   workers with perturbed `TimeFrame` clocks return perturbed `ClockTicks`.
     */
    [[nodiscard]] std::optional<ClockTicks>
    resolveEntityClockTicks(EntityId entity_id) const;
};

/**
 * @brief Lightweight thread-local overlay `IPayloadProvider` for `ShadowDagEvaluator` and
 *        detached provenance replay (`0` `DataManager` clones, `0` observer notifications,
 *        `0` `EntityRegistry` mutex locks).
 *
 * Can store multiple historical revisions `(C, v=1)` and `(C, v=2)` simultaneously in its
 * local map while falling back to an optional read-only `base` provider (such as `DataManager`)
 * for unperturbed upstream inputs and clocks.
 */
class OverlayPayloadProvider final : public IPayloadProvider {
public:
    explicit OverlayPayloadProvider(IPayloadProvider const * base = nullptr) noexcept
        : _base(base) {}

    /**
     * @brief Insert or replace an overlay payload for @p id (`id.version == 0` defaults to `1`).
     */
    void putPayload(VersionedEntityId id, DataTypeVariant payload) {
        if (!id.id.isValid()) {
            return;
        }
        std::uint32_t const ver = (id.version == 0U) ? 1U : id.version;
        VersionedEntityId const key{.id = id.id, .version = ver};
        _versioned_payloads[key] = std::move(payload);
        auto const it = _latest_version_by_id.find(id.id);
        if (it == _latest_version_by_id.end() || ver >= it->second) {
            _latest_version_by_id[id.id] = ver;
        }
    }

    /**
     * @brief Insert or replace an overlay `TimeFrame` clock for @p clock_id.
     */
    void putClock(EntityId clock_id, std::shared_ptr<TimeFrame> clock) {
        if (!clock_id.isValid()) {
            return;
        }
        _clocks[clock_id] = std::move(clock);
    }

    void clear() noexcept {
        _versioned_payloads.clear();
        _latest_version_by_id.clear();
        _clocks.clear();
    }

    [[nodiscard]] std::optional<DataTypeVariant>
    getPayload(VersionedEntityId id) const override {
        if (!id.id.isValid()) {
            return std::nullopt;
        }
        if (id.version == 0U) {
            if (auto const latest_it = _latest_version_by_id.find(id.id);
                latest_it != _latest_version_by_id.end()) {
                VersionedEntityId const key{.id = id.id, .version = latest_it->second};
                if (auto const pay_it = _versioned_payloads.find(key);
                    pay_it != _versioned_payloads.end()) {
                    return pay_it->second;
                }
            }
        } else {
            if (auto const pay_it = _versioned_payloads.find(id);
                pay_it != _versioned_payloads.end()) {
                return pay_it->second;
            }
        }
        return _base != nullptr ? _base->getPayload(id) : std::nullopt;
    }

    using IPayloadProvider::getClock;

    [[nodiscard]] std::shared_ptr<TimeFrame>
    getClock(EntityId clock_id) const override {
        if (!clock_id.isValid()) {
            return nullptr;
        }
        if (auto const it = _clocks.find(clock_id); it != _clocks.end()) {
            return it->second;
        }
        return _base != nullptr ? _base->getClock(clock_id) : nullptr;
    }

    [[nodiscard]] EntityRegistry const *
    entityRegistry() const noexcept override {
        return _base != nullptr ? _base->entityRegistry() : nullptr;
    }

private:
    IPayloadProvider const * _base{nullptr};
    std::unordered_map<VersionedEntityId, DataTypeVariant> _versioned_payloads;
    std::unordered_map<EntityId, std::uint32_t> _latest_version_by_id;
    std::unordered_map<EntityId, std::shared_ptr<TimeFrame>> _clocks;
};

#endif// NEURALYZER_DATAMANAGER_IPAYLOAD_PROVIDER_HPP
