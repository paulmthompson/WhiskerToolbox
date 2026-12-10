/**
 * @file NeuroSAMModel.cpp
 * @brief Implementation of the NeuroSAM model wrapper with 3-stage caching support.
 */

#include "NeuroSAMModel.hpp"

#include "NeuroSAMConfiguration.hpp"
#include "NeuroSAMParamSchemas.hpp"
#include "device/DeviceManager.hpp"
#include "registry/ModelRegistry.hpp"
#include "registry/RegisterModelConfiguration.hpp"

#include <ATen/Functions.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace dl {

namespace {

[[nodiscard]] uint64_t hashBytes(void const * data, std::size_t nbytes) noexcept {
    constexpr uint64_t kFnvOffset = 14695981039346656037ULL;
    constexpr uint64_t kFnvPrime = 1099511628211ULL;

    uint64_t hash = kFnvOffset;
    if (data == nullptr || nbytes == 0) {
        return hash;
    }

    auto const * bytes = static_cast<std::uint8_t const *>(data);
    std::size_t idx = 0;
    while (idx + sizeof(uint64_t) <= nbytes) {
        uint64_t word = 0;
        std::memcpy(&word, bytes + idx, sizeof(uint64_t));
        hash ^= word;
        hash *= kFnvPrime;
        idx += sizeof(uint64_t);
    }
    for (; idx < nbytes; ++idx) {
        hash ^= static_cast<uint64_t>(bytes[idx]);
        hash *= kFnvPrime;
    }
    return hash;
}

struct CpuTensorDigest {
    at::Tensor cpu_contiguous;
    uint64_t content_hash = 0;
};

[[nodiscard]] CpuTensorDigest makeCpuDigest(at::Tensor const & t) {
    at::Tensor cpu_contig =
            (t.device().is_cpu() && t.is_contiguous()) ? t : t.to(at::kCPU).contiguous();
    uint64_t const h = hashBytes(cpu_contig.data_ptr(), cpu_contig.nbytes());
    return CpuTensorDigest{
            .cpu_contiguous = std::move(cpu_contig),
            .content_hash = h};
}

/**
 * @brief Tracks both O(1) storage identity and an immutable CPU byte snapshot.
 *
 * Holding `tracked_storage` prevents ABA heap-address recycling while the entry
 * lives in cache. Verifying bytes against `cpu_snapshot` detects raw `data_ptr()`
 * in-place mutations and supports content-based hits when callers allocate a
 * fresh tensor containing identical reference data.
 */
struct TensorKeyRecord {
    c10::Storage tracked_storage;
    int64_t storage_offset = 0;
    int64_t version = 0;
    at::ScalarType dtype = at::ScalarType::Undefined;
    std::vector<int64_t> sizes;
    std::vector<int64_t> strides;
    at::Tensor cpu_snapshot;
    uint64_t content_hash = 0;
};

[[nodiscard]] TensorKeyRecord makeKeyRecord(at::Tensor const & t) {
    at::Tensor snapshot = t.to(at::kCPU).contiguous().clone();
    uint64_t const h = hashBytes(snapshot.data_ptr(), snapshot.nbytes());
    return TensorKeyRecord{
            .tracked_storage = t.storage(),
            .storage_offset = t.storage_offset(),
            .version = static_cast<uint32_t>(t._version()),
            .dtype = t.scalar_type(),
            .sizes = std::vector<int64_t>(t.sizes().begin(), t.sizes().end()),
            .strides = std::vector<int64_t>(t.strides().begin(), t.strides().end()),
            .cpu_snapshot = std::move(snapshot),
            .content_hash = h};
}

[[nodiscard]] bool sameStorageSlot(TensorKeyRecord const & rec,
                                   at::Tensor const & candidate) noexcept {
    if (!candidate.defined() ||
        candidate.scalar_type() != rec.dtype ||
        candidate.sizes() != at::IntArrayRef(rec.sizes) ||
        candidate.strides() != at::IntArrayRef(rec.strides) ||
        candidate.storage_offset() != rec.storage_offset) {
        return false;
    }
    return candidate.storage().unsafeGetStorageImpl() ==
           rec.tracked_storage.unsafeGetStorageImpl();
}

enum class FastMatchResult {
    Hit,
    MutatedInPlace,
    DifferentStorage
};

[[nodiscard]] FastMatchResult checkFastMatch(TensorKeyRecord const & rec,
                                             at::Tensor const & candidate) {
    if (!sameStorageSlot(rec, candidate)) {
        return FastMatchResult::DifferentStorage;
    }
    if (candidate._version() != rec.version) {
        return FastMatchResult::MutatedInPlace;
    }
    if (candidate.device().is_cpu() && candidate.is_contiguous()) {
        std::size_t const nbytes = rec.cpu_snapshot.nbytes();
        if (nbytes > 0 &&
            std::memcmp(candidate.data_ptr(), rec.cpu_snapshot.data_ptr(), nbytes) != 0) {
            return FastMatchResult::MutatedInPlace;
        }
    }
    return FastMatchResult::Hit;
}

[[nodiscard]] bool matchesDigestContent(TensorKeyRecord & rec,
                                        at::Tensor const & candidate,
                                        CpuTensorDigest const & digest) {
    if (!candidate.defined() ||
        candidate.scalar_type() != rec.dtype ||
        candidate.sizes() != at::IntArrayRef(rec.sizes) ||
        digest.content_hash != rec.content_hash) {
        return false;
    }
    std::size_t const nbytes = rec.cpu_snapshot.nbytes();
    if (digest.cpu_contiguous.nbytes() != nbytes) {
        return false;
    }
    if (nbytes > 0 &&
        std::memcmp(digest.cpu_contiguous.data_ptr(),
                    rec.cpu_snapshot.data_ptr(),
                    nbytes) != 0) {
        return false;
    }
    // Refresh storage handle so repeated passes with this tensor hit the O(1) path.
    rec.tracked_storage = candidate.storage();
    rec.storage_offset = candidate.storage_offset();
    rec.version = candidate._version();
    rec.strides.assign(candidate.strides().begin(), candidate.strides().end());
    return true;
}

struct MemoryImageCacheEntry {
    TensorKeyRecord image_key;
    at::Tensor mem_s2;
};

struct MemoryPairCacheEntry {
    TensorKeyRecord image_key;
    TensorKeyRecord mask_key;
    at::Tensor memory_features;
    std::optional<at::Tensor> object_pointers;
};

struct QueryBatchCacheEntry {
    TensorKeyRecord query_key;
    at::Tensor q_s0;
    at::Tensor q_s1;
    at::Tensor q_s2;
    at::Tensor query_img_dev;
};

[[nodiscard]] int parsePositiveIntField(
        std::unordered_map<std::string, std::string> const & meta,
        std::string const & key) {
    auto const it = meta.find(key);
    if (it == meta.end() || it->second.empty()) {
        throw std::runtime_error(
                "NeuroSAMModel::loadWeights(): missing required metadata key '" +
                key + "'");
    }
    std::size_t pos = 0;
    int value = 0;
    try {
        value = std::stoi(it->second, &pos);
    } catch (std::exception const &) {
        throw std::runtime_error(
                "NeuroSAMModel::loadWeights(): invalid integer metadata '" +
                key + "' = '" + it->second + "'");
    }
    if (pos != it->second.size() || value <= 0) {
        throw std::runtime_error(
                "NeuroSAMModel::loadWeights(): metadata '" + key +
                "' must be a positive integer, got '" + it->second + "'");
    }
    return value;
}

[[nodiscard]] bool parseBoolField(
        std::unordered_map<std::string, std::string> const & meta,
        std::string const & key) {
    auto const it = meta.find(key);
    if (it == meta.end() || it->second.empty()) {
        throw std::runtime_error(
                "NeuroSAMModel::loadWeights(): missing required metadata key '" +
                key + "'");
    }
    std::string lower = it->second;
    std::ranges::transform(lower, lower.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    if (lower == "1" || lower == "true") {
        return true;
    }
    if (lower == "0" || lower == "false") {
        return false;
    }
    throw std::runtime_error(
            "NeuroSAMModel::loadWeights(): invalid boolean metadata '" +
            key + "' = '" + it->second + "' (expected '0' or '1')");
}

[[nodiscard]] std::string expectedDecodeInputsCsv(
        bool use_s1_skip,
        bool use_s0_skip,
        bool use_image_skip,
        bool use_object_pointers) {
    std::ostringstream oss;
    oss << "query_s2";
    if (use_s1_skip) {
        oss << ",query_s1";
    }
    if (use_s0_skip) {
        oss << ",query_s0";
    }
    if (use_image_skip) {
        oss << ",query_image";
    }
    oss << ",memory_features";
    if (use_object_pointers) {
        oss << ",object_pointers";
    }
    return oss.str();
}

void validateTensor4D(at::Tensor const & t,
                      char const * slot_name,
                      int expected_channels,
                      int expected_h,
                      int expected_w) {
    if (!t.defined() || t.dim() != 4) {
        throw std::runtime_error(
                std::string("NeuroSAMModel::forward(): input '") + slot_name +
                "' must be a defined 4D tensor [B, C, H, W]");
    }
    if (t.size(0) < 1) {
        throw std::runtime_error(
                std::string("NeuroSAMModel::forward(): input '") + slot_name +
                "' must have batch size >= 1");
    }
    if (t.size(1) != expected_channels ||
        t.size(2) != expected_h ||
        t.size(3) != expected_w) {
        std::ostringstream oss;
        oss << "NeuroSAMModel::forward(): input '" << slot_name
            << "' shape mismatch: got [" << t.size(0) << ", " << t.size(1)
            << ", " << t.size(2) << ", " << t.size(3) << "], expected [B, "
            << expected_channels << ", " << expected_h << ", " << expected_w << "]";
        throw std::runtime_error(oss.str());
    }
}

}// namespace

struct NeuroSAMModel::CacheStore {
    std::optional<c10::Device> cache_device;
    std::vector<MemoryImageCacheEntry> image_lru;
    std::vector<MemoryPairCacheEntry> pair_lru;
    std::optional<QueryBatchCacheEntry> query_batch;

