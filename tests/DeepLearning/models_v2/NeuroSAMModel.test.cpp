/**
 * @file NeuroSAMModel.test.cpp
 * @brief Unit tests for dl::NeuroSAMModel metadata, 3-stage split exports, and embedding caches.
 */

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "models_v2/TensorSlotDescriptor.hpp"
#include "models_v2/neurosam/NeuroSAMModel.hpp"
#include "registry/ModelRegistry.hpp"

#include <ATen/Functions.h>
#include <ATen/core/Tensor.h>
#include <nlohmann/json.hpp>
#include <torch/script.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

// ─── Metadata Tests ─────────────────────────────────────────────

TEST_CASE("NeuroSAMModel - modelId", "[NeuroSAMModel]") {
    dl::NeuroSAMModel const model;
    CHECK(model.modelId() == "neurosam");
}

TEST_CASE("NeuroSAMModel - displayName", "[NeuroSAMModel]") {
    dl::NeuroSAMModel const model;
    CHECK(model.displayName() == "NeuroSAM");
}

TEST_CASE("NeuroSAMModel - description is non-empty", "[NeuroSAMModel]") {
    dl::NeuroSAMModel const model;
    CHECK_FALSE(model.description().empty());
    CHECK(model.description().find("Segment-Anything") != std::string::npos);
}

// ─── Batch Size Tests ───────────────────────────────────────────

TEST_CASE("NeuroSAMModel - preferredBatchSize is 1", "[NeuroSAMModel]") {
    dl::NeuroSAMModel const model;
    CHECK(model.preferredBatchSize() == 1);
}

TEST_CASE("NeuroSAMModel - maxBatchSize is unlimited", "[NeuroSAMModel]") {
    dl::NeuroSAMModel const model;
    CHECK(model.maxBatchSize() == 0);
}

// ─── Input Slot Tests ───────────────────────────────────────────

TEST_CASE("NeuroSAMModel - has 3 input slots", "[NeuroSAMModel]") {
    dl::NeuroSAMModel const model;
    auto inputs = model.inputSlots();
    REQUIRE(inputs.size() == 3);
}

TEST_CASE("NeuroSAMModel - encoder_image slot", "[NeuroSAMModel]") {
    dl::NeuroSAMModel const model;
    auto inputs = model.inputSlots();
    REQUIRE(!inputs.empty());

    auto const & slot = inputs[0];
    auto const expected_shape = std::vector<int64_t>{3, 256, 256};
    CHECK(slot.name == "encoder_image");
    CHECK(slot.shape == expected_shape);
    CHECK(slot.recommended_encoder == "ImageEncoder");
    CHECK(slot.is_static == false);
    CHECK(slot.is_boolean_mask == false);
    CHECK(slot.sequence_dim == -1);
    CHECK_FALSE(slot.description.empty());
}

TEST_CASE("NeuroSAMModel - memory_images slot", "[NeuroSAMModel]") {
    dl::NeuroSAMModel const model;
    auto inputs = model.inputSlots();
    REQUIRE(inputs.size() >= 2);

    auto const & slot = inputs[1];
    auto const expected_shape = std::vector<int64_t>{3, 256, 256};
    CHECK(slot.name == "memory_images");
    CHECK(slot.shape == expected_shape);
    CHECK(slot.recommended_encoder == "ImageEncoder");
    CHECK(slot.is_static == true);
    CHECK(slot.is_boolean_mask == false);
    CHECK(slot.sequence_dim == -1);
}

TEST_CASE("NeuroSAMModel - memory_masks slot", "[NeuroSAMModel]") {
    dl::NeuroSAMModel const model;
    auto inputs = model.inputSlots();
    REQUIRE(inputs.size() >= 3);

    auto const & slot = inputs[2];
    auto const expected_shape = std::vector<int64_t>{1, 256, 256};
    CHECK(slot.name == "memory_masks");
    CHECK(slot.shape == expected_shape);
    CHECK(slot.recommended_encoder == "Mask2DEncoder");
    CHECK(slot.is_static == true);
    CHECK(slot.is_boolean_mask == false);
    CHECK(slot.sequence_dim == -1);
}

// ─── Output Slot Tests ──────────────────────────────────────────

TEST_CASE("NeuroSAMModel - has 1 output slot", "[NeuroSAMModel]") {
    dl::NeuroSAMModel const model;
    auto outputs = model.outputSlots();
    REQUIRE(outputs.size() == 1);
}

