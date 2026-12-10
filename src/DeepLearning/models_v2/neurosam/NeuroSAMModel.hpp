/**
 * @file NeuroSAMModel.hpp
 * @brief ModelBase wrapper for the NeuroSAM segment-anything-style model.
 */

#ifndef NEURALYZER_NEUROSAM_MODEL_HPP
#define NEURALYZER_NEUROSAM_MODEL_HPP

#include "models_v2/ModelBase.hpp"
#include "models_v2/ModelExecution.hpp"

#include <cstddef>
#include <filesystem>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace dl {

/**
 * @brief Concrete ModelBase subclass wrapping the NeuroSAM segmentation model.
 *
 * Supports two weight package formats:
 * 1. **3-stage multi-entry exports (`neurosam_export_schema = "1"`):**
 *    Bundles `"encode_image"`, `"encode_memory"`, and `"decode"` submodels with
 *    embedded runtime contract metadata (`input_h`, `input_w`, `max_batch_dim`,
 *    active skip connections, and object pointer flags). When
 *    `cacheMemoryEmbeddings()` is enabled, reference memory frame features
 *    (Tier-1 LRU, capacity 16), fused memory frame+mask embeddings (Tier-2 LRU,
 *    capacity 64), and active `N`-frame query encodings (`QueryBatchCache`) are
 *    cached on the active device.
 * 2. **Legacy single-entry monolithic exports:**
 *    Falls back automatically to executing `(encoder_image, memory_images,
 *    memory_masks) -> probability_map` in a single forward call.
 *
 * Default input slots (dynamically updated from package metadata on 3-stage loads):
 *   - `"encoder_image"`  : `[3, 256, 256]` (`uint8`)   — current video frame (RGB)
 *   - `"memory_images"`  : `[3, 256, 256]` (`uint8`)   — reference memory frame (static)
 *   - `"memory_masks"`   : `[1, 256, 256]` (`float32`) — reference memory ROI mask (static)
 *
 * Output slots:
 *   - `"probability_map"`: `[1, 256, 256]` (`float32`) — predicted probability map
 */
class NeuroSAMModel : public ModelBase {
public:
    NeuroSAMModel();
    ~NeuroSAMModel() override;

    // Non-copyable, movable
    NeuroSAMModel(NeuroSAMModel const &) = delete;
    NeuroSAMModel & operator=(NeuroSAMModel const &) = delete;
    NeuroSAMModel(NeuroSAMModel &&) noexcept;
    NeuroSAMModel & operator=(NeuroSAMModel &&) noexcept;

    [[nodiscard]] std::string modelId() const override;
    [[nodiscard]] std::string displayName() const override;
    [[nodiscard]] std::string description() const override;

    [[nodiscard]] std::vector<TensorSlotDescriptor> inputSlots() const override;
    [[nodiscard]] std::vector<TensorSlotDescriptor> outputSlots() const override;

    void loadWeights(std::filesystem::path const & path) override;
    [[nodiscard]] bool isReady() const override;

    [[nodiscard]] int preferredBatchSize() const override;
    [[nodiscard]] int maxBatchSize() const override;
    [[nodiscard]] dl::BatchMode batchMode() const override;
    [[nodiscard]] bool prefersBatchOneStaticInputs() const override;

    void clearCaches() override;
    void clearQueryCache() override;
    void clearMemoryCache();

    /**
     * @brief Enable or disable caching of encoded memory frame/mask and query embeddings.
     *
     * Disabling caching immediately releases any cached device tensors.
     */
    void setCacheMemoryEmbeddings(bool enabled);

    /**
     * @brief Whether memory and query embedding caching is enabled in configuration.
     */
    [[nodiscard]] bool cacheMemoryEmbeddings() const noexcept;

    /**
     * @brief Whether the currently loaded weights use the 3-stage split export contract.
     */
    [[nodiscard]] bool isSplitExport() const noexcept;

    /**
     * @brief Number of entries currently resident in the Tier-1 memory image feature cache.
     */
    [[nodiscard]] std::size_t cachedMemoryImageCount() const noexcept;

    /**
     * @brief Number of entries currently resident in the Tier-2 fused memory pair cache.
     */
    [[nodiscard]] std::size_t cachedMemoryPairCount() const noexcept;

    /**
     * @brief Whether an active N-frame query encoding is currently cached.
     */
    [[nodiscard]] bool hasCachedQueryBatch() const noexcept;

    std::unordered_map<std::string, at::Tensor>
    forward(std::unordered_map<std::string, at::Tensor> const & inputs) override;

    /** Default spatial resolution expected by the model before metadata-driven weights load. */
    static constexpr int kModelSize = 256;

    /** Default number of input channels for image inputs (RGB). */
    static constexpr int kImageChannels = 3;

    /** Default number of channels for mask inputs. */
    static constexpr int kMaskChannels = 1;

    /** Number of channels for the output probability map. */
    static constexpr int kOutputChannels = 1;

    /** Maximum number of distinct reference memory frames cached in Tier-1 LRU. */
    static constexpr std::size_t kMaxCachedMemoryImages = 16;

    /** Maximum number of distinct (memory_image, memory_mask) pairs cached in Tier-2 LRU. */
    static constexpr std::size_t kMaxCachedMemoryPairs = 64;

    // Slot name constants
    static constexpr char const * kEncoderImageSlot = "encoder_image";
    static constexpr char const * kMemoryImagesSlot = "memory_images";
    static constexpr char const * kMemoryMasksSlot = "memory_masks";
    static constexpr char const * kProbabilityMapSlot = "probability_map";

    // 3-stage submodel entry name constants
    static constexpr char const * kEncodeImageEntry = "encode_image";
    static constexpr char const * kEncodeMemoryEntry = "encode_memory";
    static constexpr char const * kDecodeEntry = "decode";

private:
    struct SplitExportContract {
        int input_h = kModelSize;
        int input_w = kModelSize;
        int feature_h = kModelSize / 16;
        int feature_w = kModelSize / 16;
        int embed_dim = 256;
        int max_batch_dim = 0;
        int input_channels = kImageChannels;
        int mask_channels = kMaskChannels;
        bool use_s1_skip = false;
        bool use_s0_skip = false;
        bool use_image_skip = false;
        bool use_object_pointers = false;
    };

    struct CacheStore;

    [[nodiscard]] static SplitExportContract
    parseSplitExportContract(std::unordered_map<std::string, std::string> const & meta);

    [[nodiscard]] std::unordered_map<std::string, at::Tensor>
    forwardMonolithic(std::unordered_map<std::string, at::Tensor> const & inputs);

    [[nodiscard]] std::unordered_map<std::string, at::Tensor>
    forwardSplit(std::unordered_map<std::string, at::Tensor> const & inputs);

    ModelExecution _execution;
    std::vector<std::string> _input_order;
    bool _cache_memory_embeddings = false;
    bool _is_split_export = false;
    SplitExportContract _contract;
    std::unique_ptr<CacheStore> _caches;
};

}// namespace dl

#endif// NEURALYZER_NEUROSAM_MODEL_HPP
