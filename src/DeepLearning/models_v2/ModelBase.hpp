/**
 * @file ModelBase.hpp
 * @brief Abstract base class for v2 deep-learning model wrappers.
 */

#ifndef NEURALYZER_MODEL_BASE_HPP
#define NEURALYZER_MODEL_BASE_HPP

#include "TensorSlotDescriptor.hpp"

#include <ATen/core/Tensor.h>// at::Tensor

#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

namespace dl {

/**
 * @brief Abstract base class for all v2 deep-learning model wrappers.
 *
 * A ModelBase subclass declares its expected input and output tensor slots
 * via `inputSlots()` and `outputSlots()`. The caller allocates and fills
 * input tensors (using ChannelEncoders), invokes `forward()`, and decodes
 * the output tensors (using ChannelDecoders).
 *
 * Tensors always have a leading batch dimension. The model advertises
 * `preferredBatchSize()` and `maxBatchSize()` so the UI can choose how
 * many frames to process per call.
 */
class ModelBase {
public:
    virtual ~ModelBase() = default;

    /**
     * @brief Unique string identifier for this model class (e.g. "neurosam").
     */
    [[nodiscard]] virtual std::string modelId() const = 0;

    /**
     * @brief Human-readable display name (e.g. "NeuroSAM").
     */
    [[nodiscard]] virtual std::string displayName() const = 0;

    /**
     * @brief Description for UI tooltip.
     */
    [[nodiscard]] virtual std::string description() const = 0;

    /**
     * @brief Input slot descriptors (ordered).
     *
     * Each describes one named tensor the model expects.
     * Does not include the batch dimension.
     */
    [[nodiscard]] virtual std::vector<TensorSlotDescriptor> inputSlots() const = 0;

    /**
     * @brief Output slot descriptors (ordered).
     *
     * Each describes one named tensor the model produces.
     * Does not include the batch dimension.
     */
    [[nodiscard]] virtual std::vector<TensorSlotDescriptor> outputSlots() const = 0;

    /**
     * @brief Load weights from a file (e.g. a `.pte` ExecuTorch program or a TorchScript model).
     */
    virtual void loadWeights(std::filesystem::path const & path) = 0;

    /**
     * @brief Whether weights are loaded and model is ready for inference.
     */
    [[nodiscard]] virtual bool isReady() const = 0;

    /**
     * @brief Preferred batch size.
     *
     * 0 = model decides; 1 = single-frame (e.g. NeuroSAM with output→input
     * feedback); N = process N frames at once. UI uses this as the default
     * for the "Batch Size" spinbox.
     */
    [[nodiscard]] virtual int preferredBatchSize() const { return 0; }

    /**
     * @brief Maximum batch size the model supports.
     *
     * 0 = unlimited.
     */
    [[nodiscard]] virtual int maxBatchSize() const { return 0; }

    /**
     * @brief Batch mode describing the model's batch-size constraints.
     *
     * The default returns `DynamicBatch{1, 0}` (any batch size).
     * Override in subclasses to report `FixedBatch`, `RecurrentOnlyBatch`,
     * or a `DynamicBatch` with specific limits.
     *
     * The widget uses this to configure the batch-size spinbox and to
     * auto-select the correct weights variant for multi-variant models.
     */
    [[nodiscard]] virtual BatchMode batchMode() const {
        return DynamicBatch{1, maxBatchSize()};
    }

    /**
     * @brief Recommended post-encoder module key for the UI (e.g. "global_avg_pool").
     *
     * Empty string means no post-encoder module is recommended.
     * The UI pre-selects this but the user can override it.
     */
    [[nodiscard]] virtual std::string recommendedPostEncoderModule() const {
        return {};
    }

    /**
     * @brief Whether non-sequence static input slots prefer batch-size-1 tensors
     *        even when dynamic inputs use @c batch_size > 1.
     *
     * Models whose compiled decoder broadcasts `[1, ...]` static memory representations
     * across `[B, ...]` dynamic query batches (such as 3-stage NeuroSAM exports) override
     * this to return @c true so callers can forward `[1, C, H, W]` `DataBank` tensors
     * zero-copy without replicating `[B, C, H, W]` buffers every batch.
     */
    [[nodiscard]] virtual bool prefersBatchOneStaticInputs() const {
        return false;
    }

    /**
     * @brief Clear all internal model-owned caches (e.g. cached memory and query embeddings).
     */
    virtual void clearCaches() {}

    /**
     * @brief Clear transient query-batch caches while retaining session-persistent memory caches.
     */
    virtual void clearQueryCache() {}

    /**
     * @brief Run inference.
     *
     * @param inputs Map of slot_name → Tensor, each with a leading batch dimension.
     * @return Map of slot_name → Tensor for each output slot.
     *
     * Tensors have a leading batch dimension whose size is controlled by
     * the caller (and bounded by `maxBatchSize()`).
     */
    virtual std::unordered_map<std::string, at::Tensor>
    forward(std::unordered_map<std::string, at::Tensor> const & inputs) = 0;
};

}// namespace dl

#endif// NEURALYZER_MODEL_BASE_HPP