TEST_CASE("NeuroSAMModel - probability_map output slot", "[NeuroSAMModel]") {
    dl::NeuroSAMModel const model;
    auto outputs = model.outputSlots();
    REQUIRE(outputs.size() == 1);

    auto const & slot = outputs[0];
    auto const expected_shape = std::vector<int64_t>{1, 256, 256};
    CHECK(slot.name == "probability_map");
    CHECK(slot.shape == expected_shape);
    CHECK(slot.recommended_decoder == "TensorToMask2D");
    CHECK(slot.is_static == false);
    CHECK(slot.is_boolean_mask == false);
    CHECK(slot.sequence_dim == -1);
    CHECK_FALSE(slot.description.empty());
}

// ─── Weight Loading / Readiness Tests ───────────────────────────

TEST_CASE("NeuroSAMModel - not ready without weights", "[NeuroSAMModel]") {
    dl::NeuroSAMModel const model;
    CHECK(model.isReady() == false);
}

TEST_CASE("NeuroSAMModel - loadWeights with nonexistent file throws", "[NeuroSAMModel]") {
    dl::NeuroSAMModel model;
    CHECK_THROWS_AS(
            model.loadWeights("/nonexistent/path/model.pte"),
            std::runtime_error);
    CHECK(model.isReady() == false);
}

TEST_CASE("NeuroSAMModel - forward without weights throws", "[NeuroSAMModel]") {
    dl::NeuroSAMModel model;

    std::unordered_map<std::string, at::Tensor> const inputs{
            {"encoder_image", at::randn({1, 3, 256, 256})},
            {"memory_images", at::randn({1, 3, 256, 256})},
            {"memory_masks", at::randn({1, 1, 256, 256})},
    };

    CHECK_THROWS_AS(model.forward(inputs), std::runtime_error);
}

// ─── Forward Validation Tests (no weights needed) ───────────────

TEST_CASE("NeuroSAMModel - forward with missing input throws", "[NeuroSAMModel][integration]") {
    // This test verifies input validation logic.
    // Even if weights were loaded, missing inputs should be caught before execution.
    // Since we can't actually load weights in unit tests, we verify the error message.
    dl::NeuroSAMModel model;

    // Missing memory_masks
    std::unordered_map<std::string, at::Tensor> const incomplete_inputs{
            {"encoder_image", at::randn({1, 3, 256, 256})},
            {"memory_images", at::randn({1, 3, 256, 256})},
    };

    // Should throw because model isn't ready AND inputs are incomplete
    CHECK_THROWS_AS(model.forward(incomplete_inputs), std::runtime_error);
}

// ─── Constants Tests ────────────────────────────────────────────

TEST_CASE("NeuroSAMModel - constants are correct", "[NeuroSAMModel]") {
    CHECK(dl::NeuroSAMModel::kModelSize == 256);
    CHECK(dl::NeuroSAMModel::kImageChannels == 3);
    CHECK(dl::NeuroSAMModel::kMaskChannels == 1);
    CHECK(dl::NeuroSAMModel::kOutputChannels == 1);
}

TEST_CASE("NeuroSAMModel - slot name constants match slot descriptors", "[NeuroSAMModel]") {
    dl::NeuroSAMModel const model;
    auto inputs = model.inputSlots();
    auto outputs = model.outputSlots();

    CHECK(inputs[0].name == dl::NeuroSAMModel::kEncoderImageSlot);
    CHECK(inputs[1].name == dl::NeuroSAMModel::kMemoryImagesSlot);
    CHECK(inputs[2].name == dl::NeuroSAMModel::kMemoryMasksSlot);
    CHECK(outputs[0].name == dl::NeuroSAMModel::kProbabilityMapSlot);
}

// ─── Slot Element Count Tests ───────────────────────────────────

TEST_CASE("NeuroSAMModel - slot numElements correct", "[NeuroSAMModel]") {
    dl::NeuroSAMModel const model;
    auto inputs = model.inputSlots();
    auto outputs = model.outputSlots();

    // encoder_image: 3 * 256 * 256 = 196608
    CHECK(inputs[0].numElements() == 3LL * 256 * 256);

    // memory_images: 3 * 256 * 256
    CHECK(inputs[1].numElements() == 3LL * 256 * 256);

    // memory_masks: 1 * 256 * 256
    CHECK(inputs[2].numElements() == 1LL * 256 * 256);

    // probability_map: 1 * 256 * 256
    CHECK(outputs[0].numElements() == 1LL * 256 * 256);
}

// ─── No Sequence Dimension Tests ────────────────────────────────

TEST_CASE("NeuroSAMModel - no slots have sequence dimension", "[NeuroSAMModel]") {
    dl::NeuroSAMModel const model;

    for (auto const & slot: model.inputSlots()) {
        CHECK(slot.hasSequenceDim() == false);
    }
    for (auto const & slot: model.outputSlots()) {
        CHECK(slot.hasSequenceDim() == false);
    }
}

// ─── Move Semantics Test ────────────────────────────────────────

