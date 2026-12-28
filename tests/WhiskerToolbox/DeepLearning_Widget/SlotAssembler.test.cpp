/**
 * @file SlotAssembler.test.cpp
 * @brief Integration tests for SlotAssembler static-input assembly and 3-stage NeuroSAM caching.
 */

#include <ATen/Functions.h>
#include <ATen/core/Tensor.h>
#include <nlohmann/json.hpp>
#include <torch/script.h>

#ifdef CHECK
#undef CHECK
#endif
#include <catch2/catch_test_macros.hpp>

#include "DeepLearning_Widget/Core/CloneMediaForInference.hpp"
#include "DeepLearning_Widget/Core/SlotAssembler.hpp"

#include "CoreGeometry/ImageSize.hpp"
#include "CoreGeometry/masks.hpp"
#include "CoreGeometry/points.hpp"
#include "DataManager/DataManager.hpp"
#include "DeepLearning/bindings/DeepLearningBindingData.hpp"
#include "DeepLearning/bindings/SlotBindingTypes.hpp"
#include "DeepLearning/models_v2/ModelBase.hpp"
#include "DeepLearning/models_v2/TensorSlotDescriptor.hpp"
#include "DeepLearning/registry/ModelRegistry.hpp"
#include "DeepLearning/storage/DataBank.hpp"
#include "Masks/Mask_Data.hpp"
#include "Media/Media_Data.hpp"
#include "Media/storage/MediaStorageWrapper.hpp"
#include "Media/storage/VideoMediaStorage.hpp"
#include "TimeFrame/ClockTicks.hpp"
#include "TimeFrame/StrongTimeTypes.hpp"
#include "TimeFrame/TimeFrame.hpp"

#include <atomic>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <vector>

namespace {

struct ScopedTempFile {
    std::filesystem::path path;
    explicit ScopedTempFile(std::string const & name)
        : path(std::filesystem::temp_directory_path() / name) {}
    ~ScopedTempFile() {
        std::error_code ec;
        std::filesystem::remove(path, ec);
    }
    ScopedTempFile(ScopedTempFile const &) = delete;
    ScopedTempFile & operator=(ScopedTempFile const &) = delete;
};

struct StaticCaptureRecord {
    at::Tensor last_dynamic;
    at::Tensor last_static;
    int clear_caches_calls = 0;
    int clear_query_cache_calls = 0;
};

class StaticInspectModel final : public dl::ModelBase {
public:
    StaticInspectModel(std::string id,
                       bool prefers_batch_one,
                       std::shared_ptr<StaticCaptureRecord> record)
        : _id(std::move(id)),
          _prefers_batch_one(prefers_batch_one),
          _record(std::move(record)) {}

    [[nodiscard]] std::string modelId() const override { return _id; }
    [[nodiscard]] std::string displayName() const override { return "Static Inspect"; }
    [[nodiscard]] std::string description() const override { return "Test model"; }

    [[nodiscard]] std::vector<dl::TensorSlotDescriptor> inputSlots() const override {
        return {
                {.name = "dyn_mask",
                 .shape = {1, 16, 16},
                 .description = "Dynamic mask",
                 .recommended_encoder = "Mask2DEncoder",
                 .is_static = false},
                {.name = "static_mask",
                 .shape = {1, 16, 16},
                 .description = "Static mask",
                 .recommended_encoder = "Mask2DEncoder",
                 .is_static = true}};
    }

    [[nodiscard]] std::vector<dl::TensorSlotDescriptor> outputSlots() const override {
        return {
                {.name = "out_mask",
                 .shape = {1, 16, 16},
                 .description = "Output mask",
                 .recommended_decoder = "TensorToMask2D"}};
    }

    void loadWeights(std::filesystem::path const & /*path*/) override { _ready = true; }
    [[nodiscard]] bool isReady() const override { return _ready; }
    [[nodiscard]] bool prefersBatchOneStaticInputs() const override {
        return _prefers_batch_one;
    }

    void clearCaches() override {
        if (_record) {
            ++_record->clear_caches_calls;
        }
    }

    void clearQueryCache() override {
        if (_record) {
            ++_record->clear_query_cache_calls;
        }
    }

