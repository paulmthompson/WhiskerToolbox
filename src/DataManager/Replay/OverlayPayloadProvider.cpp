/**
 * @file OverlayPayloadProvider.cpp
 * @brief Out-of-line implementation of `OverlayPayloadProvider` counterfactual/historical payload and clock lookup
 */
#include "DataManager/Replay/OverlayPayloadProvider.hpp"

#include "TimeFrame/TimeFrame.hpp"

#include <utility>

OverlayPayloadProvider::OverlayPayloadProvider(IPayloadProvider const * const base) noexcept
    : _base(base) {}

OverlayPayloadProvider::~OverlayPayloadProvider() = default;

void OverlayPayloadProvider::putPayload(VersionedEntityId const id, DataTypeVariant payload) {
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

void OverlayPayloadProvider::putClock(EntityId const clock_id, std::shared_ptr<TimeFrame> clock) {
    if (!clock_id.isValid()) {
        return;
    }
    _clocks[clock_id] = std::move(clock);
}

void OverlayPayloadProvider::clear() noexcept {
    _versioned_payloads.clear();
    _latest_version_by_id.clear();
    _clocks.clear();
}

std::optional<DataTypeVariant> OverlayPayloadProvider::getPayload(VersionedEntityId const id) const {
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

std::shared_ptr<TimeFrame> OverlayPayloadProvider::getClock(EntityId const clock_id) const {
    if (!clock_id.isValid()) {
        return nullptr;
    }
    if (auto const it = _clocks.find(clock_id); it != _clocks.end()) {
        return it->second;
    }
    return _base != nullptr ? _base->getClock(clock_id) : nullptr;
}

EntityRegistry const * OverlayPayloadProvider::entityRegistry() const noexcept {
    return _base != nullptr ? _base->entityRegistry() : nullptr;
}

EntityRegistry * OverlayPayloadProvider::mutableEntityRegistry() const noexcept {
    return _base != nullptr ? _base->mutableEntityRegistry() : nullptr;
}