TEST_CASE("NeuroSAMModel - move constructor", "[NeuroSAMModel]") {
    dl::NeuroSAMModel original;
    CHECK(original.modelId() == "neurosam");

    dl::NeuroSAMModel const moved(std::move(original));
    CHECK(moved.modelId() == "neurosam");
    CHECK(moved.inputSlots().size() == 3);
    CHECK(moved.outputSlots().size() == 1);
}

TEST_CASE("NeuroSAMModel - move assignment", "[NeuroSAMModel]") {
    dl::NeuroSAMModel original;
    dl::NeuroSAMModel target;

    target = std::move(original);
    CHECK(target.modelId() == "neurosam");
    CHECK(target.isReady() == false);
}

// ─── Registry Integration Tests ─────────────────────────────────

TEST_CASE("NeuroSAMModel - registered in ModelRegistry", "[NeuroSAMModel][ModelRegistry]") {
    auto & registry = dl::ModelRegistry::instance();
    CHECK(registry.hasModel("neurosam"));
}

TEST_CASE("NeuroSAMModel - can be created via registry", "[NeuroSAMModel][ModelRegistry]") {
    auto & registry = dl::ModelRegistry::instance();
    auto model = registry.create("neurosam");
    REQUIRE(model != nullptr);
    CHECK(model->modelId() == "neurosam");
    CHECK(model->displayName() == "NeuroSAM");
}

TEST_CASE("NeuroSAMModel - ModelInfo from registry", "[NeuroSAMModel][ModelRegistry]") {
    auto & registry = dl::ModelRegistry::instance();
    auto info = registry.getModelInfo("neurosam");
    REQUIRE(info.has_value());
    if (!info.has_value()) {
        return;
    }

    CHECK(info->model_id == "neurosam");
    CHECK(info->display_name == "NeuroSAM");
    CHECK_FALSE(info->description.empty());
    CHECK(info->inputs.size() == 3);
    CHECK(info->outputs.size() == 1);
    CHECK(info->preferred_batch_size == 1);
    CHECK(info->max_batch_size == 0);
}

TEST_CASE("NeuroSAMModel - batchMode is DynamicBatch", "[NeuroSAMModel]") {
    dl::NeuroSAMModel const model;
    auto mode = model.batchMode();
    CHECK(std::holds_alternative<dl::DynamicBatch>(mode));
    CHECK_FALSE(dl::isBatchLocked(mode));
    auto const & dyn = std::get<dl::DynamicBatch>(mode);
    CHECK(dyn.min_size == 1);
    CHECK(dyn.max_size == 0);
}

TEST_CASE("NeuroSAMModel - registry ModelInfo has DynamicBatch batch_mode",
          "[NeuroSAMModel][ModelRegistry]") {
    auto & registry = dl::ModelRegistry::instance();
    auto info = registry.getModelInfo("neurosam");
    REQUIRE(info.has_value());
    if (!info.has_value()) {
        return;
    }
    CHECK(std::holds_alternative<dl::DynamicBatch>(info->batch_mode));
}

TEST_CASE("NeuroSAMModel - registry slot lookup", "[NeuroSAMModel][ModelRegistry]") {
    auto & registry = dl::ModelRegistry::instance();

    auto const * encoder_image = registry.getInputSlot("neurosam", "encoder_image");
    REQUIRE(encoder_image != nullptr);
    CHECK(encoder_image->recommended_encoder == "ImageEncoder");

    auto const * memory_masks = registry.getInputSlot("neurosam", "memory_masks");
    REQUIRE(memory_masks != nullptr);
    CHECK(memory_masks->recommended_encoder == "Mask2DEncoder");

    auto const * prob_map = registry.getOutputSlot("neurosam", "probability_map");
    REQUIRE(prob_map != nullptr);
    CHECK(prob_map->recommended_decoder == "TensorToMask2D");

    // Non-existent slot
    auto const * nonexistent = registry.getInputSlot("neurosam", "nonexistent");
    CHECK(nonexistent == nullptr);
}

TEST_CASE("NeuroSAMModel - registry creates independent instances", "[NeuroSAMModel][ModelRegistry]") {
    auto & registry = dl::ModelRegistry::instance();
    auto model1 = registry.create("neurosam");
    auto model2 = registry.create("neurosam");

    REQUIRE(model1 != nullptr);
    REQUIRE(model2 != nullptr);
    CHECK(model1.get() != model2.get());
    CHECK(model1->modelId() == model2->modelId());
}

// ─── 3-Stage Split Export & Multi-Tier Cache Tests ──────────────

