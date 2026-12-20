/**
 * @file ContainerRegistration.hpp
 * @brief Internal single-lock container registration handshake types between DataManager,
 *        discrete DataObject batch-binding helpers, and EntityRegistry.
 * @ingroup Entity
 *
 * These types exist solely so `DataManager::writeData()` can probe key/clock residency,
 * register (or promote) a `ContainerEntity`, and allocate contiguous element `EntityId`s
 * (e.g., 200,000 masks) under a **single** `EntityRegistry` mutex lock without exposing
 * `ContainerOrigin` or host-residency rules to individual `DataObject` implementations.
 *
 * Normal consumers of the Entity system (`MLCore`, `TransformsV2`, `EntityGroupManager`,
 * `Lineage`, and UI widgets) do not need this header; include `Entity/EntityTypes.hpp` instead.
 *
 * @see EntityRegistry::tryRegisterFreshContainer
 * @see DataManager::writeData
 */
#ifndef NEURALYZER_ENTITY_CONTAINER_REGISTRATION_HPP
#define NEURALYZER_ENTITY_CONTAINER_REGISTRATION_HPP

#include "Entity/EntityTypes.hpp"

#include <cstdint>
#include <string_view>

/**
 * @brief Outcome of a single-lock fresh container registration probe in `EntityRegistry`.
 *
 * @see EntityRegistry::tryRegisterFreshContainer
 * @see DataManager::writeData
 */
enum class FreshContainerBindStatus : std::uint8_t {
    RegisteredFresh = 0,  ///< Registered new (or promoted detached preview) container in 1 lock
    TimeFrameNotFound = 1,///< Requested `time_key` did not resolve to a live resident `TimeFrameEntity`
    KeyAlreadyExists = 2  ///< Requested `data_key` already maps to a live resident `ContainerEntity`
};

/**
 * @brief Result returned by `EntityRegistry::tryRegisterFreshContainer()`.
 *
 * @see EntityRegistry::tryRegisterFreshContainer
 */
struct FreshContainerBindResult {
    FreshContainerBindStatus status{FreshContainerBindStatus::TimeFrameNotFound};
    EntityId clock_id{0};
    EntityId container_id{0};
    std::uint32_t synced_version{0};
};

/**
 * @brief Opaque host registration descriptor forwarded from `DataManager::writeData()` through
 *        discrete `DataObject::tryBindFreshContainer()` into `EntityRegistry::tryRegisterFreshContainer()`.
 *
 * Lifecycle responsibility: Populated by the host (`DataManager`), which owns key/clock residency
 * callbacks and `ContainerOrigin`. `DataObject` implementations forward this struct opaquely
 * without inspecting `origin` or residency callbacks.
 *
 * @see DataManager::writeData
 * @see EntityRegistry::tryRegisterFreshContainer
 */
struct FreshContainerBindRequest {
    std::string_view data_key{};
    std::string_view time_key{};
    ContainerOrigin origin{ContainerOrigin::ManualInMemory};
    bool (*is_clock_resident)(void const *, EntityId) noexcept {nullptr};
    bool (*is_container_resident)(void const *, EntityId) noexcept {nullptr};
    void const * host_ctx{nullptr};
};

#endif// NEURALYZER_ENTITY_CONTAINER_REGISTRATION_HPP