    void clearAll() {
        cache_device.reset();
        image_lru.clear();
        pair_lru.clear();
        query_batch.reset();
    }

    void clearMemory() {
        image_lru.clear();
        pair_lru.clear();
    }

    void clearQuery() {
        query_batch.reset();
    }

    void ensureDevice(c10::Device const & active_device) {
        if (cache_device.has_value() && *cache_device != active_device) {
            clearAll();
        }
        cache_device = active_device;
    }

    [[nodiscard]] std::optional<at::Tensor> findMemoryImage(at::Tensor const & mem_img_1) {
        // Pass 1: O(1) storage pointer + version + snapshot check (MRU to LRU).
        for (auto it = image_lru.end(); it != image_lru.begin();) {
            --it;
            auto const fast = checkFastMatch(it->image_key, mem_img_1);
            if (fast == FastMatchResult::Hit) {
                std::rotate(it, it + 1, image_lru.end());
                return image_lru.back().mem_s2;
            }
            if (fast == FastMatchResult::MutatedInPlace) {
                image_lru.erase(it);
                break;
            }
        }

        // Pass 2: Content hash + byte equality fallback for fresh tensor allocations.
        if (image_lru.empty()) {
            return std::nullopt;
        }
        auto const digest = makeCpuDigest(mem_img_1);
        for (auto it = image_lru.end(); it != image_lru.begin();) {
            --it;
            if (matchesDigestContent(it->image_key, mem_img_1, digest)) {
                std::rotate(it, it + 1, image_lru.end());
                return image_lru.back().mem_s2;
            }
        }
        return std::nullopt;
    }

