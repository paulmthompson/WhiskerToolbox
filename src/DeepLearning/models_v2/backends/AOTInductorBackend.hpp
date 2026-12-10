/**
 * @file AOTInductorBackend.hpp
 * @brief AOT Inductor inference backend for `.pt2` model packages.
 */

#ifndef NEURALYZER_AOT_INDUCTOR_BACKEND_HPP
#define NEURALYZER_AOT_INDUCTOR_BACKEND_HPP

#include "InferenceBackend.hpp"

#include <ATen/core/Tensor.h>// at::Tensor

#include <filesystem>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace dl {

/**
 * @brief AOT Inductor inference backend — loads `.pt2` packages via
 *        `torch::inductor::AOTIModelPackageLoader`.
 *
 * This is the **recommended backend** for new model deployment. AOT Inductor
 * produces ahead-of-time compiled native code (CPU or CUDA kernels) from
 * `torch.export()` + `aoti_compile_and_package()` / `package_aoti()` in Python.
 *
 * Key characteristics:
 * - Best inference performance — native compiled kernels with autotuning
 * - Operator fusion and optimization done at compile time
 * - Supports dynamic shapes (specified at export via `torch.export.Dim()`)
 * - Supports single-entry (`"model"`) and multi-entry `.pt2` archives
 *   (e.g. `"encode_image"`, `"encode_memory"`, `"decode"`)
 * - Exposes embedded `aot_inductor.metadata` key-value pairs via `metadata()`
 * - Supports CUDA and CPU execution
 * - Headers are part of the bundled libtorch 2.9.0 distribution
 */
class AOTInductorBackend : public InferenceBackend {
public:
    AOTInductorBackend();
    ~AOTInductorBackend() override;

    // Movable
    AOTInductorBackend(AOTInductorBackend &&) noexcept;
    AOTInductorBackend & operator=(AOTInductorBackend &&) noexcept;

    [[nodiscard]] std::string name() const override;
    [[nodiscard]] BackendType type() const override;
    [[nodiscard]] std::string fileExtension() const override;

    bool load(std::filesystem::path const & path) override;
    bool loadEntries(std::filesystem::path const & path,
                     std::vector<std::string> const & entry_names) override;
    [[nodiscard]] bool isLoaded() const override;
    [[nodiscard]] std::filesystem::path loadedPath() const override;

    [[nodiscard]] bool hasMethod(std::string const & method_name) const override;
    using InferenceBackend::metadata;
    [[nodiscard]] std::unordered_map<std::string, std::string>
    metadata(std::string const & method_name) const override;

    [[nodiscard]] std::vector<at::Tensor>
    execute(std::vector<at::Tensor> const & inputs) override;

    [[nodiscard]] std::vector<at::Tensor>
    execute(std::string const & method_name,
            std::vector<at::Tensor> const & inputs) override;

private:
    struct Impl;
    std::unique_ptr<Impl> _impl;
};

}// namespace dl

#endif// NEURALYZER_AOT_INDUCTOR_BACKEND_HPP
