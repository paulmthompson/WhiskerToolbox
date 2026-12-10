/**
 * @file InferenceBackend.hpp
 * @brief Abstract inference backend interface and backend type utilities.
 */

#ifndef NEURALYZER_INFERENCE_BACKEND_HPP
#define NEURALYZER_INFERENCE_BACKEND_HPP

#include "BackendType.hpp"// BackendType

#include <ATen/core/Tensor.h>// at::Tensor

#include <cctype>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

namespace dl {

/**
 * @brief Detect backend type from a file extension.
 *
 * @return The detected BackendType, or BackendType::Auto if extension is not
 *         recognized (caller should treat as an error or fall back).
 */
[[nodiscard]] inline BackendType backendTypeFromExtension(std::filesystem::path const & path) {
    auto ext = path.extension().string();
    for (auto & c: ext) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }

    if (ext == ".pt") {
        return BackendType::TorchScript;
    }
    if (ext == ".pt2") {
        return BackendType::AOTInductor;
    }
    if (ext == ".pte") {
        return BackendType::ExecuTorch;
    }
    return BackendType::Auto;
}

/**
 * @brief Abstract interface for model inference backends.
 *
 * Each backend knows how to load a model file and execute inference,
 * producing `at::Tensor` outputs from `at::Tensor` inputs.
 * The `at::Tensor` type is the common currency across all backends.
 */
class InferenceBackend {
public:
    virtual ~InferenceBackend() = default;

    /**
     * @brief Human-readable backend name (e.g. "TorchScript", "AOTInductor").
     */
    [[nodiscard]] virtual std::string name() const = 0;

    /**
     * @brief The BackendType enum value for this backend.
     */
    [[nodiscard]] virtual BackendType type() const = 0;

    /**
     * @brief File extension this backend handles (e.g. ".pt", ".pt2", ".pte").
     */
    [[nodiscard]] virtual std::string fileExtension() const = 0;

    /**
     * @brief Load model weights/program from a file.
     *
     * @param path Path to the model file.
     * @return true if loading succeeded.
     */
    virtual bool load(std::filesystem::path const & path) = 0;

    /**
     * @brief Load one or more named submodels/methods from a model archive.
     *
     * Multi-entry `.pt2` packages (built with `torch._inductor.package.package_aoti`)
     * and multi-method `.pt` TorchScript archives can bundle several named entrypoints
     * (e.g. `"encode_image"`, `"encode_memory"`, `"decode"`) without a default `"model"`
     * entry.
     *
     * @param path Path to the model archive.
     * @param entry_names Non-empty list of non-empty entry/method names that must all exist.
     * @return true if all requested entries were loaded; false otherwise.
     */
    virtual bool loadEntries(std::filesystem::path const & path,
                             std::vector<std::string> const & entry_names) {
        if (entry_names.size() == 1 &&
            (entry_names[0] == "model" || entry_names[0] == "forward")) {
            return load(path);
        }
        return false;
    }

    /**
     * @brief Whether a model is loaded and ready for execution.
     */
    [[nodiscard]] virtual bool isLoaded() const = 0;

    /**
     * @brief Get the path of the currently loaded model.
     */
    [[nodiscard]] virtual std::filesystem::path loadedPath() const = 0;

    /**
     * @brief Whether a named method or submodel entry is loaded and callable.
     *
     * @param method_name Entry/method name (empty or `"forward"` queries the default forward entry).
     */
    [[nodiscard]] virtual bool hasMethod(std::string const & method_name) const {
        return isLoaded() &&
               (method_name.empty() || method_name == "forward" || method_name == "model");
    }

    /**
     * @brief Query string key-value metadata for the default loaded entry.
     */
    [[nodiscard]] std::unordered_map<std::string, std::string>
    metadata() const {
        return metadata(std::string{});
    }

    /**
     * @brief Query string key-value metadata embedded in the loaded package.
     *
     * For `.pt2` packages this returns `aot_inductor.metadata` from
     * `AOTIModelPackageLoader::get_metadata()`. For `.pt` archives this returns
     * key-value pairs from an optional `"metadata.json"` extra file.
     *
     * @param method_name Submodel/method name; empty queries the default loaded entry.
     * @return Metadata map, or empty if unloaded, unsupported, or method_name is unknown.
     */
    [[nodiscard]] virtual std::unordered_map<std::string, std::string>
    metadata(std::string const & method_name) const {
        (void) method_name;
        return {};
    }

    /**
     * @brief Execute the default method (typically "forward") with ordered inputs.
     *
     * All tensors are `at::Tensor` (libtorch) — the common currency
     * across all backends.
     *
     * @param inputs Ordered vector of input tensors.
     * @return Ordered vector of output tensors.
     * @throws std::runtime_error if the model is not loaded or execution fails.
     */
    [[nodiscard]] virtual std::vector<at::Tensor>
    execute(std::vector<at::Tensor> const & inputs) = 0;

    /**
     * @brief Execute a named method with ordered inputs.
     *
     * Not all backends support multiple methods. Backends that don't should
     * ignore the method_name and execute the default model.
     *
     * @param method_name Name of the method to execute (e.g. "forward", "encode").
     * @param inputs Ordered vector of input tensors.
     * @return Ordered vector of output tensors.
     * @throws std::runtime_error if the model is not loaded or execution fails.
     */
    [[nodiscard]] virtual std::vector<at::Tensor>
    execute(std::string const & method_name,
            std::vector<at::Tensor> const & inputs) = 0;

    // Non-copyable (subclasses own heavyweight resources)
    InferenceBackend(InferenceBackend const &) = delete;
    InferenceBackend & operator=(InferenceBackend const &) = delete;

protected:
    InferenceBackend() = default;
    InferenceBackend(InferenceBackend &&) = default;
    InferenceBackend & operator=(InferenceBackend &&) = default;
};

}// namespace dl

#endif// NEURALYZER_INFERENCE_BACKEND_HPP
