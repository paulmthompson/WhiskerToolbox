/**
 * @file ModelExecution.test.cpp
 * @brief Unit tests for BackendType, InferenceBackend multi-entry/metadata APIs, and ModelExecution.
 */

#include <catch2/catch_test_macros.hpp>

#include "models_v2/ModelExecution.hpp"
#include "models_v2/backends/AOTInductorBackend.hpp"
#include "models_v2/backends/InferenceBackend.hpp"
#include "models_v2/backends/TorchScriptBackend.hpp"

#include <ATen/Functions.h>  // at::ones, at::randn
#include <ATen/core/Tensor.h>// at::Tensor
#include <torch/script.h>    // torch::jit::Module, ExtraFilesMap

#include <filesystem>
#include <fstream>
#include <string>
#include <unordered_map>
#include <vector>

// ============================================================================
// BackendType helpers
// ============================================================================

TEST_CASE("BackendType - backendTypeToString", "[BackendType]") {
    CHECK(dl::backendTypeToString(dl::BackendType::TorchScript) == "TorchScript");
    CHECK(dl::backendTypeToString(dl::BackendType::AOTInductor) == "AOTInductor");
    CHECK(dl::backendTypeToString(dl::BackendType::ExecuTorch) == "ExecuTorch");
    CHECK(dl::backendTypeToString(dl::BackendType::Auto) == "Auto");
}

TEST_CASE("BackendType - backendTypeFromString", "[BackendType]") {
    CHECK(dl::backendTypeFromString("torchscript") == dl::BackendType::TorchScript);
    CHECK(dl::backendTypeFromString("TorchScript") == dl::BackendType::TorchScript);
    CHECK(dl::backendTypeFromString("torch_script") == dl::BackendType::TorchScript);
    CHECK(dl::backendTypeFromString("jit") == dl::BackendType::TorchScript);

    CHECK(dl::backendTypeFromString("aotinductor") == dl::BackendType::AOTInductor);
    CHECK(dl::backendTypeFromString("AOTInductor") == dl::BackendType::AOTInductor);
    CHECK(dl::backendTypeFromString("aot_inductor") == dl::BackendType::AOTInductor);
    CHECK(dl::backendTypeFromString("inductor") == dl::BackendType::AOTInductor);
    CHECK(dl::backendTypeFromString("aoti") == dl::BackendType::AOTInductor);

    CHECK(dl::backendTypeFromString("executorch") == dl::BackendType::ExecuTorch);
    CHECK(dl::backendTypeFromString("ExecuTorch") == dl::BackendType::ExecuTorch);

    CHECK(dl::backendTypeFromString("auto") == dl::BackendType::Auto);
    CHECK(dl::backendTypeFromString("unknown_value") == dl::BackendType::Auto);
    CHECK(dl::backendTypeFromString("") == dl::BackendType::Auto);
}

TEST_CASE("BackendType - backendTypeFromExtension", "[BackendType]") {
    CHECK(dl::backendTypeFromExtension("model.pt") == dl::BackendType::TorchScript);
    CHECK(dl::backendTypeFromExtension("model.pt2") == dl::BackendType::AOTInductor);
    CHECK(dl::backendTypeFromExtension("model.pte") == dl::BackendType::ExecuTorch);
    CHECK(dl::backendTypeFromExtension("model.onnx") == dl::BackendType::Auto);
    CHECK(dl::backendTypeFromExtension("model") == dl::BackendType::Auto);

    // Case insensitivity
    CHECK(dl::backendTypeFromExtension("MODEL.PT") == dl::BackendType::TorchScript);
    CHECK(dl::backendTypeFromExtension("MODEL.PT2") == dl::BackendType::AOTInductor);
    CHECK(dl::backendTypeFromExtension("MODEL.PTE") == dl::BackendType::ExecuTorch);
}

// ============================================================================
// ModelExecution - strategy pattern
// ============================================================================

TEST_CASE("ModelExecution - default construction (Auto backend)", "[ModelExecution]") {
    dl::ModelExecution const exec;
    CHECK_FALSE(exec.isLoaded());
    CHECK(exec.loadedPath().empty());
    CHECK(exec.activeBackend() == dl::BackendType::Auto);
    CHECK(exec.activeBackendName() == "Auto");
}