    void insertMemoryImage(at::Tensor const & mem_img_1, at::Tensor mem_s2) {
        // If already cached (by storage identity or byte content), update & promote.
        for (auto it = image_lru.end(); it != image_lru.begin();) {
            --it;
            auto const fast = checkFastMatch(it->image_key, mem_img_1);
            if (fast == FastMatchResult::Hit) {
                it->mem_s2 = std::move(mem_s2);
                std::rotate(it, it + 1, image_lru.end());
                return;
            }
            if (fast == FastMatchResult::MutatedInPlace) {
                image_lru.erase(it);
                break;
            }
        }

        if (!image_lru.empty()) {
            auto const digest = makeCpuDigest(mem_img_1);
            for (auto it = image_lru.end(); it != image_lru.begin();) {
                --it;
                if (matchesDigestContent(it->image_key, mem_img_1, digest)) {
                    it->mem_s2 = std::move(mem_s2);
                    std::rotate(it, it + 1, image_lru.end());
                    return;
                }
            }
        }

        if (image_lru.size() >= NeuroSAMModel::kMaxCachedMemoryImages) {
            image_lru.erase(image_lru.begin());
        }
        image_lru.push_back(MemoryImageCacheEntry{
                .image_key = makeKeyRecord(mem_img_1),
                .mem_s2 = std::move(mem_s2)});
    }

