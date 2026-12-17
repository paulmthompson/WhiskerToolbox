/**
 * @file ContainerIdentity.hpp
 * @brief Header-light intrinsic container/clock identity, revision counter, and provenance head
 *        embedded in every DataObject and TimeFrame.
 * @ingroup Entity
 */
#ifndef NEURALYZER_ENTITY_CONTAINER_IDENTITY_HPP
#define NEURALYZER_ENTITY_CONTAINER_IDENTITY_HPP

#include "Entity/EntityId.hpp"

#include <cstdint>
#include <memory>
#include <utility>

class EntityRegistry;

/**
 * @brief Intrinsic container or clock identity embedded in every `DataObject` and `TimeFrame`.
 *
 * Design contracts:
 * - **Zero-registry default construction:** Default-constructed, temporary, Copy-on-Write view,
 *   and `ShadowReplay` instances remain unbound (`container_id == EntityId{0}`, `registry`
 *   expired, `edit_version == 1`), incurring zero heap allocations and zero `EntityRegistry`
 *   mutex acquisitions.
 * - **Copy non-aliasing:** Copy construction and copy assignment intentionally reset identity
 *   to a fresh unbound state (`container_id = EntityId{0}`, `edit_version = 1`) so copying a
 *   `DataObject` or `TimeFrame` never shallow-copies or aliases another container's `EntityId`.
 * - **Safe RAII teardown:** When `owns_detached_preview_slot == true`, destruction or assignment
 *   safely locks the weak `EntityRegistry` handle and recycles/tombstones the unbound preview
 *   slot if it was never promoted to a named key via `EntityRegistry::renameContainer()`.
 */
struct ContainerIdentity {
    using SyncVersionFn = void (*)(ContainerIdentity const &) noexcept;
    using ReleasePreviewFn = void (*)(ContainerIdentity &) noexcept;

    std::weak_ptr<EntityRegistry> registry{};
    std::weak_ptr<EntityRegistry *> stack_registry_token{};
    EntityId container_id{0};
    std::uint32_t edit_version{1};
    std::uint32_t head_op_id{0};
    std::uint64_t merkle_hash{0};
    SyncVersionFn sync_version_fn{nullptr};
    ReleasePreviewFn release_preview_fn{nullptr};
    bool owns_detached_preview_slot{false};

    constexpr ContainerIdentity() noexcept = default;

    ~ContainerIdentity() noexcept {
        releaseOwnedPreviewIfNeeded();
    }

    /**
     * @brief Copy construction never aliases `container_id` or detached-preview ownership.
     */
    ContainerIdentity(ContainerIdentity const & /*other*/) noexcept {}

    /**
     * @brief Copy assignment releases any owned preview slot and resets to unbound `version = 1`.
     */
    ContainerIdentity & operator=(ContainerIdentity const & other) noexcept {
        if (this != &other) {
            releaseOwnedPreviewIfNeeded();
            resetToUnbound();
        }
        return *this;
    }

    /**
     * @brief Move construction transfers identity and resets the moved-from source to unbound.
     */
    ContainerIdentity(ContainerIdentity && other) noexcept
        : registry(std::move(other.registry)),
          stack_registry_token(std::move(other.stack_registry_token)),
          container_id(other.container_id),
          edit_version(other.edit_version),
          head_op_id(other.head_op_id),
          merkle_hash(other.merkle_hash),
          sync_version_fn(other.sync_version_fn),
          release_preview_fn(other.release_preview_fn),
          owns_detached_preview_slot(other.owns_detached_preview_slot) {
        other.clearWithoutRelease();
    }

    /**
     * @brief Move assignment releases any existing owned preview slot, transfers @p other,
     *        and resets @p other to unbound.
     */
    ContainerIdentity & operator=(ContainerIdentity && other) noexcept {
        if (this != &other) {
            releaseOwnedPreviewIfNeeded();
            registry = std::move(other.registry);
            stack_registry_token = std::move(other.stack_registry_token);
            container_id = other.container_id;
            edit_version = other.edit_version;
            head_op_id = other.head_op_id;
            merkle_hash = other.merkle_hash;
            sync_version_fn = other.sync_version_fn;
            release_preview_fn = other.release_preview_fn;
            owns_detached_preview_slot = other.owns_detached_preview_slot;
            other.clearWithoutRelease();
        }
        return *this;
    }

    /**
     * @brief Return true if this object is bound to a non-zero `ContainerEntity` or `TimeFrameEntity`.
     */
    [[nodiscard]] constexpr bool isBound() const noexcept {
        return container_id.isValid();
    }

    /**
     * @brief Increment `edit_version` by 1 and synchronize with `EntityRegistry` when bound.
     */
    void bumpVersion() noexcept {
        ++edit_version;
        syncVersionToRegistry();
    }

    /**
     * @brief Push the current `edit_version` to `EntityRegistry` when bound (no-op when unbound).
     */
    void syncVersionToRegistry() const noexcept {
        if (container_id.isValid() && sync_version_fn != nullptr) {
            sync_version_fn(*this);
        }
    }

    /**
     * @brief Unbind from `EntityRegistry` while preserving the current local `edit_version`
     *        (e.g., when a Copy-on-Write view detaches into an independent local copy).
     */
    void unbindPreservingVersion() noexcept {
        releaseOwnedPreviewIfNeeded();
        registry.reset();
        stack_registry_token.reset();
        container_id = EntityId{0};
        head_op_id = 0U;
        merkle_hash = 0ULL;
        sync_version_fn = nullptr;
        release_preview_fn = nullptr;
        owns_detached_preview_slot = false;
    }

    /**
     * @brief Reset completely to fresh unbound defaults (`container_id = 0`, `edit_version = 1`).
     */
    void resetToUnbound() noexcept {
        unbindPreservingVersion();
        edit_version = 1U;
    }

private:
    void releaseOwnedPreviewIfNeeded() noexcept {
        if (owns_detached_preview_slot && release_preview_fn != nullptr) {
            release_preview_fn(*this);
        }
        owns_detached_preview_slot = false;
    }

    void clearWithoutRelease() noexcept {
        registry.reset();
        stack_registry_token.reset();
        container_id = EntityId{0};
        edit_version = 1U;
        head_op_id = 0U;
        merkle_hash = 0ULL;
        sync_version_fn = nullptr;
        release_preview_fn = nullptr;
        owns_detached_preview_slot = false;
    }
};

#endif// NEURALYZER_ENTITY_CONTAINER_IDENTITY_HPP