TEST_CASE("ModelExecution - explicit TorchScript backend construction", "[ModelExecution]") {
    dl::ModelExecution const exec(dl::BackendType::TorchScript);
    CHECK_FALSE(exec.isLoaded());
    CHECK(exec.activeBackend() == dl::BackendType::TorchScript);
    CHECK(exec.activeBackendName() == "TorchScript");
}

TEST_CASE("ModelExecution - explicit AOTInductor backend construction", "[ModelExecution]") {
    dl::ModelExecution const exec(dl::BackendType::AOTInductor);
    CHECK_FALSE(exec.isLoaded());
    CHECK(exec.activeBackend() == dl::BackendType::AOTInductor);
    CHECK(exec.activeBackendName() == "AOTInductor");
}

TEST_CASE("ModelExecution - load nonexistent .pt file selects TorchScript", "[ModelExecution]") {
    dl::ModelExecution exec;
    bool const ok = exec.load("/nonexistent/path/model.pt");
    CHECK_FALSE(ok);
    CHECK_FALSE(exec.isLoaded());
}

TEST_CASE("ModelExecution - load nonexistent .pt2 file selects AOTInductor", "[ModelExecution]") {
    dl::ModelExecution exec;
    bool const ok = exec.load("/nonexistent/path/model.pt2");
    CHECK_FALSE(ok);
    CHECK_FALSE(exec.isLoaded());
}

TEST_CASE("ModelExecution - load unknown extension returns false", "[ModelExecution]") {
    dl::ModelExecution exec;
    bool const ok = exec.load("/nonexistent/path/model.onnx");
    CHECK_FALSE(ok);
    CHECK_FALSE(exec.isLoaded());
}

TEST_CASE("ModelExecution - load invalid .pt file", "[ModelExecution]") {
    auto tmp = std::filesystem::temp_directory_path() / "test_invalid.pt";
    {
        std::ofstream f(tmp, std::ios::binary);
        f << "this is not a valid torchscript file";
    }

    dl::ModelExecution exec;
    bool const ok = exec.load(tmp);
    CHECK_FALSE(ok);
    CHECK_FALSE(exec.isLoaded());

    std::filesystem::remove(tmp);
}

TEST_CASE("ModelExecution - load invalid .pt2 file", "[ModelExecution]") {
    auto tmp = std::filesystem::temp_directory_path() / "test_invalid.pt2";
    {
        std::ofstream f(tmp, std::ios::binary);
        f << "this is not a valid pt2 file";
    }

    dl::ModelExecution exec;
    bool const ok = exec.load(tmp);
    CHECK_FALSE(ok);
    CHECK_FALSE(exec.isLoaded());

    std::filesystem::remove(tmp);
}

TEST_CASE("ModelExecution - execute without loading throws", "[ModelExecution]") {
    dl::ModelExecution exec;
    CHECK_THROWS_AS(
            exec.execute({at::randn({1, 3, 64, 64})}),
            std::runtime_error);
}

TEST_CASE("ModelExecution - executeNamed with missing slot throws", "[ModelExecution]") {
    dl::ModelExecution exec;
    std::unordered_map<std::string, at::Tensor> const named_inputs{
            {"image", at::randn({1, 3, 64, 64})}};
    std::vector<std::string> const order{"image", "missing_slot"};

    CHECK_THROWS_AS(
            exec.executeNamed(named_inputs, order),
            std::runtime_error);
}

TEST_CASE("ModelExecution - move semantics", "[ModelExecution]") {
    dl::ModelExecution exec1;
    dl::ModelExecution exec2 = std::move(exec1);
    CHECK_FALSE(exec2.isLoaded());

    // Move assignment
    dl::ModelExecution exec3;
    exec3 = std::move(exec2);
    CHECK_FALSE(exec3.isLoaded());
}

TEST_CASE("ModelExecution - move semantics with explicit backend", "[ModelExecution]") {
    dl::ModelExecution exec1(dl::BackendType::TorchScript);
    CHECK(exec1.activeBackend() == dl::BackendType::TorchScript);

    dl::ModelExecution const exec2 = std::move(exec1);
    CHECK(exec2.activeBackend() == dl::BackendType::TorchScript);
}

