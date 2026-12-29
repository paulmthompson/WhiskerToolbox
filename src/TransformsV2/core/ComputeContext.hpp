/**
 * @file ComputeContext.hpp
 * @brief Execution context passed into V2 element and container transforms
 *
 * Supplies optional non-owning execution services—progress reporting, cancellation polling,
 * structured logging, provenance hooks, a derived-property cache, and read-only payload/entity
 * resolvers (`IPayloadProvider` / `EntityRegistry`)—without coupling transform kernels to mutable
 * `DataManager` state. Callers running standalone or unit tests may leave any field unset
 * (`nullptr` / empty callback) and transforms remain cache- and host-oblivious.
 *
 * @note Carries only lightweight callbacks and non-owning pointers; never owns data containers,
 *       clocks, or cache storage.
 */
#ifndef NEURALYZER_V2_COMPUTE_CONTEXT_HPP
#define NEURALYZER_V2_COMPUTE_CONTEXT_HPP

#include "Entity/Lineage/IndexMappings.hpp"

#include <functional>
#include <optional>
#include <string>

class EntityRegistry;
class IPayloadProvider;

namespace Neuralyzer {
class DerivedPropertyCache;
}// namespace Neuralyzer

namespace Neuralyzer::Transforms::V2 {

/**
 * @brief Context for transform execution
 * 
 * Provides additional information and services during transform execution:
 * - Progress reporting
 * - Cancellation checking
 * - Logging
 * - Provenance tracking and exact container-transform mapping emission
 * - Optional derived-property cache
 * - Optional read-only `IPayloadProvider` and `EntityRegistry` resolvers
 */
struct ComputeContext {
    using ProgressCallback = std::function<void(int progress)>;
    using CancellationCheck = std::function<bool()>;
    using Logger = std::function<void(std::string const & message)>;

    ProgressCallback progress;
    CancellationCheck is_cancelled;
    Logger log;

    // Provenance tracking (optional)
    void * provenance_tracker = nullptr;

    /// Optional non-owning output sink populated by container transforms that emit an exact
    /// element/row-level `MappingDescriptor` (for example, `PiecewiseRunMap` separating observed
    /// runs from simulated gap-bridge samples). When left unset by a transform, pipeline execution
    /// falls back to `deriveContainerTransformMapping`.
    std::optional<Neuralyzer::Entity::Lineage::MappingDescriptor> * output_mapping = nullptr;

    /// Optional non-owning derived-property cache for read-only memoization of container properties.
    Neuralyzer::DerivedPropertyCache * property_cache = nullptr;

    /// Optional non-owning read-only payload/clock resolver (`DataManager` or `OverlayPayloadProvider`).
    IPayloadProvider const * payload_provider = nullptr;

    /// Optional non-owning read-only `EntityRegistry` handle (falls back to `payload_provider->entityRegistry()` when unset).
    EntityRegistry const * entity_registry = nullptr;

    // Helper methods
    void reportProgress(int p) const {
        if (progress) { progress(p); }
    }

    bool shouldCancel() const {
        return is_cancelled && is_cancelled();
    }

    void logMessage(std::string const & msg) const {
        if (log) { log(msg); }
    }
};

}// namespace Neuralyzer::Transforms::V2

#endif// NEURALYZER_V2_COMPUTE_CONTEXT_HPP