namespace {

struct ScopedTempModelFile {
    std::filesystem::path path;
    explicit ScopedTempModelFile(std::string const & filename)
        : path(std::filesystem::temp_directory_path() / filename) {}
    ~ScopedTempModelFile() {
        std::error_code ec;
        std::filesystem::remove(path, ec);
    }
    ScopedTempModelFile(ScopedTempModelFile const &) = delete;
    ScopedTempModelFile & operator=(ScopedTempModelFile const &) = delete;
};

struct StageCallCounts {
    int encode_image = 0;
    int encode_memory = 0;
    int decode = 0;
};

StageCallCounts readCallCounts(at::Tensor const & prob_map) {
    auto const cpu = prob_map.to(at::kCPU);
    return StageCallCounts{
            .encode_image = static_cast<int>(std::lround(cpu.index({0, 0, 0, 0}).item<float>())),
            .encode_memory = static_cast<int>(std::lround(cpu.index({0, 0, 0, 1}).item<float>())),
            .decode = static_cast<int>(std::lround(cpu.index({0, 0, 0, 2}).item<float>()))};
}

/**
 * @brief Save a 3-stage TorchScript archive (`encode_image`, `encode_memory`, `decode`,
 *        no `forward`) with `metadata.json` matching `neurosam_export_schema = "1"`.
 *
 * `decode` writes the cumulative call counters into pixels `[0, 0, 0, 0..2]` of batch row 0
 * and fills rows `[..., 1:, :]` with a deterministic function of all active stage inputs.
 */
void saveFullArity6SplitNeuroSamArchive(
        std::filesystem::path const & path,
        int input_h = 64,
        int input_w = 48,
        int max_batch_dim = 4,
        std::string const & schema_version = "1") {
    torch::jit::Module module("SplitNeuroSamArity6");
    module.register_buffer("enc_img_calls", at::zeros({1}, at::kFloat));
    module.register_buffer("enc_mem_calls", at::zeros({1}, at::kFloat));
    module.register_buffer("dec_calls", at::zeros({1}, at::kFloat));

    module.define(R"JIT(
        def encode_image(self, x: Tensor):
            self.enc_img_calls.add_(1.0)
            xf = x.float()
            b = x.size(0)
            h = x.size(2)
            w = x.size(3)
            mean_val = xf.mean(dim=[1, 2, 3], keepdim=True)
            s0 = (mean_val * 0.1).expand([b, 4, h // 4, w // 4]).contiguous()
            s1 = (mean_val * 0.2).expand([b, 8, h // 8, w // 8]).contiguous()
            s2 = (mean_val * 0.3).expand([b, 16, h // 16, w // 16]).contiguous()
            return (s0, s1, s2)

        def encode_memory(self, mem_s2: Tensor, memory_labels: Tensor):
            self.enc_mem_calls.add_(1.0)
            mask_mean = memory_labels.mean(dim=[1, 2, 3], keepdim=True)
            mem_feat = (mem_s2 + mask_mean * 5.0).contiguous()
            obj_ptr = (mem_feat.mean(dim=[2, 3]).unsqueeze(1) * 0.5).contiguous()
            return (mem_feat, obj_ptr)

        def decode(self,
                   query_s2: Tensor,
                   query_s1: Tensor,
                   query_s0: Tensor,
                   query_image: Tensor,
                   memory_features: Tensor,
                   object_pointers: Tensor):
            self.dec_calls.add_(1.0)
            b = query_image.size(0)
            h = query_image.size(2)
            w = query_image.size(3)
            q_val = (query_s2.mean(dim=[1, 2, 3], keepdim=True)
                     + query_s1.mean(dim=[1, 2, 3], keepdim=True)
                     + query_s0.mean(dim=[1, 2, 3], keepdim=True)
                     + query_image.float().mean(dim=[1, 2, 3], keepdim=True) * 0.01)
            m_val = (memory_features.mean() + object_pointers.mean())
            out = (q_val + m_val).expand([b, 1, h, w]).clone()
            out[:, 0, 0, 0] = self.enc_img_calls[0]
            out[:, 0, 0, 1] = self.enc_mem_calls[0]
            out[:, 0, 0, 2] = self.dec_calls[0]
            return out.contiguous()
    )JIT");

    nlohmann::json const meta = {
            {"neurosam_export_schema", schema_version},
            {"input_h", std::to_string(input_h)},
            {"input_w", std::to_string(input_w)},
            {"feature_h", std::to_string(input_h / 16)},
            {"feature_w", std::to_string(input_w / 16)},
            {"embed_dim", "16"},
            {"max_batch_dim", std::to_string(max_batch_dim)},
            {"use_s1_skip", "1"},
            {"use_s0_skip", "1"},
            {"use_image_skip", "1"},
            {"use_object_pointers", "1"},
            {"input_channels", "3"},
            {"mask_channels", "1"},
            {"encode_image_outputs", "s0,s1,s2"},
            {"encode_memory_outputs", "memory_features,object_pointers"},
            {"decode_inputs",
             "query_s2,query_s1,query_s0,query_image,memory_features,object_pointers"}};

    torch::jit::ExtraFilesMap extra_files;
    extra_files["metadata.json"] = meta.dump();
    module.save(path.string(), extra_files);
}

void saveMinimalArity2SplitNeuroSamArchive(std::filesystem::path const & path) {
    torch::jit::Module module("SplitNeuroSamArity2");
    module.define(R"JIT(
        def encode_image(self, x: Tensor):
            xf = x.float()
            b = x.size(0)
            h = x.size(2)
            w = x.size(3)
            mean_val = xf.mean(dim=[1, 2, 3], keepdim=True)
            s0 = mean_val.expand([b, 4, h // 4, w // 4]).contiguous()
            s1 = mean_val.expand([b, 8, h // 8, w // 8]).contiguous()
            s2 = (mean_val * 0.25).expand([b, 16, h // 16, w // 16]).contiguous()
            return (s0, s1, s2)

        def encode_memory(self, mem_s2: Tensor, memory_labels: Tensor):
            mask_mean = memory_labels.mean(dim=[1, 2, 3], keepdim=True)
            return (mem_s2 + mask_mean * 2.0).contiguous()

        def decode(self, query_s2: Tensor, memory_features: Tensor):
            b = query_s2.size(0)
            h = query_s2.size(2) * 16
            w = query_s2.size(3) * 16
            val = query_s2.mean(dim=[1, 2, 3], keepdim=True) + memory_features.mean()
            return val.expand([b, 1, h, w]).contiguous()
    )JIT");

    nlohmann::json const meta = {
            {"neurosam_export_schema", "1"},
            {"input_h", "32"},
            {"input_w", "32"},
            {"feature_h", "2"},
            {"feature_w", "2"},
            {"embed_dim", "16"},
            {"max_batch_dim", "8"},
            {"use_s1_skip", "0"},
            {"use_s0_skip", "0"},
            {"use_image_skip", "0"},
            {"use_object_pointers", "0"},
            {"encode_memory_outputs", "memory_features"},
            {"decode_inputs", "query_s2,memory_features"}};

    torch::jit::ExtraFilesMap extra_files;
    extra_files["metadata.json"] = meta.dump();
    module.save(path.string(), extra_files);
}

void saveLegacyMonolithicNeuroSamArchive(std::filesystem::path const & path) {
    torch::jit::Module module("MonolithicNeuroSam");
    module.define(R"JIT(
        def forward(self, query: Tensor, mem_img: Tensor, mem_mask: Tensor):
            b = query.size(0)
            h = query.size(2)
            w = query.size(3)
            val = (query.float().mean(dim=[1, 2, 3], keepdim=True) * 0.1
                   + mem_img.float().mean() * 0.2
                   + mem_mask.mean())
            return val.expand([b, 1, h, w]).contiguous()
    )JIT");
    module.save(path.string());
}

}// namespace

TEST_CASE("NeuroSAMModel - 3-stage metadata updates dynamic slot shapes and maxBatchSize",
          "[NeuroSAMModel][split]") {
    ScopedTempModelFile const tmp("neurosam_split_meta_test.pt");
    saveFullArity6SplitNeuroSamArchive(tmp.path, /*input_h=*/64, /*input_w=*/48, /*max_batch_dim=*/4);

    dl::NeuroSAMModel model;
    CHECK_FALSE(model.isSplitExport());
    CHECK_FALSE(model.prefersBatchOneStaticInputs());

    model.loadWeights(tmp.path);
    REQUIRE(model.isReady());
    CHECK(model.isSplitExport());
    CHECK(model.prefersBatchOneStaticInputs());
    CHECK(model.maxBatchSize() == 4);

    auto const mode = model.batchMode();
    REQUIRE(std::holds_alternative<dl::DynamicBatch>(mode));
    CHECK(std::get<dl::DynamicBatch>(mode).max_size == 4);

    auto const in_slots = model.inputSlots();
    REQUIRE(in_slots.size() == 3);
    CHECK((in_slots[0].shape == std::vector<int64_t>{3, 64, 48}));
    CHECK((in_slots[1].shape == std::vector<int64_t>{3, 64, 48}));
    CHECK((in_slots[2].shape == std::vector<int64_t>{1, 64, 48}));

    auto const out_slots = model.outputSlots();
    REQUIRE(out_slots.size() == 1);
    CHECK((out_slots[0].shape == std::vector<int64_t>{1, 64, 48}));

    // Exceeding compiled max_batch_dim throws a clear runtime error.
    std::unordered_map<std::string, at::Tensor> const oversized_inputs{
            {"encoder_image", at::zeros({5, 3, 64, 48}, at::kByte)},
            {"memory_images", at::zeros({1, 3, 64, 48}, at::kByte)},
            {"memory_masks", at::zeros({1, 1, 64, 48}, at::kFloat)}};
    CHECK_THROWS_AS(model.forward(oversized_inputs), std::runtime_error);
}

TEST_CASE("NeuroSAMModel - 3-stage rejects unsupported export schema version",
          "[NeuroSAMModel][split]") {
    ScopedTempModelFile const tmp("neurosam_bad_schema_test.pt");
    saveFullArity6SplitNeuroSamArchive(tmp.path, 64, 48, 4, /*schema_version=*/"99");

    dl::NeuroSAMModel model;
    CHECK_THROWS_AS(model.loadWeights(tmp.path), std::runtime_error);
    CHECK_FALSE(model.isReady());
    CHECK_FALSE(model.isSplitExport());
}

TEST_CASE("NeuroSAMModel - static memory caching skips redundant encode_image and encode_memory",
          "[NeuroSAMModel][split][cache]") {
    ScopedTempModelFile const tmp("neurosam_static_cache_test.pt");
    saveFullArity6SplitNeuroSamArchive(tmp.path, 64, 48, 4);

    auto const mem_img = at::full({1, 3, 64, 48}, 40, at::kByte);
    auto const mem_mask = at::ones({1, 1, 64, 48}, at::kFloat);
    auto const query_batch_1 = at::full({2, 3, 64, 48}, 10, at::kByte);
    auto const query_batch_2 = at::full({2, 3, 64, 48}, 20, at::kByte);

    // Baseline uncached run
    dl::NeuroSAMModel uncached_model;
    uncached_model.setCacheMemoryEmbeddings(false);
    uncached_model.loadWeights(tmp.path);

    auto const uncached_out1 = uncached_model.forward({{"encoder_image", query_batch_1},
                                                       {"memory_images", mem_img},
                                                       {"memory_masks", mem_mask}})
                                       .at("probability_map");
    auto const uncached_counts1 = readCallCounts(uncached_out1);
    CHECK(uncached_counts1.encode_image == 2);
    CHECK(uncached_counts1.encode_memory == 1);
    CHECK(uncached_counts1.decode == 1);

    auto const uncached_out2 = uncached_model.forward({{"encoder_image", query_batch_2},
                                                       {"memory_images", mem_img},
                                                       {"memory_masks", mem_mask}})
                                       .at("probability_map");
    auto const uncached_counts2 = readCallCounts(uncached_out2);
    CHECK(uncached_counts2.encode_image == 4);
    CHECK(uncached_counts2.encode_memory == 2);
    CHECK(uncached_counts2.decode == 2);
    CHECK(uncached_model.cachedMemoryImageCount() == 0);
    CHECK(uncached_model.cachedMemoryPairCount() == 0);

    // Cached run on identical weights
    dl::NeuroSAMModel cached_model;
    cached_model.setCacheMemoryEmbeddings(true);
    cached_model.loadWeights(tmp.path);

    auto const cached_out1 = cached_model.forward({{"encoder_image", query_batch_1},
                                                   {"memory_images", mem_img},
                                                   {"memory_masks", mem_mask}})
                                     .at("probability_map");
    auto const counts1 = readCallCounts(cached_out1);
    CHECK(counts1.encode_image == 2);
    CHECK(counts1.encode_memory == 1);
    CHECK(counts1.decode == 1);
    CHECK(cached_model.cachedMemoryImageCount() == 1);
    CHECK(cached_model.cachedMemoryPairCount() == 1);
    CHECK(cached_model.hasCachedQueryBatch());

    // Batch 2 with same DataBank memory tensor handles: +1 query encode_image ONLY!
    auto const cached_out2 = cached_model.forward({{"encoder_image", query_batch_2},
                                                   {"memory_images", mem_img},
                                                   {"memory_masks", mem_mask}})
                                     .at("probability_map");
    auto const counts2 = readCallCounts(cached_out2);
    CHECK(counts2.encode_image == 3);
    CHECK(counts2.encode_memory == 1);
    CHECK(counts2.decode == 2);

    // Non-counter spatial predictions must match uncached execution identically.
    CHECK(at::allclose(
            cached_out2.slice(2, 1, 64),
            uncached_out2.slice(2, 1, 64)));

    // Batch 3 with freshly allocated clones (different StorageImpl*, identical bytes):
    // content fallback still hits Tier-2 without running encode_image(mem) or encode_memory!
    auto const query_batch_3 = at::full({2, 3, 64, 48}, 30, at::kByte);
    auto const cached_out3 = cached_model.forward({{"encoder_image", query_batch_3},
                                                   {"memory_images", mem_img.clone()},
                                                   {"memory_masks", mem_mask.clone()}})
                                     .at("probability_map");
    auto const counts3 = readCallCounts(cached_out3);
    CHECK(counts3.encode_image == 4);
    CHECK(counts3.encode_memory == 1);
    CHECK(counts3.decode == 3);
}

TEST_CASE("NeuroSAMModel - multi-object prompts reuse N-frame query encodings and shared reference frame",
          "[NeuroSAMModel][split][cache][multi_object]") {
    ScopedTempModelFile const tmp("neurosam_multi_object_cache_test.pt");
    saveFullArity6SplitNeuroSamArchive(tmp.path, 64, 48, 4);

    dl::NeuroSAMModel model;
    model.setCacheMemoryEmbeddings(true);
    model.loadWeights(tmp.path);

    // 3 objects annotated on the SAME reference frame (mem_img_shared)
    auto const mem_img_shared = at::full({1, 3, 64, 48}, 55, at::kByte);
    auto const mask_obj0 = at::full({1, 1, 64, 48}, 0.25f, at::kFloat);
    auto const mask_obj1 = at::full({1, 1, 64, 48}, 0.50f, at::kFloat);
    auto const mask_obj2 = at::full({1, 1, 64, 48}, 1.00f, at::kFloat);

    // Chunk 1: N = 3 query frames
    auto const query_chunk1 = at::full({3, 3, 64, 48}, 15, at::kByte);

    auto const c1_p0 = model.forward({{"encoder_image", query_chunk1},
                                      {"memory_images", mem_img_shared},
                                      {"memory_masks", mask_obj0}})
                               .at("probability_map");
    CHECK(readCallCounts(c1_p0).encode_image == 2); // query_chunk1 + mem_img_shared
    CHECK(readCallCounts(c1_p0).encode_memory == 1);// mask_obj0
    CHECK(readCallCounts(c1_p0).decode == 1);

    // Object 1 on same query_chunk1 & same mem_img_shared:
    // QueryBatchCache HIT + Tier-1 MemoryImageCache HIT -> ZERO encode_image calls!
    auto const c1_p1 = model.forward({{"encoder_image", query_chunk1},
                                      {"memory_images", mem_img_shared},
                                      {"memory_masks", mask_obj1}})
                               .at("probability_map");
    CHECK(readCallCounts(c1_p1).encode_image == 2);
    CHECK(readCallCounts(c1_p1).encode_memory == 2);
    CHECK(readCallCounts(c1_p1).decode == 2);

    // Object 2 on same query_chunk1 & same mem_img_shared: ZERO encode_image calls!
    auto const c1_p2 = model.forward({{"encoder_image", query_chunk1},
                                      {"memory_images", mem_img_shared},
                                      {"memory_masks", mask_obj2}})
                               .at("probability_map");
    CHECK(readCallCounts(c1_p2).encode_image == 2);
    CHECK(readCallCounts(c1_p2).encode_memory == 3);
    CHECK(readCallCounts(c1_p2).decode == 3);
    CHECK(model.cachedMemoryImageCount() == 1);
    CHECK(model.cachedMemoryPairCount() == 3);

    // Distinct masks produce distinct decoded probability values
    CHECK(c1_p0.index({0, 0, 2, 2}).item<float>() <
          c1_p1.index({0, 0, 2, 2}).item<float>());
    CHECK(c1_p1.index({0, 0, 2, 2}).item<float>() <
          c1_p2.index({0, 0, 2, 2}).item<float>());

    // Chunk 2: N = 3 new query frames across all 3 cached objects:
    // ONLY 1 encode_image call (for query_chunk2) and ZERO encode_memory calls across all 3 decodes!
    auto const query_chunk2 = at::full({3, 3, 64, 48}, 35, at::kByte);
    auto const c2_p0 = model.forward({{"encoder_image", query_chunk2},
                                      {"memory_images", mem_img_shared},
                                      {"memory_masks", mask_obj0}})
                               .at("probability_map");
    auto const c2_p1 = model.forward({{"encoder_image", query_chunk2},
                                      {"memory_images", mem_img_shared},
                                      {"memory_masks", mask_obj1}})
                               .at("probability_map");
    auto const c2_p2 = model.forward({{"encoder_image", query_chunk2},
                                      {"memory_images", mem_img_shared},
                                      {"memory_masks", mask_obj2}})
                               .at("probability_map");
    (void) c2_p0;
    (void) c2_p1;
    CHECK(readCallCounts(c2_p2).encode_image == 3);
    CHECK(readCallCounts(c2_p2).encode_memory == 3);
    CHECK(readCallCounts(c2_p2).decode == 6);

    // clearQueryCache() drops the active query batch while preserving all 3 cached memory pairs
    model.clearQueryCache();
    CHECK_FALSE(model.hasCachedQueryBatch());
    CHECK(model.cachedMemoryPairCount() == 3);
}

TEST_CASE("NeuroSAMModel - recurrent single-frame carryover and in-place mutation invalidation",
          "[NeuroSAMModel][split][cache]") {
    ScopedTempModelFile const tmp("neurosam_recurrent_and_invalidation_test.pt");
    saveFullArity6SplitNeuroSamArchive(tmp.path, 64, 48, 4);

    dl::NeuroSAMModel model;
    model.setCacheMemoryEmbeddings(true);
    model.loadWeights(tmp.path);

    auto const frame_init = at::full({1, 3, 64, 48}, 10, at::kByte);
    auto const frame_0 = at::full({1, 3, 64, 48}, 20, at::kByte);
    auto const frame_1 = at::full({1, 3, 64, 48}, 30, at::kByte);
    auto mask_buf = at::full({1, 1, 64, 48}, 0.4f, at::kFloat);

    // Step 0: encodes frame_0 and frame_init (2 encode_image calls)
    auto const out0 = model.forward({{"encoder_image", frame_0},
                                     {"memory_images", frame_init},
                                     {"memory_masks", mask_buf}})
                              .at("probability_map");
    CHECK(readCallCounts(out0).encode_image == 2);
    CHECK(readCallCounts(out0).encode_memory == 1);

    // Step 1 (recurrent): memory_images = frame_0 (already encoded as Step 0 query!)
    // Mutate mask_buf raw data_ptr() in-place to simulate recurrent predicted mask update:
    mask_buf.data_ptr<float>()[0] = 1.0f;
    auto const out1 = model.forward({{"encoder_image", frame_1},
                                     {"memory_images", frame_0},
                                     {"memory_masks", mask_buf}})
                              .at("probability_map");
    // Only frame_1 needed encode_image (+1 instead of +2), while mutated mask triggered encode_memory (+1)!
    CHECK(readCallCounts(out1).encode_image == 3);
    CHECK(readCallCounts(out1).encode_memory == 2);

    // Disabling caching clears all resident entries immediately
    model.setCacheMemoryEmbeddings(false);
    CHECK(model.cachedMemoryImageCount() == 0);
    CHECK(model.cachedMemoryPairCount() == 0);
    CHECK_FALSE(model.hasCachedQueryBatch());
}

TEST_CASE("NeuroSAMModel - minimal arity-2 split contract and legacy monolithic fallback",
          "[NeuroSAMModel][split][fallback]") {
    SECTION("Minimal arity-2 split archive (no skips, no object pointers)") {
        ScopedTempModelFile const tmp("neurosam_arity2_test.pt");
        saveMinimalArity2SplitNeuroSamArchive(tmp.path);

        dl::NeuroSAMModel model;
        model.setCacheMemoryEmbeddings(true);
        model.loadWeights(tmp.path);
        REQUIRE(model.isReady());
        CHECK(model.isSplitExport());
        CHECK(model.maxBatchSize() == 8);

        auto const out = model.forward({{"encoder_image", at::full({2, 3, 32, 32}, 8, at::kByte)},
                                        {"memory_images", at::full({1, 3, 32, 32}, 16, at::kByte)},
                                        {"memory_masks", at::ones({1, 1, 32, 32}, at::kFloat)}});
        REQUIRE(out.contains("probability_map"));
        CHECK(out.at("probability_map").sizes() == at::IntArrayRef({2, 1, 32, 32}));
        // 8 * 0.25 + (16 * 0.25 + 1.0 * 2.0) = 2.0 + 6.0 = 8.0
        CHECK_THAT(out.at("probability_map").index({0, 0, 0, 0}).item<float>(),
                   Catch::Matchers::WithinAbs(8.0, 1e-4));
    }

    SECTION("Legacy single-entry monolithic archive fallback") {
        ScopedTempModelFile const tmp("neurosam_legacy_mono_test.pt");
        saveLegacyMonolithicNeuroSamArchive(tmp.path);

        dl::NeuroSAMModel model;
        model.setCacheMemoryEmbeddings(true);
        model.loadWeights(tmp.path);
        REQUIRE(model.isReady());
        CHECK_FALSE(model.isSplitExport());
        CHECK_FALSE(model.prefersBatchOneStaticInputs());
        CHECK(model.maxBatchSize() == 0);

        auto const out = model.forward({{"encoder_image", at::full({1, 3, 256, 256}, 10, at::kByte)},
                                        {"memory_images", at::full({1, 3, 256, 256}, 20, at::kByte)},
                                        {"memory_masks", at::ones({1, 1, 256, 256}, at::kFloat)}});
        REQUIRE(out.contains("probability_map"));
        CHECK(out.at("probability_map").sizes() == at::IntArrayRef({1, 1, 256, 256}));
        // 10 * 0.1 + 20 * 0.2 + 1.0 = 6.0
        CHECK_THAT(out.at("probability_map").index({0, 0, 0, 0}).item<float>(),
                   Catch::Matchers::WithinAbs(6.0, 1e-4));
    }
}