#ifdef DL_HAS_EXECUTORCH
TEST_CASE("ModelExecution - load nonexistent .pte file selects ExecuTorch", "[ModelExecution]") {
    dl::ModelExecution exec;
    bool ok = exec.load("/nonexistent/path/model.pte");
    CHECK_FALSE(ok);
    CHECK_FALSE(exec.isLoaded());
}
#else
TEST_CASE("ModelExecution - .pte without ENABLE_EXECUTORCH fails gracefully", "[ModelExecution]") {
    dl::ModelExecution exec;
    bool const ok = exec.load("/nonexistent/path/model.pte");
    CHECK_FALSE(ok);
    CHECK_FALSE(exec.isLoaded());
}
#endif

// ============================================================================
// Multi-entry & metadata backend contract tests
// ============================================================================

namespace {

/// RAII helper removing a temporary file on scope exit.
struct ScopedTempFile {
    std::filesystem::path path;
    explicit ScopedTempFile(std::string const & filename)
        : path(std::filesystem::temp_directory_path() / filename) {}
    ~ScopedTempFile() {
        std::error_code ec;
        std::filesystem::remove(path, ec);
    }
};

/// Save a 3-method TorchScript archive (no `forward`) with embedded metadata.json.
void saveThreeStageJitArchive(std::filesystem::path const & path) {
    torch::jit::Module mod("SplitNeuroSamMock");
    mod.define(R"JIT(
        def encode_image(self, x: Tensor):
            s0 = x + 1.0
            s1 = x + 2.0
            s2 = x + 3.0
            return (s0, s1, s2)

        def encode_memory(self, mem_s2: Tensor, mask: Tensor):
            feat = mem_s2 + mask
            ptr = feat.sum().reshape(1, 1, 1)
            return (feat, ptr)

        def decode(self, q_s2: Tensor, mem_feat: Tensor, ptr: Tensor):
            return q_s2 + mem_feat + ptr.reshape(1, 1, 1, 1)
    )JIT");

    torch::jit::ExtraFilesMap extra;
    extra["metadata.json"] = R"({
        "neurosam_export_schema": "1",
        "input_h": "64",
        "input_w": "64",
        "max_batch_dim": "8",
        "use_object_pointers": "1",
        "submodels": "encode_image,encode_memory,decode"
    })";
    mod.save(path.string(), extra);
}

}// namespace

TEST_CASE("ModelExecution - unloaded hasMethod and metadata return empty/false",
          "[ModelExecution]") {
    dl::ModelExecution const exec;
    CHECK_FALSE(exec.hasMethod(""));
    CHECK_FALSE(exec.hasMethod("forward"));
    CHECK_FALSE(exec.hasMethod("model"));
    CHECK_FALSE(exec.hasMethod("encode_image"));
    CHECK(exec.metadata().empty());
    CHECK(exec.metadata("decode").empty());
}

TEST_CASE("AOTInductorBackend - loadEntries validation and error handling",
          "[ModelExecution][AOTInductorBackend]") {
    dl::AOTInductorBackend backend;
    CHECK_FALSE(backend.isLoaded());
    CHECK_FALSE(backend.hasMethod("model"));
    CHECK(backend.metadata().empty());

    ScopedTempFile const invalid_pt2("test_invalid_multi_entry.pt2");
    {
        std::ofstream f(invalid_pt2.path, std::ios::binary);
        f << "not a valid pt2 zip archive";
    }

    // Empty entry list rejected
    CHECK_FALSE(backend.loadEntries(invalid_pt2.path, {}));
    CHECK_FALSE(backend.isLoaded());

    // Empty entry name rejected
    CHECK_FALSE(backend.loadEntries(invalid_pt2.path, {"encode_image", ""}));
    CHECK_FALSE(backend.isLoaded());

    // Nonexistent path rejected cleanly
    CHECK_FALSE(backend.loadEntries(
            "/nonexistent/neurosam_split.pt2",
            {"encode_image", "encode_memory", "decode"}));
    CHECK_FALSE(backend.isLoaded());

    // Corrupt .pt2 archive rejected cleanly
    CHECK_FALSE(backend.loadEntries(
            invalid_pt2.path,
            {"encode_image", "encode_memory", "decode"}));
    CHECK_FALSE(backend.isLoaded());
    CHECK(backend.loadedPath().empty());

    // Executing named entry when unloaded throws
    CHECK_THROWS_AS(
            backend.execute("encode_image", {at::ones({1, 3, 8, 8})}),
            std::runtime_error);
}

