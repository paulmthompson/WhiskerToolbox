/**
 * @file OverlayPayloadProvider.hpp
 * @brief Thread-local counterfactual and historical payload/clock overlay over a read-only base provider
 *
 * Layers ephemeral `VersionedEntityId` container revisions and `TimeFrame` clock overrides on top
 * of an optional read-only base `IPayloadProvider` (typically `DataManager`) with zero workspace
 * clones, zero observer side effects, and zero `EntityRegistry` mutations. Supports storing
 * multiple historical or perturbed revisions of the same `ContainerEntity` simultaneously while
 * falling back to the base provider for unperturbed upstream inputs and clocks.
 *
 * @note Detached read/write overlay frame for replay and counterfactual evaluation; does not
 *       allocate `EntityId`s, commit `OpNode`s, or notify workspace observers.
 */
#ifndef NEURALYZER_DATAMANAGER_REPLAY_OVERLAY_PAYLOAD_PROVIDER_HPP
#define NEURALYZER_DATAMANAGER_REPLAY_OVERLAY_PAYLOAD_PROVIDER_HPP

#include "DataManager/DataManagerTypes.hpp"
#include "DataManager/detail/IPayloadProvider.hpp"
#include "Entity/EntityTypes.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <unordered_map>

class EntityRegistry;
class TimeFrame;

/**
 * @brief Lightweight thread-local overlay `IPayloadProvider` storing counterfactual or historical
 *        container and clock revisions over an optional read-only base provider.
 */
class OverlayPayloadProvider final : public IPayloadProvider {
public:
    explicit OverlayPayloadProvider(IPayloadProvider const * base = nullptr) noexcept;
    ~OverlayPayloadProvider() override;

    OverlayPayloadProvider(OverlayPayloadProvider const &) = default;
    OverlayPayloadProvider & operator=(OverlayPayloadProvider const &) = default;
    OverlayPayloadProvider(OverlayPayloadProvider &&) noexcept = default;
    OverlayPayloadProvider & operator=(OverlayPayloadProvider &&) noexcept = default;

    /**
     * @brief Insert or replace an overlay payload for @p id (`id.version == 0` defaults to `1`).
     */
    void putPayload(VersionedEntityId id, DataTypeVariant payload);

    /**
     * @brief Insert or replace an overlay `TimeFrame` clock for @p clock_id.
     */
    void putClock(EntityId clock_id, std::shared_ptr<TimeFrame> clock);

    /**
     * @brief Clear all locally stored container payloads and `TimeFrame` clock overrides.
     */
    void clear() noexcept;

    [[nodiscard]] std::optional<DataTypeVariant>
    getPayload(VersionedEntityId id) const override;

    using IPayloadProvider::getClock;

    [[nodiscard]] std::shared_ptr<TimeFrame>
    getClock(EntityId clock_id) const override;

    [[nodiscard]] EntityRegistry const *
    entityRegistry() const noexcept override;

    [[nodiscard]] EntityRegistry *
    mutableEntityRegistry() const noexcept override;

private:
    IPayloadProvider const * _base{nullptr};
    std::unordered_map<VersionedEntityId, DataTypeVariant> _versioned_payloads;
    std::unordered_map<EntityId, std::uint32_t> _latest_version_by_id;
    std::unordered_map<EntityId, std::shared_ptr<TimeFrame>> _clocks;
};

#endif// NEURALYZER_DATAMANAGER_REPLAY_OVERLAY_PAYLOAD_PROVIDER_HPP
