/**
 * @file InvalidationWiringFn.hpp
 * @brief Callback and move/destruction-safe relay for lazy TensorData column invalidation.
 */
#ifndef NEURALYZER_TENSORS_INVALIDATION_WIRING_FN_HPP
#define NEURALYZER_TENSORS_INVALIDATION_WIRING_FN_HPP

#include <cstddef>
#include <functional>
#include <vector>

class LazyColumnTensorStorage;
class TensorData;

/**
 * @brief Move- and destruction-safe observer relay owned by a lazy `TensorData`.
 *
 * `TensorData::createFromLazyColumns()` returns a `TensorData` by value, which callers
 * routinely move into `std::optional<TensorData>` or `std::make_shared<TensorData>(std::move(t))`.
 * Capturing raw stack references (`LazyColumnTensorStorage &`, `TensorData &`) inside
 * long-lived upstream `ObserverData` callbacks would dangle on move or destruction.
 *
 * Instead, upstream callbacks capture `std::weak_ptr<LazyInvalidationRelay>`:
 * - `TensorData`'s move constructor/assignment calls `rebindOwner()` so notifications always
 *   reach the current live `TensorData` address.
 * - `~TensorData()` (or overwriting `_storage`) calls `detachAndCleanup()`, unregistering
 *   upstream observer callbacks safely without dangling even if either side dies first.
 */
class LazyInvalidationRelay {
public:
    LazyInvalidationRelay(LazyColumnTensorStorage * storage, TensorData * owner) noexcept
        : _storage(storage),
          _owner(owner) {}

    ~LazyInvalidationRelay() noexcept { detachAndCleanup(); }

    LazyInvalidationRelay(LazyInvalidationRelay const &) = delete;
    LazyInvalidationRelay & operator=(LazyInvalidationRelay const &) = delete;
    LazyInvalidationRelay(LazyInvalidationRelay &&) = delete;
    LazyInvalidationRelay & operator=(LazyInvalidationRelay &&) = delete;

    /**
     * @brief Update the live storage and owning `TensorData` pointers after a move.
     */
    void rebindOwner(LazyColumnTensorStorage * storage, TensorData * owner) noexcept {
        _storage = storage;
        _owner = owner;
    }

    /**
     * @brief Register an RAII cleanup hook (e.g., `ObserverData::removeObserver`) run on teardown.
     */
    void addCleanup(std::function<void()> cleanup) {
        if (cleanup) {
            _cleanups.push_back(std::move(cleanup));
        }
    }

    /**
     * @brief Invalidate column @p col on the live lazy storage and notify the owning `TensorData`.
     */
    void triggerColumnInvalidation(std::size_t col) const;

    /**
     * @brief Detach from the owning `TensorData` and run all registered cleanup callbacks once.
     */
    void detachAndCleanup() noexcept {
        _storage = nullptr;
        _owner = nullptr;
        auto cleanups = std::move(_cleanups);
        _cleanups.clear();
        for (auto & fn: cleanups) {
            if (fn) {
                fn();
            }
        }
    }

private:
    LazyColumnTensorStorage * _storage{nullptr};
    TensorData * _owner{nullptr};
    std::vector<std::function<void()>> _cleanups{};
};

/**
 * @brief Callback that wires observer invalidation after lazy tensor construction.
 *
 * Receives the lazy storage (for `invalidateColumn`) and the `TensorData`
 * (call `tensor.ensureLazyInvalidationRelay()` when registering external observer callbacks
 * so wiring survives `TensorData` moves and unregisters on `~TensorData()`).
 * Called once at the end of `TensorData::createFromLazyColumns()`.
 */
using InvalidationWiringFn = std::function<void(LazyColumnTensorStorage &, TensorData &)>;

#endif// NEURALYZER_TENSORS_INVALIDATION_WIRING_FN_HPP