TEST_CASE("ModelExecution - loadEntries unknown extension returns false",
          "[ModelExecution]") {
    dl::ModelExecution exec;
    CHECK_FALSE(exec.loadEntries(
            "/nonexistent/model.onnx",
            {"encode_image", "encode_memory", "decode"}));
    CHECK_FALSE(exec.isLoaded());
}

TEST_CASE("ModelExecution - multi-entry archive loadEntries, metadata, and execution",
          "[ModelExecution][TorchScriptBackend]") {
    ScopedTempFile const archive("test_split_3stage_neurosam.pt");
    saveThreeStageJitArchive(archive.path);

    dl::ModelExecution exec;

    // Requesting a missing entry fails and leaves exec unloaded
    CHECK_FALSE(exec.loadEntries(
            archive.path,
            {"encode_image", "missing_submodel"}));
    CHECK_FALSE(exec.isLoaded());

    // Loading all 3 valid entries succeeds
    REQUIRE(exec.loadEntries(
            archive.path,
            {"encode_image", "encode_memory", "decode"}));
    REQUIRE(exec.isLoaded());
    CHECK(exec.loadedPath() == archive.path);
    CHECK(exec.activeBackend() == dl::BackendType::TorchScript);

    // Method availability reflects absence of monolithic forward/model
    CHECK(exec.hasMethod("encode_image"));
    CHECK(exec.hasMethod("encode_memory"));
    CHECK(exec.hasMethod("decode"));
    CHECK_FALSE(exec.hasMethod("forward"));
    CHECK_FALSE(exec.hasMethod("model"));
    CHECK_FALSE(exec.hasMethod("unknown"));

    // Metadata extraction (default and per-method)
    auto const meta = exec.metadata();
    REQUIRE_FALSE(meta.empty());
    CHECK(meta.at("neurosam_export_schema") == "1");
    CHECK(meta.at("input_h") == "64");
    CHECK(meta.at("max_batch_dim") == "8");
    CHECK(meta.at("use_object_pointers") == "1");
    CHECK(exec.metadata("decode") == meta);
    CHECK(exec.metadata("unknown").empty());

    // Execute all 3 stages end-to-end
    auto const img = at::ones({1, 1, 2, 2});
    auto const mask = at::ones({1, 1, 2, 2}) * 2.0f;

    auto const img_feats = exec.execute("encode_image", {img});
    REQUIRE(img_feats.size() == 3);
    CHECK(img_feats[0].to(at::kCPU).allclose(at::ones({1, 1, 2, 2}) * 2.0f));
    CHECK(img_feats[1].to(at::kCPU).allclose(at::ones({1, 1, 2, 2}) * 3.0f));
    CHECK(img_feats[2].to(at::kCPU).allclose(at::ones({1, 1, 2, 2}) * 4.0f));

    auto const mem_out = exec.execute("encode_memory", {img_feats[2], mask});
    REQUIRE(mem_out.size() == 2);
    // feat = 4 + 2 = 6; sum over 4 elements = 24
    CHECK(mem_out[0].to(at::kCPU).allclose(at::ones({1, 1, 2, 2}) * 6.0f));
    CHECK(mem_out[1].to(at::kCPU).allclose(at::ones({1, 1, 1}) * 24.0f));

    auto const decoded = exec.execute("decode", {img_feats[2], mem_out[0], mem_out[1]});
    REQUIRE(decoded.size() == 1);
    // 4 + 6 + 24 = 34
    CHECK(decoded[0].to(at::kCPU).allclose(at::ones({1, 1, 2, 2}) * 34.0f));

    // A subsequent failed loadEntries preserves the already-loaded backend
    CHECK_FALSE(exec.loadEntries("/nonexistent/missing.pt2", {"encode_image"}));
    CHECK(exec.isLoaded());
    CHECK(exec.loadedPath() == archive.path);
    CHECK(exec.hasMethod("decode"));
}

// Integration tests that require real model files are tagged [integration]
// and skipped in CI unless ENABLE_INTEGRATION_TESTS is ON.
// TEST_CASE("ModelExecution - load and run real .pt model", "[ModelExecution][integration]")
// {
//     dl::ModelExecution exec;
//     REQUIRE(exec.load("/path/to/test_model.pt"));
//     REQUIRE(exec.isLoaded());
//     CHECK(exec.activeBackend() == dl::BackendType::TorchScript);
//
//     auto outputs = exec.execute({at::randn({1, 3, 256, 256})});
//     REQUIRE_FALSE(outputs.empty());
// }