    [[nodiscard]] MemoryPairCacheEntry const *
    findMemoryPair(at::Tensor const & mem_img_1, at::Tensor const & mem_mask_1) {
        std::optional<CpuTensorDigest> img_digest;
        std::optional<CpuTensorDigest> mask_digest;

        for (auto it = pair_lru.end(); it != pair_lru.begin();) {
            --it;
            auto const img_fast = checkFastMatch(it->image_key, mem_img_1);
            auto const mask_fast = checkFastMatch(it->mask_key, mem_mask_1);

            if (img_fast == FastMatchResult::MutatedInPlace ||
                mask_fast == FastMatchResult::MutatedInPlace) {
                it = pair_lru.erase(it);
                continue;
            }

            bool img_match = (img_fast == FastMatchResult::Hit);
            if (!img_match) {
                if (!img_digest.has_value()) {
                    img_digest = makeCpuDigest(mem_img_1);
                }
                img_match = matchesDigestContent(it->image_key, mem_img_1, *img_digest);
            }
            if (!img_match) {
                continue;
            }

            bool mask_match = (mask_fast == FastMatchResult::Hit);
            if (!mask_match) {
                if (!mask_digest.has_value()) {
                    mask_digest = makeCpuDigest(mem_mask_1);
                }
                mask_match = matchesDigestContent(it->mask_key, mem_mask_1, *mask_digest);
            }
            if (mask_match) {
                std::rotate(it, it + 1, pair_lru.end());
                return &pair_lru.back();
            }
        }
        return nullptr;
    }

