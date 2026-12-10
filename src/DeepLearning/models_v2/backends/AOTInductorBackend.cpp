/**
 * @file AOTInductorBackend.cpp
 * @brief Implementation of the AOT Inductor inference backend.
 */

#include "AOTInductorBackend.hpp"

#include "device/DeviceManager.hpp"

#include <torch/csrc/inductor/aoti_package/model_package_loader.h>

#include <algorithm>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace dl {

// ---------------------------------------------------------------------------
// PIMPL
// ---------------------------------------------------------------------------
struct AOTInductorBackend::Impl {
    std::unordered_map<std::string, std::unique_ptr<torch::inductor::AOTIModelPackageLoader>>
            loaders;
    std::string default_entry;
    std::filesystem::path loaded_path;

    void clear() {
        loaders.clear();
        default_entry.clear();
        loaded_path.clear();
    }
};

namespace {

[[nodiscard]] c10::DeviceIndex resolveAotiDeviceIndex() {
    c10::DeviceIndex device_idx = -1;
    if (dl::DeviceManager::cudaAvailable()) {
        auto const dev = dl::DeviceManager::instance().device();
        if (dev.is_cuda()) {
            device_idx = dev.has_index()
                                 ? dev.index()
                                 : static_cast<c10::DeviceIndex>(0);
        }
    }
    return device_idx;
}

[[nodiscard]] std::string resolveEntryName(
        std::unordered_map<
                std::string,
                std::unique_ptr<torch::inductor::AOTIModelPackageLoader>> const & loaders,
        std::string const & method_name) {
    if (loaders.contains(method_name)) {
        return method_name;
    }
    if ((method_name.empty() || method_name == "forward") &&
        loaders.contains("model")) {
        return "model";
    }
    return {};
}

}// namespace

// ---------------------------------------------------------------------------
// Construction / destruction / move
// ---------------------------------------------------------------------------
AOTInductorBackend::AOTInductorBackend()
    : _impl(std::make_unique<Impl>()) {
}

AOTInductorBackend::~AOTInductorBackend() = default;
AOTInductorBackend::AOTInductorBackend(AOTInductorBackend &&) noexcept = default;
AOTInductorBackend & AOTInductorBackend::operator=(AOTInductorBackend &&) noexcept = default;

// ---------------------------------------------------------------------------
// Metadata
// ---------------------------------------------------------------------------
std::string AOTInductorBackend::name() const { return "AOTInductor"; }
BackendType AOTInductorBackend::type() const { return BackendType::AOTInductor; }
std::string AOTInductorBackend::fileExtension() const { return ".pt2"; }

// ---------------------------------------------------------------------------
// load / loadEntries
// ---------------------------------------------------------------------------
bool AOTInductorBackend::load(std::filesystem::path const & path) {
    return loadEntries(path, {"model"});
}

bool AOTInductorBackend::loadEntries(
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

    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) {
        std::cerr << "[AOTInductorBackend] File not found or not a regular file: "
                  << path << "\n";
        _impl->clear();
        return false;
    }

    try {
        c10::DeviceIndex const device_idx = resolveAotiDeviceIndex();

        std::unordered_map<
                std::string,
                std::unique_ptr<torch::inductor::AOTIModelPackageLoader>>
                new_loaders;
        new_loaders.reserve(entry_names.size());

        for (auto const & entry_name: entry_names) {
            if (new_loaders.contains(entry_name)) {
                continue;
            }
            new_loaders.emplace(
                    entry_name,
                    std::make_unique<torch::inductor::AOTIModelPackageLoader>(
                            path.string(),
                            /*model_name=*/entry_name,
                            /*run_single_threaded=*/false,
                            /*num_runners=*/2,
                            device_idx));
        }

        _impl->loaders = std::move(new_loaders);
        _impl->default_entry = entry_names.front();
        _impl->loaded_path = path;
        return true;

    } catch (c10::Error const & e) {
        std::cerr << "[AOTInductorBackend] c10 error loading " << path
                  << ": " << e.what() << "\n";
        _impl->clear();
        return false;
    } catch (std::exception const & e) {
        std::cerr << "[AOTInductorBackend] Exception loading " << path
                  << ": " << e.what() << "\n";
        _impl->clear();
        return false;
    }
}

// ---------------------------------------------------------------------------
// isLoaded / loadedPath / hasMethod / metadata
// ---------------------------------------------------------------------------
bool AOTInductorBackend::isLoaded() const {
    return !_impl->loaders.empty();
}

std::filesystem::path AOTInductorBackend::loadedPath() const {
    return _impl->loaded_path;
}

bool AOTInductorBackend::hasMethod(std::string const & method_name) const {
    if (!isLoaded()) {
        return false;
    }
    return !resolveEntryName(_impl->loaders, method_name).empty();
}

std::unordered_map<std::string, std::string>
AOTInductorBackend::metadata(std::string const & method_name) const {
    if (!isLoaded()) {
        return {};
    }

    if (method_name.empty()) {
        auto const it = _impl->loaders.find(_impl->default_entry);
        if (it != _impl->loaders.end() && it->second != nullptr) {
            return it->second->get_metadata();
        }
        return {};
    }

    auto const resolved = resolveEntryName(_impl->loaders, method_name);
    if (resolved.empty()) {
        return {};
    }
    auto const it = _impl->loaders.find(resolved);
    if (it != _impl->loaders.end() && it->second != nullptr) {
        return it->second->get_metadata();
    }
    return {};
}

// ---------------------------------------------------------------------------
// execute (default method)
// ---------------------------------------------------------------------------
std::vector<at::Tensor>
AOTInductorBackend::execute(std::vector<at::Tensor> const & inputs) {
    return execute("forward", inputs);
}

// ---------------------------------------------------------------------------
// execute (named method / submodel entry)
// ---------------------------------------------------------------------------
std::vector<at::Tensor>
AOTInductorBackend::execute(std::string const & method_name,
                            std::vector<at::Tensor> const & inputs) {
    if (!isLoaded()) {
        throw std::runtime_error("[AOTInductorBackend] No model loaded");
    }

    auto const resolved = resolveEntryName(_impl->loaders, method_name);
    if (resolved.empty()) {
        throw std::runtime_error(
                "[AOTInductorBackend] Requested entry '" + method_name +
                "' is not loaded in " + _impl->loaded_path.string());
    }

    auto & loader = *_impl->loaders.at(resolved);
    auto & dm = DeviceManager::instance();

    // Move inputs to the active device and enforce contiguous layout for AOTI
    std::vector<at::Tensor> device_inputs;
    device_inputs.reserve(inputs.size());
    for (auto const & t: inputs) {
        device_inputs.push_back(dm.toDevice(t).contiguous());
    }

    try {
        return loader.run(device_inputs);

    } catch (c10::Error const & e) {
        std::ostringstream oss;
        oss << "[AOTInductorBackend] Execution of entry '" << resolved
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