    std::unordered_map<std::string, at::Tensor>
    forward(std::unordered_map<std::string, at::Tensor> const & inputs) override {
        auto const & dyn = inputs.at("dyn_mask");
        auto const & st = inputs.at("static_mask");
        if (_record) {
            _record->last_dynamic = dyn;
            _record->last_static = st;
        }
        return {{"out_mask", at::ones({dyn.size(0), 1, 16, 16}, at::kFloat)}};
    }

private:
    std::string _id;
    bool _prefers_batch_one = false;
    bool _ready = false;
    std::shared_ptr<StaticCaptureRecord> _record;
};

struct ScopedRegistryModel {
    std::string id;
    explicit ScopedRegistryModel(std::string model_id,
                                 dl::ModelRegistry::FactoryFn factory)
        : id(std::move(model_id)) {
        dl::ModelRegistry::instance().registerModel(id, std::move(factory));
    }
    ~ScopedRegistryModel() {
        dl::ModelRegistry::instance().unregisterModel(id);
    }
    ScopedRegistryModel(ScopedRegistryModel const &) = delete;
    ScopedRegistryModel & operator=(ScopedRegistryModel const &) = delete;
};

std::shared_ptr<DataManager> makeTestDataManagerWithTime(int num_frames) {
    auto dm = std::make_shared<DataManager>();
    std::vector<int> times(static_cast<std::size_t>(num_frames));
    for (int i = 0; i < num_frames; ++i) {
        times[static_cast<std::size_t>(i)] = i;
    }
    dm->setTime(TimeKey("time"), std::make_shared<TimeFrame>(times), /*overwrite=*/true);
    return dm;
}

void saveSplitNeuroSamForAssemblerTest(std::filesystem::path const & path) {
    torch::jit::Module module("SplitNeuroSamAssemblerTest");
    module.register_buffer("enc_mem_calls", at::zeros({1}, at::kFloat));

    // When enc_mem_calls == 1, probability map is 0.9 (> 0.5 threshold -> non-empty mask);
    // if enc_mem_calls > 1 (cache miss!), probability map drops to 0.1 (< 0.5 -> empty mask).
    module.define(R"JIT(
        def encode_image(self, x: Tensor):
            xf = x.float()
            b = x.size(0)
            h = x.size(2)
            w = x.size(3)
            mean_val = xf.mean(dim=[1, 2, 3], keepdim=True)
            s0 = mean_val.expand([b, 4, h // 4, w // 4]).contiguous()
            s1 = mean_val.expand([b, 8, h // 8, w // 8]).contiguous()
            s2 = mean_val.expand([b, 16, h // 16, w // 16]).contiguous()
            return (s0, s1, s2)

        def encode_memory(self, mem_s2: Tensor, memory_labels: Tensor):
            self.enc_mem_calls.add_(1.0)
            return (mem_s2 * 0.0 + self.enc_mem_calls[0]).contiguous()

        def decode(self, query_s2: Tensor, memory_features: Tensor):
            b = query_s2.size(0)
            h = query_s2.size(2) * 16
            w = query_s2.size(3) * 16
            calls = memory_features.mean()
            prob = torch.where(calls <= 2.5,
                               torch.full([b, 1, h, w], 0.9, device=query_s2.device),
                               torch.full([b, 1, h, w], 0.1, device=query_s2.device))
            return prob.contiguous()
    )JIT");

    nlohmann::json const meta = {
            {"neurosam_export_schema", "1"},
            {"input_h", "32"},
            {"input_w", "32"},
            {"feature_h", "2"},
            {"feature_w", "2"},
            {"embed_dim", "16"},
            {"max_batch_dim", "4"},
            {"use_s1_skip", "0"},
            {"use_s0_skip", "0"},
            {"use_image_skip", "0"},
            {"use_object_pointers", "0"},
            {"encode_memory_outputs", "memory_features"},
            {"decode_inputs", "query_s2,memory_features"}};

    torch::jit::ExtraFilesMap extra;
    extra["metadata.json"] = meta.dump();
    module.save(path.string(), extra);
}

}// namespace

TEST_CASE("SlotAssembler forwards DataBank tensor zero-copy when prefersBatchOneStaticInputs is true",
          "[dl_widget][slot_assembler][databank]") {
    auto record = std::make_shared<StaticCaptureRecord>();
    ScopedRegistryModel const reg(
            "test_batch_one_static",
            [record] {
                return std::make_unique<StaticInspectModel>(
                        "test_batch_one_static", /*prefers_batch_one=*/true, record);
            });

    ScopedTempFile const dummy_weights("dummy_static_inspect.pt");
    {
        torch::jit::Module const m("Dummy");
        m.save(dummy_weights.path.string());
    }

    auto dm = makeTestDataManagerWithTime(8);
    dm->setData<MaskData>("masks/dyn", TimeKey("time"));
    dm->setData<MaskData>("masks/out", TimeKey("time"));

    SlotAssembler assembler;
    REQUIRE(assembler.loadModel("test_batch_one_static"));
    REQUIRE(assembler.loadWeights(dummy_weights.path.string()));
    CHECK(assembler.validateWeights().empty());
    CHECK(record->clear_caches_calls == 1);

    auto const bank_tensor = at::full({1, 1, 16, 16}, 0.75f, at::kFloat);
    REQUIRE(assembler.dataBank().putEncoded(
            "static_mask_0",
            bank_tensor,
            dl::DataBankEntryMetadata{.source_image_size = ImageSize{16, 16}}));

    SlotBindingData dyn_bind;
    dyn_bind.slot_name = "dyn_mask";
    dyn_bind.data_key = "masks/dyn";
    dyn_bind.encoder = dl::Mask2DEncoderParams{};

    dl::MemoryFrameBinding mem_bind;
    mem_bind.slot_name = "static_mask";
    mem_bind.memory_index = 0;
    mem_bind.frame = dl::StaticFrameSource{
            dl::DataBankStaticSource{.bank_entry_id = "static_mask_0"}};

    OutputBindingData out_bind;
    out_bind.slot_name = "out_mask";
    out_bind.data_key = "masks/out";
    out_bind.decoder = dl::MaskDecoderParams{};

    assembler.runBatchRange(
            *dm,
            {dyn_bind},
            {mem_bind},
            {out_bind},
            /*start_frame=*/0,
            /*end_frame=*/3,
            ImageSize{.width = 16, .height = 16},
            /*batch_size=*/4);

    REQUIRE(record->last_dynamic.defined());
    REQUIRE(record->last_static.defined());
    CHECK(record->last_dynamic.sizes() == at::IntArrayRef({4, 1, 16, 16}));
    CHECK(record->last_static.sizes() == at::IntArrayRef({1, 1, 16, 16}));
    // Exact zero-copy StorageImpl* pointer identity preserved!
    CHECK(record->last_static.storage().unsafeGetStorageImpl() ==
          bank_tensor.storage().unsafeGetStorageImpl());
    CHECK(record->clear_query_cache_calls == 1);
}

TEST_CASE("SlotAssembler expands DataManagerStaticSource across all batch elements when batch_size > 1",
          "[dl_widget][slot_assembler][static_source]") {
    auto record = std::make_shared<StaticCaptureRecord>();
    ScopedRegistryModel const reg(
            "test_batch_expand_static",
            [record] {
                return std::make_unique<StaticInspectModel>(
                        "test_batch_expand_static", /*prefers_batch_one=*/false, record);
            });

    ScopedTempFile const dummy_weights("dummy_static_expand.pt");
    {
        torch::jit::Module const m("DummyExpand");
        m.save(dummy_weights.path.string());
    }

    auto dm = makeTestDataManagerWithTime(6);
    dm->setData<MaskData>("masks/dyn", TimeKey("time"));
    dm->setData<MaskData>("masks/ref", TimeKey("time"));
    dm->setData<MaskData>("masks/out", TimeKey("time"));

    auto ref_masks = dm->getData<MaskData>("masks/ref");
    REQUIRE(ref_masks != nullptr);
    Mask2D const square({Point2D<uint32_t>{4, 4},
                         Point2D<uint32_t>{4, 5},
                         Point2D<uint32_t>{5, 4},
                         Point2D<uint32_t>{5, 5}});
    for (int f = 0; f < 6; ++f) {
        ref_masks->addAtTime(ClockTicks{f}, square, NotifyObservers::No);
    }

    SlotAssembler assembler;
    REQUIRE(assembler.loadModel("test_batch_expand_static"));
    REQUIRE(assembler.loadWeights(dummy_weights.path.string()));

    SlotBindingData dyn_bind;
    dyn_bind.slot_name = "dyn_mask";
    dyn_bind.data_key = "masks/dyn";
    dyn_bind.encoder = dl::Mask2DEncoderParams{};

    dl::MemoryFrameBinding mem_bind;
    mem_bind.slot_name = "static_mask";
    mem_bind.memory_index = 0;
    mem_bind.frame = dl::StaticFrameSource{
            dl::DataManagerStaticSource{.data_key = "masks/ref", .time_offset = 0}};

    OutputBindingData out_bind;
    out_bind.slot_name = "out_mask";
    out_bind.data_key = "masks/out";
    out_bind.decoder = dl::MaskDecoderParams{};

    assembler.runBatchRange(
            *dm,
            {dyn_bind},
            {mem_bind},
            {out_bind},
            /*start_frame=*/0,
            /*end_frame=*/2,
            ImageSize{.width = 16, .height = 16},
            /*batch_size=*/3);

    REQUIRE(record->last_static.defined());
    CHECK(record->last_static.sizes() == at::IntArrayRef({3, 1, 16, 16}));
    CHECK(record->last_static[0].sum().item<float>() > 0.0f);
    CHECK(at::allclose(record->last_static[1], record->last_static[0]));
    CHECK(at::allclose(record->last_static[2], record->last_static[0]));
}

TEST_CASE("SlotAssembler end-to-end 3-stage NeuroSAM status, maxBatchSize, and DataBank memory cache",
          "[dl_widget][slot_assembler][neurosam]") {
    ScopedTempFile const split_weights("neurosam_slot_assembler_e2e.pt");
    saveSplitNeuroSamForAssemblerTest(split_weights.path);

    auto dm = makeTestDataManagerWithTime(6);
    dm->setData<MaskData>("masks/out", TimeKey("time"));

    SlotAssembler assembler;
    REQUIRE(assembler.loadModel("neurosam"));
    assembler.applyModelConfiguration(R"({"cache_memory_embeddings":true})");
    REQUIRE(assembler.loadWeights(split_weights.path.string()));
    CHECK(assembler.validateWeights().empty());

    // validateWeights() ran 1 encode_memory call on dummy inputs and cleared caches afterwards.
    CHECK(assembler.weightsStatusAnnotation() == "3-stage, embedding cache active");

    auto const info = assembler.currentModelInfo();
    REQUIRE(info.has_value());
    if (!info.has_value()) {
        return;
    }
    CHECK(info->max_batch_size == 4);

    // Populate DataBank with static reference image and mask
    REQUIRE(assembler.dataBank().putEncoded(
            "memory_images_0",
            at::full({1, 3, 32, 32}, 42, at::kByte),
            dl::DataBankEntryMetadata{.source_image_size = ImageSize{32, 32}}));
    REQUIRE(assembler.dataBank().putEncoded(
            "memory_masks_0",
            at::ones({1, 1, 32, 32}, at::kFloat),
            dl::DataBankEntryMetadata{.source_image_size = ImageSize{32, 32}}));

    // Provide a dummy MediaData key (missing key encodes zeros for query_image, which is fine)
    dm->setData<MaskData>("masks/query_dummy", TimeKey("time"));
    SlotBindingData query_bind;
    query_bind.slot_name = "encoder_image";
    query_bind.data_key = "masks/query_dummy";
    query_bind.encoder = dl::ImageEncoderParams{};

    dl::MemoryFrameBinding mem_img_bind;
    mem_img_bind.slot_name = "memory_images";
    mem_img_bind.memory_index = 0;
    mem_img_bind.frame = dl::StaticFrameSource{
            dl::DataBankStaticSource{.bank_entry_id = "memory_images_0"}};

    dl::MemoryFrameBinding mem_mask_bind;
    mem_mask_bind.slot_name = "memory_masks";
    mem_mask_bind.memory_index = 0;
    mem_mask_bind.frame = dl::StaticFrameSource{
            dl::DataBankStaticSource{.bank_entry_id = "memory_masks_0"}};

    OutputBindingData out_bind;
    out_bind.slot_name = "probability_map";
    out_bind.data_key = "masks/out";
    out_bind.decoder = dl::MaskDecoderParams{};

    // Run 3 consecutive 2-frame chunks (6 frames total).
    // validateWeights() incremented enc_mem_calls to 1, and chunk 1 increments it to 2;
    // chunks 2 and 3 MUST hit Tier-2 cache so enc_mem_calls stays <= 2 (prob == 0.9 -> non-empty masks)!
    assembler.runBatchRange(
            *dm,
            {query_bind},
            {mem_img_bind, mem_mask_bind},
            {out_bind},
            /*start_frame=*/0,
            /*end_frame=*/5,
            ImageSize{.width = 32, .height = 32},
            /*batch_size=*/2);

    auto const out_masks = dm->getData<MaskData>("masks/out");
    REQUIRE(out_masks != nullptr);
    for (int f = 0; f <= 5; ++f) {
        auto const at_f = out_masks->getAtTime(ClockTicks{f});
        CHECK_FALSE(at_f.empty());
    }

    // Toggling caching off updates the status annotation immediately
    assembler.applyModelConfiguration(R"({"cache_memory_embeddings":false})");
    CHECK(assembler.weightsStatusAnnotation() == "3-stage, caching off");
}

TEST_CASE("SlotAssembler runBatchRangeOffline starting at P-frame 1 on cloned H.264 video does not hang",
          "[dl_widget][slot_assembler][video]") {
    std::filesystem::path const video_path =
            std::filesystem::path(TEST_SOURCE_DIR) /
            "tests/DataManager/data/Media/test_each_frame_number.mp4";
    if (!std::filesystem::exists(video_path)) {
        SKIP("Test H.264 video fixture not found");
    }

    ScopedTempFile const split_weights("neurosam_video_frame1_test.pt");
    saveSplitNeuroSamForAssemblerTest(split_weights.path);

    auto dm = makeTestDataManagerWithTime(20);
    auto video = std::make_shared<MediaData>(MediaStorageWrapper{VideoMediaStorage{}});
    video->LoadMedia(video_path.string());
    // Simulate GUI Media_Widget having already displayed frame 0 on canonical MediaData
    video->LoadFrame(0);
    ImageSize const vid_size = video->getImageSize();
    REQUIRE(vid_size.width > 0);
    REQUIRE(vid_size.height > 0);
    dm->setData<MediaData>("media", video, TimeKey("time"));
    dm->setData<MaskData>("test", TimeKey("time"));

    SlotAssembler assembler;
    REQUIRE(assembler.loadModel("neurosam"));
    assembler.applyModelConfiguration(R"({"cache_memory_embeddings":true})");
    REQUIRE(assembler.loadWeights(split_weights.path.string()));
    REQUIRE(assembler.validateWeights().empty());

    // Capture frame 0 image and mask into DataBank (matching user workflow)
    dl::MemoryFrameBinding cap_img;
    cap_img.slot_name = "memory_images";
    cap_img.memory_index = 0;
    cap_img.frame = dl::StaticFrameSource{
            dl::DataManagerStaticSource{.data_key = "media", .time_offset = 0}};
    REQUIRE(assembler.captureToBank(*dm, "memory_images_0", cap_img, /*frame=*/0, vid_size));

    auto test_masks = dm->getData<MaskData>("test");
    test_masks->addAtTime(
            ClockTicks{0},
            Mask2D({Point2D<uint32_t>{10, 10}, Point2D<uint32_t>{11, 11}}),
            NotifyObservers::No);
    dl::MemoryFrameBinding cap_mask;
    cap_mask.slot_name = "memory_masks";
    cap_mask.memory_index = 0;
    cap_mask.frame = dl::StaticFrameSource{
            dl::DataManagerStaticSource{.data_key = "test", .time_offset = 0}};
    REQUIRE(assembler.captureToBank(*dm, "memory_masks_0", cap_mask, /*frame=*/0, vid_size));

    // Clone video MediaData for worker thread (brand-new VideoDecoder, frame 0 NOT yet decoded on clone!)
    auto cloned_media = cloneMediaForInference(*video);
    REQUIRE(cloned_media != nullptr);
    MediaOverrides overrides;
    overrides["media"] = cloned_media;

    SlotBindingData query_bind;
    query_bind.slot_name = "encoder_image";
    query_bind.data_key = "media";
    query_bind.encoder = dl::ImageEncoderParams{};

    dl::MemoryFrameBinding mem_img_bind;
    mem_img_bind.slot_name = "memory_images";
    mem_img_bind.memory_index = 0;
    mem_img_bind.frame = dl::StaticFrameSource{
            dl::DataBankStaticSource{.bank_entry_id = "memory_images_0"}};

    dl::MemoryFrameBinding mem_mask_bind;
    mem_mask_bind.slot_name = "memory_masks";
    mem_mask_bind.memory_index = 0;
    mem_mask_bind.frame = dl::StaticFrameSource{
            dl::DataBankStaticSource{.bank_entry_id = "memory_masks_0"}};

    OutputBindingData out_bind;
    out_bind.slot_name = "probability_map";
    out_bind.data_key = "test";
    out_bind.decoder = dl::MaskDecoderParams{};

    // Run frames 1..6 on a background worker thread (exact BatchInferenceWorker pattern!)
    std::atomic<bool> cancel{false};
    BatchInferenceResult batch_res;
    std::thread worker([&] {
        batch_res = assembler.runBatchRangeOffline(
                *dm,
                overrides,
                {query_bind},
                {mem_img_bind, mem_mask_bind},
                {out_bind},
                /*start_frame=*/1,
                /*end_frame=*/6,
                vid_size,
                cancel,
                /*batch_size=*/2);
    });
    worker.join();

    CHECK(batch_res.success);
    CHECK(batch_res.error_message.empty());
    CHECK(batch_res.results.size() == 6);
}

TEST_CASE("SlotAssembler resolves media frame indices to ClockTicks for cross-clock input and output masks",
          "[dl_widget][slot_assembler][clock_ticks]") {
    auto record = std::make_shared<StaticCaptureRecord>();
    ScopedRegistryModel const reg("test_cross_clock_masks", [record]() {
        return std::make_unique<StaticInspectModel>(
                "test_cross_clock_masks", /*prefers_batch_one=*/false, record);
    });

    ScopedTempFile const dummy_weights("dummy_cross_clock.pt");
    {
        torch::jit::Module const m("DummyCrossClock");
        m.save(dummy_weights.path.string());
    }

    auto dm = std::make_shared<DataManager>();
    // Media clock: frames 0, 1, 2, 3 at physical ticks 0, 10, 20, 30
    dm->setTime(TimeKey("media"), std::make_shared<TimeFrame>(std::vector<int>{0, 10, 20, 30}));
    // Mask clock: frames 0, 1, 2 at physical ticks 0, 20, 40 (half rate)
    dm->setTime(TimeKey("mask_clk"), std::make_shared<TimeFrame>(std::vector<int>{0, 20, 40}));
    dm->setData<MaskData>("masks/dyn", TimeKey("mask_clk"));
    dm->setData<MaskData>("masks/ref", TimeKey("mask_clk"));
    dm->setData<MaskData>("masks/out", TimeKey("mask_clk"));

    auto dyn_masks = dm->getData<MaskData>("masks/dyn");
    auto ref_masks = dm->getData<MaskData>("masks/ref");
    REQUIRE(dyn_masks != nullptr);
    REQUIRE(ref_masks != nullptr);

    Mask2D const square({Point2D<uint32_t>{4, 4},
                         Point2D<uint32_t>{4, 5},
                         Point2D<uint32_t>{5, 4},
                         Point2D<uint32_t>{5, 5}});
    // Populate dyn_masks ONLY at ClockTicks{20} (storage index 1 on mask_clk, matching media frame 2).
    dyn_masks->addAtTime(ClockTicks{20}, square, NotifyObservers::No);
    ref_masks->addAtTime(ClockTicks{0}, square, NotifyObservers::No);

    SlotAssembler assembler;
    REQUIRE(assembler.loadModel("test_cross_clock_masks"));
    REQUIRE(assembler.loadWeights(dummy_weights.path.string()));

    SlotBindingData dyn_bind;
    dyn_bind.slot_name = "dyn_mask";
    dyn_bind.data_key = "masks/dyn";
    dyn_bind.encoder = dl::Mask2DEncoderParams{};

    dl::MemoryFrameBinding mem_bind;
    mem_bind.slot_name = "static_mask";
    mem_bind.memory_index = 0;
    mem_bind.frame = dl::StaticFrameSource{
            dl::DataManagerStaticSource{.data_key = "masks/ref", .time_offset = 0}};

    OutputBindingData out_bind;
    out_bind.slot_name = "out_mask";
    out_bind.data_key = "masks/out";
    out_bind.decoder = dl::MaskDecoderParams{};

    assembler.runBatchRange(
            *dm,
            {dyn_bind},
            {mem_bind},
            {out_bind},
            /*start_frame=*/2,
            /*end_frame=*/2,
            ImageSize{.width = 16, .height = 16},
            /*batch_size=*/1);

    // Dynamic input at media frame 2 (ClockTicks{20}) must have encoded the square from mask_clk index 1.
    REQUIRE(record->last_dynamic.defined());
    CHECK(record->last_dynamic.sum().item<float>() > 0.0f);

    // Decoded output must land at ClockTicks{20} (mask_clk index 1), NOT at ClockTicks{40} (mask_clk index 2).
    auto const out_masks = dm->getData<MaskData>("masks/out");
    REQUIRE(out_masks != nullptr);
    CHECK_FALSE(out_masks->getAtTime(ClockTicks{20}, ClockLookupMode::Exact).empty());
    CHECK(out_masks->getAtTime(ClockTicks{40}, ClockLookupMode::Exact).empty());
}