    MemoryPairCacheEntry const & insertMemoryPair(
            at::Tensor const & mem_img_1,
            at::Tensor const & mem_mask_1,
            at::Tensor memory_features,
            std::optional<at::Tensor> object_pointers) {
        if (pair_lru.size() >= NeuroSAMModel::kMaxCachedMemoryPairs) {
            pair_lru.erase(pair_lru.begin());
        }
        pair_lru.push_back(MemoryPairCacheEntry{
                .image_key = makeKeyRecord(mem_img_1),
                .mask_key = makeKeyRecord(mem_mask_1),
                .memory_features = std::move(memory_features),
                .object_pointers = std::move(object_pointers)});
        return pair_lru.back();
    }
};

// ---------------------------------------------------------------------------
// Construction / destruction / move
// ---------------------------------------------------------------------------
NeuroSAMModel::NeuroSAMModel()
    : _input_order{kEncoderImageSlot, kMemoryImagesSlot, kMemoryMasksSlot},
      _caches(std::make_unique<CacheStore>()) {
}

NeuroSAMModel::~NeuroSAMModel() = default;
NeuroSAMModel::NeuroSAMModel(NeuroSAMModel &&) noexcept = default;
NeuroSAMModel & NeuroSAMModel::operator=(NeuroSAMModel &&) noexcept = default;

// ---------------------------------------------------------------------------
// Metadata
// ---------------------------------------------------------------------------
std::string NeuroSAMModel::modelId() const {
    return "neurosam";
}

std::string NeuroSAMModel::displayName() const {
    return "NeuroSAM";
}

std::string NeuroSAMModel::description() const {
    return "Segment-Anything-style model for neural data. "
           "Predicts a probability map from a current frame and memory frames.";
}

// ---------------------------------------------------------------------------
// Slot descriptors
// ---------------------------------------------------------------------------
std::vector<TensorSlotDescriptor> NeuroSAMModel::inputSlots() const {
    int const h = _contract.input_h;
    int const w = _contract.input_w;
    int const c_img = _contract.input_channels;
    int const c_mask = _contract.mask_channels;

    return {
            {.name = kEncoderImageSlot,
             .shape = {c_img, h, w},
             .description = "Current frame",
             .recommended_encoder = "ImageEncoder",
             .recommended_decoder = {},
             .is_static = false,
             .is_boolean_mask = false,
             .dtype = TensorDType::Byte,// Model expects uint8 images
             .sequence_dim = -1},

            {.name = kMemoryImagesSlot,
             .shape = {c_img, h, w},
             .description = "Memory encoder frames",
             .recommended_encoder = "ImageEncoder",
             .recommended_decoder = {},
             .is_static = true,
             .is_boolean_mask = false,
             .dtype = TensorDType::Byte,// Model expects uint8 images
             .sequence_dim = -1},

            {.name = kMemoryMasksSlot,
             .shape = {c_mask, h, w},
             .description = "Memory ROI masks",
             .recommended_encoder = "Mask2DEncoder",
             .recommended_decoder = {},
             .is_static = true,
             .is_boolean_mask = false,
             .dtype = TensorDType::Float32,// Model expects float32 masks
             .sequence_dim = -1},
    };
}

std::vector<TensorSlotDescriptor> NeuroSAMModel::outputSlots() const {
    return {
            {.name = kProbabilityMapSlot,
             .shape = {kOutputChannels, _contract.input_h, _contract.input_w},
             .description = "Output probability map",
             .recommended_encoder = {},
             .recommended_decoder = "TensorToMask2D",
             .is_static = false,
             .is_boolean_mask = false,
             .sequence_dim = -1},
    };
}

// ---------------------------------------------------------------------------
// Contract parsing & Weights / readiness
// ---------------------------------------------------------------------------
NeuroSAMModel::SplitExportContract NeuroSAMModel::parseSplitExportContract(
        std::unordered_map<std::string, std::string> const & meta) {
    auto const schema_it = meta.find("neurosam_export_schema");
    if (schema_it == meta.end() || schema_it->second != "1") {
        std::string const got =
                (schema_it == meta.end()) ? "<missing>" : ("'" + schema_it->second + "'");
        throw std::runtime_error(
                "NeuroSAMModel::loadWeights(): unsupported or missing "
                "neurosam_export_schema (expected '1', got " +
                got + ")");
    }

    SplitExportContract c;
    c.input_h = parsePositiveIntField(meta, "input_h");
    c.input_w = parsePositiveIntField(meta, "input_w");
    c.feature_h = parsePositiveIntField(meta, "feature_h");
    c.feature_w = parsePositiveIntField(meta, "feature_w");
    c.embed_dim = parsePositiveIntField(meta, "embed_dim");
    c.max_batch_dim = parsePositiveIntField(meta, "max_batch_dim");
    c.use_s1_skip = parseBoolField(meta, "use_s1_skip");
    c.use_s0_skip = parseBoolField(meta, "use_s0_skip");
    c.use_image_skip = parseBoolField(meta, "use_image_skip");
    c.use_object_pointers = parseBoolField(meta, "use_object_pointers");

    if (meta.contains("input_channels")) {
        c.input_channels = parsePositiveIntField(meta, "input_channels");
    }
    if (meta.contains("mask_channels")) {
        c.mask_channels = parsePositiveIntField(meta, "mask_channels");
    }

    if (auto const mem_out_it = meta.find("encode_memory_outputs");
        mem_out_it != meta.end() && !mem_out_it->second.empty()) {
        std::string const expected_mem_out =
                c.use_object_pointers ? "memory_features,object_pointers"
                                      : "memory_features";
        if (mem_out_it->second != expected_mem_out) {
            throw std::runtime_error(
                    "NeuroSAMModel::loadWeights(): encode_memory_outputs metadata '" +
                    mem_out_it->second + "' disagrees with use_object_pointers (" +
                    expected_mem_out + ")");
        }
    }

    if (auto const dec_in_it = meta.find("decode_inputs");
        dec_in_it != meta.end() && !dec_in_it->second.empty()) {
        std::string const expected_dec_in = expectedDecodeInputsCsv(
                c.use_s1_skip,
                c.use_s0_skip,
                c.use_image_skip,
                c.use_object_pointers);
        if (dec_in_it->second != expected_dec_in) {
            throw std::runtime_error(
                    "NeuroSAMModel::loadWeights(): decode_inputs metadata '" +
                    dec_in_it->second + "' disagrees with active flags (" +
                    expected_dec_in + ")");
        }
    }

    return c;
}

void NeuroSAMModel::loadWeights(std::filesystem::path const & path) {
    clearCaches();
    _execution = ModelExecution{};
    _is_split_export = false;
    _contract = SplitExportContract{};

    ModelExecution split_candidate;
    if (split_candidate.loadEntries(
                path, {kEncodeImageEntry, kEncodeMemoryEntry, kDecodeEntry})) {
        auto const meta = split_candidate.metadata(kDecodeEntry);
        auto parsed_contract = parseSplitExportContract(meta);

        _execution = std::move(split_candidate);
        _contract = parsed_contract;
        _is_split_export = true;
        return;
    }

    ModelExecution mono_candidate;
    if (!mono_candidate.load(path)) {
        throw std::runtime_error(
                "NeuroSAMModel::loadWeights(): failed to load weights from " +
                path.string());
    }
    _execution = std::move(mono_candidate);
}

bool NeuroSAMModel::isReady() const {
    return _execution.isLoaded();
}

// ---------------------------------------------------------------------------
// Batch size & static-batch preference
// ---------------------------------------------------------------------------
int NeuroSAMModel::preferredBatchSize() const {
    return 1;
}

int NeuroSAMModel::maxBatchSize() const {
    return _is_split_export ? _contract.max_batch_dim : 0;
}

BatchMode NeuroSAMModel::batchMode() const {
    return DynamicBatch{.min_size = 1, .max_size = maxBatchSize()};
}

bool NeuroSAMModel::prefersBatchOneStaticInputs() const {
    return _is_split_export;
}

// ---------------------------------------------------------------------------
// Cache configuration & inspection
// ---------------------------------------------------------------------------
void NeuroSAMModel::clearCaches() {
    if (_caches != nullptr) {
        _caches->clearAll();
    }
}

void NeuroSAMModel::clearQueryCache() {
    if (_caches != nullptr) {
        _caches->clearQuery();
    }
}

void NeuroSAMModel::clearMemoryCache() {
    if (_caches != nullptr) {
        _caches->clearMemory();
    }
}

void NeuroSAMModel::setCacheMemoryEmbeddings(bool enabled) {
    if (_cache_memory_embeddings == enabled) {
        return;
    }
    _cache_memory_embeddings = enabled;
    if (!enabled) {
        clearCaches();
    }
}

bool NeuroSAMModel::cacheMemoryEmbeddings() const noexcept {
    return _cache_memory_embeddings;
}

bool NeuroSAMModel::isSplitExport() const noexcept {
    return _is_split_export;
}

std::size_t NeuroSAMModel::cachedMemoryImageCount() const noexcept {
    return (_caches != nullptr) ? _caches->image_lru.size() : 0U;
}

std::size_t NeuroSAMModel::cachedMemoryPairCount() const noexcept {
    return (_caches != nullptr) ? _caches->pair_lru.size() : 0U;
}

bool NeuroSAMModel::hasCachedQueryBatch() const noexcept {
    return (_caches != nullptr) && _caches->query_batch.has_value();
}

// ---------------------------------------------------------------------------
// Forward pass
// ---------------------------------------------------------------------------
std::unordered_map<std::string, at::Tensor>
NeuroSAMModel::forward(
        std::unordered_map<std::string, at::Tensor> const & inputs) {
    if (!isReady()) {
        throw std::runtime_error(
                "NeuroSAMModel::forward(): model not ready (weights not loaded)");
    }

    for (auto const & slot_name: _input_order) {
        if (!inputs.contains(slot_name)) {
            throw std::runtime_error(
                    "NeuroSAMModel::forward(): missing required input '" +
                    slot_name + "'");
        }
    }

    if (_is_split_export) {
        return forwardSplit(inputs);
    }
    return forwardMonolithic(inputs);
}

std::unordered_map<std::string, at::Tensor>
NeuroSAMModel::forwardMonolithic(
        std::unordered_map<std::string, at::Tensor> const & inputs) {
    auto & device_mgr = DeviceManager::instance();
    std::unordered_map<std::string, at::Tensor> device_inputs;
    device_inputs.reserve(inputs.size());
    for (auto const & [name, tensor]: inputs) {
        device_inputs[name] = device_mgr.toDevice(tensor);
    }

    auto output_tensors = _execution.executeNamed(device_inputs, _input_order);

    std::unordered_map<std::string, at::Tensor> result;
    if (!output_tensors.empty()) {
        result[kProbabilityMapSlot] = std::move(output_tensors[0]);
    }
    return result;
}

std::unordered_map<std::string, at::Tensor>
NeuroSAMModel::forwardSplit(
        std::unordered_map<std::string, at::Tensor> const & inputs) {
    if (_caches == nullptr) {
        _caches = std::make_unique<CacheStore>();
    }

    auto const & query_in = inputs.at(kEncoderImageSlot);
    auto const & mem_img_full = inputs.at(kMemoryImagesSlot);
    auto const & mem_mask_full = inputs.at(kMemoryMasksSlot);

    validateTensor4D(query_in, kEncoderImageSlot,
                     _contract.input_channels, _contract.input_h, _contract.input_w);
    validateTensor4D(mem_img_full, kMemoryImagesSlot,
                     _contract.input_channels, _contract.input_h, _contract.input_w);
    validateTensor4D(mem_mask_full, kMemoryMasksSlot,
                     _contract.mask_channels, _contract.input_h, _contract.input_w);

    if (_contract.max_batch_dim > 0 && query_in.size(0) > _contract.max_batch_dim) {
        throw std::runtime_error(
                "NeuroSAMModel::forward(): query batch size " +
                std::to_string(query_in.size(0)) +
                " exceeds compiled max_batch_dim " +
                std::to_string(_contract.max_batch_dim));
    }

    at::Tensor const mem_img_1 =
            (mem_img_full.size(0) == 1) ? mem_img_full : mem_img_full.slice(0, 0, 1);
    at::Tensor const mem_mask_1 =
            (mem_mask_full.size(0) == 1) ? mem_mask_full : mem_mask_full.slice(0, 0, 1);

    auto & dm = DeviceManager::instance();
    _caches->ensureDevice(dm.device());

    // ── Stage 1: Resolve query backbone features (q_s0, q_s1, q_s2, query_img_dev) ──
    at::Tensor q_s0;
    at::Tensor q_s1;
    at::Tensor q_s2;
    at::Tensor query_img_dev;

    bool query_hit = false;
    if (_cache_memory_embeddings && _caches->query_batch.has_value()) {
        auto const fast = checkFastMatch(_caches->query_batch->query_key, query_in);
        if (fast == FastMatchResult::Hit) {
            q_s0 = _caches->query_batch->q_s0;
            q_s1 = _caches->query_batch->q_s1;
            q_s2 = _caches->query_batch->q_s2;
            query_img_dev = _caches->query_batch->query_img_dev;
            query_hit = true;
        } else {
            _caches->query_batch.reset();
        }
    }

    if (!query_hit) {
        query_img_dev = dm.toDevice(query_in).contiguous();
        auto enc_out = _execution.execute(kEncodeImageEntry, {query_img_dev});
        if (enc_out.size() != 3U) {
            throw std::runtime_error(
                    "NeuroSAMModel::forward(): encode_image must return 3 tensors (s0, s1, s2), got " +
                    std::to_string(enc_out.size()));
        }
        q_s0 = std::move(enc_out[0]);
        q_s1 = std::move(enc_out[1]);
        q_s2 = std::move(enc_out[2]);

        if (_cache_memory_embeddings) {
            _caches->query_batch = QueryBatchCacheEntry{
                    .query_key = makeKeyRecord(query_in),
                    .q_s0 = q_s0,
                    .q_s1 = q_s1,
                    .q_s2 = q_s2,
                    .query_img_dev = query_img_dev};

            if (query_in.size(0) == 1) {
                _caches->insertMemoryImage(query_in, q_s2);
            }
        }
    }

    // ── Stage 2: Resolve fused memory embeddings (memory_features[, object_pointers]) ──
    at::Tensor memory_features;
    std::optional<at::Tensor> object_pointers;
    std::size_t const expected_mem_arity = _contract.use_object_pointers ? 2U : 1U;

    if (_cache_memory_embeddings) {
        if (auto const * pair_hit = _caches->findMemoryPair(mem_img_1, mem_mask_1)) {
            memory_features = pair_hit->memory_features;
            object_pointers = pair_hit->object_pointers;
        } else {
            at::Tensor mem_s2;
            if (auto img_hit = _caches->findMemoryImage(mem_img_1)) {
                mem_s2 = std::move(*img_hit);
            } else {
                at::Tensor mem_img_dev = dm.toDevice(mem_img_1).contiguous();
                auto mem_img_out = _execution.execute(
                        kEncodeImageEntry, {std::move(mem_img_dev)});
                if (mem_img_out.size() != 3U) {
                    throw std::runtime_error(
                            "NeuroSAMModel::forward(): encode_image(memory) must return 3 tensors");
                }
                mem_s2 = std::move(mem_img_out[2]);
                _caches->insertMemoryImage(mem_img_1, mem_s2);
            }

            at::Tensor mem_mask_dev = dm.toDevice(mem_mask_1).contiguous();
            auto mem_out = _execution.execute(
                    kEncodeMemoryEntry, {std::move(mem_s2), std::move(mem_mask_dev)});
            if (mem_out.size() != expected_mem_arity) {
                throw std::runtime_error(
                        "NeuroSAMModel::forward(): encode_memory output count mismatch (expected " +
                        std::to_string(expected_mem_arity) + ", got " +
                        std::to_string(mem_out.size()) + ")");
            }
            at::Tensor feat = std::move(mem_out[0]);
            std::optional<at::Tensor> ptr;
            if (_contract.use_object_pointers) {
                ptr = std::move(mem_out[1]);
            }
            auto const & inserted = _caches->insertMemoryPair(
                    mem_img_1, mem_mask_1, std::move(feat), std::move(ptr));
            memory_features = inserted.memory_features;
            object_pointers = inserted.object_pointers;
        }
    } else {
        at::Tensor mem_img_dev = dm.toDevice(mem_img_1).contiguous();
        auto mem_img_out = _execution.execute(
                kEncodeImageEntry, {std::move(mem_img_dev)});
        if (mem_img_out.size() != 3U) {
            throw std::runtime_error(
                    "NeuroSAMModel::forward(): encode_image(memory) must return 3 tensors");
        }
        at::Tensor mem_s2 = std::move(mem_img_out[2]);

        at::Tensor mem_mask_dev = dm.toDevice(mem_mask_1).contiguous();
        auto mem_out = _execution.execute(
                kEncodeMemoryEntry, {std::move(mem_s2), std::move(mem_mask_dev)});
        if (mem_out.size() != expected_mem_arity) {
            throw std::runtime_error(
                    "NeuroSAMModel::forward(): encode_memory output count mismatch (expected " +
                    std::to_string(expected_mem_arity) + ", got " +
                    std::to_string(mem_out.size()) + ")");
        }
        memory_features = std::move(mem_out[0]);
        if (_contract.use_object_pointers) {
            object_pointers = std::move(mem_out[1]);
        }
    }

    // ── Stage 3: Execute positional decode subgraph ──
    std::vector<at::Tensor> decode_args;
    decode_args.reserve(6);
    decode_args.push_back(std::move(q_s2));
    if (_contract.use_s1_skip) {
        decode_args.push_back(std::move(q_s1));
    }
    if (_contract.use_s0_skip) {
        decode_args.push_back(std::move(q_s0));
    }
    if (_contract.use_image_skip) {
        decode_args.push_back(std::move(query_img_dev));
    }
    decode_args.push_back(std::move(memory_features));
    if (_contract.use_object_pointers) {
        if (!object_pointers.has_value()) {
            throw std::runtime_error(
                    "NeuroSAMModel::forward(): missing expected object_pointers tensor");
        }
        decode_args.push_back(std::move(*object_pointers));
    }

    auto dec_out = _execution.execute(kDecodeEntry, decode_args);
    if (dec_out.empty()) {
        throw std::runtime_error(
                "NeuroSAMModel::forward(): decode returned no outputs");
    }

    std::unordered_map<std::string, at::Tensor> result;
    result[kProbabilityMapSlot] = std::move(dec_out[0]);
    return result;
}

// ---------------------------------------------------------------------------
// Self-registration with ModelRegistry
// ---------------------------------------------------------------------------
DL_REGISTER_MODEL_WITH_CONFIG(
        NeuroSAMModel,
        NeuroSAMModelParams,
        applyNeuroSAMConfiguration,
        neurosamConfigurationComplete,
        neurosamFormJsonFromStored,
        neurosamStoredJsonFromForm,
        annotateNeuroSAMModelSchema)

}// namespace dl
