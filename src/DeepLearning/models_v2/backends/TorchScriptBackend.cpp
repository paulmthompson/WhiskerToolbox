/**
 * @file TorchScriptBackend.cpp
 * @brief Implementation of the TorchScript inference backend.
 */

#include "TorchScriptBackend.hpp"

#include "device/DeviceManager.hpp"

#include <nlohmann/json.hpp>
#include <torch/script.h>

#include <algorithm>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <unordered_map>
#include <utility>

namespace dl {

// ---------------------------------------------------------------------------
// Helper: extract tensors from a JIT IValue (handles single tensor or tuple)
// ---------------------------------------------------------------------------
namespace {

/**
 * @brief Extract tensors from a JIT IValue (single tensor, tuple, or tensor list).
 */
std::vector<at::Tensor> iValueToTensors(torch::jit::IValue const & value) {
    std::vector<at::Tensor> result;

    if (value.isTensor()) {
        result.push_back(value.toTensor());
    } else if (value.isTuple()) {
        auto const & elements = value.toTuple()->elements();
        result.reserve(elements.size());
        for (auto const & elem: elements) {
            if (elem.isTensor()) {
                result.push_back(elem.toTensor());
            }
        }
    } else if (value.isTensorList()) {
        auto const list = value.toTensorList();
        result.reserve(list.size());
        for (auto const & t: list) {
            result.push_back(t);
        }
    }

    return result;
}

[[nodiscard]] std::string normalizeJitMethodName(std::string const & method_name) {
    if (method_name.empty() || method_name == "model") {
        return "forward";
    }
    return method_name;
}

[[nodiscard]] std::unordered_map<std::string, std::string>
parseMetadataJson(std::string const & raw_json) {
    std::unordered_map<std::string, std::string> out;
    if (raw_json.empty()) {
        return out;
    }

    auto const parsed = nlohmann::json::parse(
            raw_json, /*cb=*/nullptr, /*allow_exceptions=*/false);
    if (!parsed.is_object()) {
        return out;
    }

    for (auto const & [key, val]: parsed.items()) {
        if (val.is_string()) {
            out.emplace(key, val.get<std::string>());
        } else {
            out.emplace(key, val.dump());
        }
    }
    return out;
}

}// anonymous namespace

// ---------------------------------------------------------------------------
// PIMPL
// ---------------------------------------------------------------------------
struct TorchScriptBackend::Impl {
    torch::jit::Module module;
    std::unordered_map<std::string, std::string> metadata;
    std::filesystem::path loaded_path;
    bool is_loaded = false;

    void clear() {
        module = torch::jit::Module{};
        metadata.clear();
        loaded_path.clear();
        is_loaded = false;
    }
};

// ---------------------------------------------------------------------------
// Construction / destruction / move
// ---------------------------------------------------------------------------
TorchScriptBackend::TorchScriptBackend()
    : _impl(std::make_unique<Impl>()) {
}

TorchScriptBackend::~TorchScriptBackend() = default;
TorchScriptBackend::TorchScriptBackend(TorchScriptBackend &&) noexcept = default;
TorchScriptBackend & TorchScriptBackend::operator=(TorchScriptBackend &&) noexcept = default;

// ---------------------------------------------------------------------------
// Metadata
// ---------------------------------------------------------------------------
std::string TorchScriptBackend::name() const { return "TorchScript"; }
BackendType TorchScriptBackend::type() const { return BackendType::TorchScript; }
std::string TorchScriptBackend::fileExtension() const { return ".pt"; }

// ---------------------------------------------------------------------------
// load / loadEntries
// ---------------------------------------------------------------------------
bool TorchScriptBackend::load(std::filesystem::path const & path) {
    try {
        auto & dm = DeviceManager::instance();
        torch::jit::ExtraFilesMap extra_files{{"metadata.json", ""}};
        auto module = torch::jit::load(path.string(), dm.device(), extra_files);
        module.to(dm.device());
        module.eval();

        _impl->module = std::move(module);
        _impl->metadata = parseMetadataJson(extra_files["metadata.json"]);
        _impl->loaded_path = path;
        _impl->is_loaded = true;
        return true;

    } catch (c10::Error const & e) {
        std::cerr << "[TorchScriptBackend] c10 error loading " << path
                  << ": " << e.what() << "\n";
        _impl->clear();
        return false;
    } catch (std::exception const & e) {
        std::cerr << "[TorchScriptBackend] Exception loading " << path
                  << ": " << e.what() << "\n";
        _impl->clear();
        return false;
    }
}

bool TorchScriptBackend::loadEntries(
        std::filesystem::path const & path,
        std::vector<std::string> const & entry_names) {
    if (entry_names.empty()) {
        _impl->clear();
        return false;
    }
    if (std::ranges::any_of(entry_names, [](auto const & name) { return name.empty(); })) {
        _impl->clear();
        return false;
    }

    if (!load(path)) {
        return false;
    }

    if (!std::ranges::all_of(entry_names, [this](auto const & name) { return hasMethod(name); })) {
        _impl->clear();
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// isLoaded / loadedPath / hasMethod / metadata
// ---------------------------------------------------------------------------
bool TorchScriptBackend::isLoaded() const {
    return _impl->is_loaded;
}

std::filesystem::path TorchScriptBackend::loadedPath() const {
    return _impl->loaded_path;
}

bool TorchScriptBackend::hasMethod(std::string const & method_name) const {
    if (!isLoaded()) {
        return false;
    }
    return _impl->module.find_method(normalizeJitMethodName(method_name)).has_value();
}

std::unordered_map<std::string, std::string>
TorchScriptBackend::metadata(std::string const & method_name) const {
    if (!isLoaded()) {
        return {};
    }
    if (!method_name.empty() && !hasMethod(method_name)) {
        return {};
    }
    return _impl->metadata;
}

// ---------------------------------------------------------------------------
// execute (default "forward" method)
// ---------------------------------------------------------------------------
std::vector<at::Tensor>
TorchScriptBackend::execute(std::vector<at::Tensor> const & inputs) {
    return execute("forward", inputs);
}

// ---------------------------------------------------------------------------
// execute (named method)
// ---------------------------------------------------------------------------
std::vector<at::Tensor>
TorchScriptBackend::execute(std::string const & method_name,
                            std::vector<at::Tensor> const & inputs) {
    if (!isLoaded()) {
        throw std::runtime_error("[TorchScriptBackend] No model loaded");
    }

    auto const effective_method = normalizeJitMethodName(method_name);
    auto & dm = DeviceManager::instance();

    // Convert inputs to JIT IValues on the correct device
    std::vector<torch::jit::IValue> jit_inputs;
    jit_inputs.reserve(inputs.size());
    for (auto const & t: inputs) {
        jit_inputs.emplace_back(dm.toDevice(t));
    }

    try {
        torch::jit::IValue output;
        if (effective_method == "forward") {
            output = _impl->module.forward(jit_inputs);
        } else {
            output = _impl->module.get_method(effective_method)(jit_inputs);
        }

        return iValueToTensors(output);

    } catch (c10::Error const & e) {
        std::ostringstream oss;
        oss << "[TorchScriptBackend] Execution of method '" << effective_method
            << "' failed: " << e.what() << "\n"
            << "  Number of inputs: " << inputs.size() << "\n";
        for (size_t i = 0; i < inputs.size(); ++i) {
            oss << "    Input[" << i << "]: shape=" << inputs[i].sizes()
                << ", dtype=" << inputs[i].dtype()
                << ", device=" << inputs[i].device() << "\n";
        }
        throw std::runtime_error(oss.str());
    }
}

}// namespace dl
