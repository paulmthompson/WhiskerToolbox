/**
 * @file ScratchArtifactPool.cpp
 * @brief Implementation of RAII `/tmp` ScratchArtifactPool for SaveData <-> LoadData fuzzing
 */
#include "stochastic/ScratchArtifactPool.hpp"

#include "stochastic/FuzzRng.hpp"

#include <algorithm>
#include <atomic>
#include <fstream>
#include <numeric>
#include <ranges>
#include <utility>

#if defined(_WIN32)
#include <process.h>
#else
#include <unistd.h>
#endif

namespace Neuralyzer::TestStochastic {

namespace {

std::atomic<std::uint64_t> g_scratch_pool_instance_counter{0ULL};

[[nodiscard]] std::uint64_t currentProcessId() noexcept {
#if defined(_WIN32)
    return static_cast<std::uint64_t>(_getpid());
#else
    return static_cast<std::uint64_t>(::getpid());
#endif
}

[[nodiscard]] std::filesystem::path const & cachedTempBaseDir() {
    static std::filesystem::path const base_dir = []() {
        std::error_code ec;
        auto p = std::filesystem::temp_directory_path(ec);
        if (ec || p.empty()) {
            return std::filesystem::path("/tmp");
        }
        return p;
    }();
    return base_dir;
}

}// namespace

ScratchArtifactPool::ScratchArtifactPool(std::string_view unique_tag, bool seed_baseline)
    : _seed_baseline(seed_baseline) {
    std::uint64_t const instance_id =
            g_scratch_pool_instance_counter.fetch_add(1ULL, std::memory_order_relaxed) + 1ULL;
    std::string dir_name = "wt_scratch_";
    dir_name.append(unique_tag);
    dir_name.append("_p");
    dir_name.append(std::to_string(currentProcessId()));
    dir_name.push_back('_');
    dir_name.append(std::to_string(instance_id));

    _root_dir = cachedTempBaseDir() / dir_name;
}

ScratchArtifactPool::~ScratchArtifactPool() {
    cleanup();
}

ScratchArtifactPool::ScratchArtifactPool(ScratchArtifactPool && other) noexcept
    : _root_dir(std::move(other._root_dir)),
      _seed_baseline(other._seed_baseline),
      _initialized(other._initialized),
      _has_ephemeral_files(other._has_ephemeral_files),
      _baseline_modified(other._baseline_modified),
      _baseline_count(other._baseline_count),
      _artifacts(std::move(other._artifacts)) {
    other._root_dir.clear();
    other._initialized = false;
    other._has_ephemeral_files = false;
    other._baseline_modified = false;
    other._baseline_count = 0U;
    other._artifacts.clear();
}

ScratchArtifactPool & ScratchArtifactPool::operator=(ScratchArtifactPool && other) noexcept {
    if (this != &other) {
        cleanup();
        _root_dir = std::move(other._root_dir);
        _seed_baseline = other._seed_baseline;
        _initialized = other._initialized;
        _has_ephemeral_files = other._has_ephemeral_files;
        _baseline_modified = other._baseline_modified;
        _baseline_count = other._baseline_count;
        _artifacts = std::move(other._artifacts);
        other._root_dir.clear();
        other._initialized = false;
        other._has_ephemeral_files = false;
        other._baseline_modified = false;
        other._baseline_count = 0U;
        other._artifacts.clear();
    }
    return *this;
}

std::filesystem::path const & ScratchArtifactPool::rootDir() const {
    if (!_root_dir.empty()) {
        _ensureInitialized();
        _has_ephemeral_files = true;
    }
    return _root_dir;
}

std::span<ScratchArtifactEntry const> ScratchArtifactPool::artifacts() const {
    if (!_root_dir.empty()) {
        _ensureInitialized();
    }
    return _artifacts;
}

void ScratchArtifactPool::resetForNextSeed() noexcept {
    if (!_initialized || _root_dir.empty()) {
        return;
    }
    if (_has_ephemeral_files) {
        std::error_code ec;
        for (std::filesystem::directory_iterator it(_root_dir, ec), end; !ec && it != end;
             it.increment(ec)) {
            auto const name = it->path().filename();
            bool const keep_baseline =
                    _seed_baseline &&
                    ((name == "seed_clock_32.bin") ||
                     (!_baseline_modified && name == "seed_points.csv"));
            if (!keep_baseline) {
                std::error_code rm_ec;
                std::filesystem::remove_all(it->path(), rm_ec);
            }
        }
        _has_ephemeral_files = false;
    }
    if (_baseline_modified) {
        _artifacts.clear();
        _baseline_count = 0U;
        if (_seed_baseline) {
            try {
                _seedBaselineArtifacts();
                _baseline_modified = false;
            } catch (...) {
                _artifacts.clear();
                _baseline_count = 0U;
                _baseline_modified = true;
            }
        } else {
            _baseline_modified = false;
        }
    } else if (_artifacts.size() > _baseline_count) {
        _artifacts.resize(_baseline_count);
    }
}

void ScratchArtifactPool::cleanup() noexcept {
    if (_initialized && !_root_dir.empty()) {
        std::error_code ec;
        std::filesystem::remove_all(_root_dir, ec);
    }
    _root_dir.clear();
    _artifacts.clear();
    _baseline_count = 0U;
    _initialized = false;
    _has_ephemeral_files = false;
    _baseline_modified = false;
}

void ScratchArtifactPool::_ensureInitialized() const {
    if (_initialized || _root_dir.empty()) {
        return;
    }
    std::error_code ec;
    std::filesystem::create_directories(_root_dir, ec);
    _initialized = true;
    if (_seed_baseline) {
        _seedBaselineArtifacts();
    }
}

void ScratchArtifactPool::_seedBaselineArtifacts() const {
    std::error_code ec;

    // 1. Compact baseline PointData CSV (comma-delimited, headerless)
    auto const pts_path = _root_dir / "seed_points.csv";
    if (!std::filesystem::exists(pts_path, ec)) {
        std::ofstream ofs(pts_path);
        ofs << "0,1.5,2.5\n3,4.0,5.0\n6,7.5,8.5\n";
    }
    _artifacts.push_back(ScratchArtifactEntry{
            .filepath = pts_path.string(),
            .format = "csv",
            .data_type_name = "PointData",
            .dm_type = DM_DataType::Points,
            .load_format_options_json = R"({"delimiter":","})"});

    // 2. Compact 32-tick binary TimeFrame artifact ("uint16_length") so TimeFrame loads & overwrites
    //    never shrink 32-frame seeded workspace clocks
    auto const clk_path = _root_dir / "seed_clock_32.bin";
    ec.clear();
    if (!std::filesystem::exists(clk_path, ec)) {
        std::ofstream ofs(clk_path, std::ios::binary);
        std::vector<std::uint16_t> words(32U);
        std::ranges::iota(words, static_cast<std::uint16_t>(0U));
        ofs.write(
                reinterpret_cast<char const *>(words.data()),
                static_cast<std::streamsize>(words.size() * sizeof(std::uint16_t)));
    }
    _artifacts.push_back(ScratchArtifactEntry{
            .filepath = clk_path.string(),
            .format = "uint16_length",
            .data_type_name = "TimeFrame",
            .dm_type = DM_DataType::Time,
            .load_format_options_json = {}});
    _baseline_count = _artifacts.size();
}

ScratchArtifactEntry const * ScratchArtifactPool::findByPath(
        std::string_view filepath) const noexcept {
    if (!_root_dir.empty() && !_initialized) {
        try {
            _ensureInitialized();
        } catch (...) {
            return nullptr;
        }
    }
    for (ScratchArtifactEntry const & entry: _artifacts) {
        if (entry.filepath == filepath) {
            return &entry;
        }
    }
    return nullptr;
}

std::string ScratchArtifactPool::allocateSavePath(
        DM_DataType dm_type,
        std::uint64_t & serial,
        std::mt19937_64 & rng) const {
    if (!_root_dir.empty()) {
        _ensureInitialized();
        _has_ephemeral_files = true;
    }
    if ((rng() % 3ULL) == 0ULL) {
        std::vector<std::size_t> same_type_indices;
        for (std::size_t i = 0U; i < _artifacts.size(); ++i) {
            if (_artifacts[i].dm_type == dm_type && _artifacts[i].format == "csv") {
                same_type_indices.push_back(i);
            }
        }
        if (!same_type_indices.empty()) {
            std::size_t const picked = same_type_indices[randomIndex(rng, same_type_indices.size())];
            if (picked < _baseline_count) {
                _baseline_modified = true;
            }
            return _artifacts[picked].filepath;
        }
    }
    return (_root_dir / ("saved_" + std::to_string(++serial) + ".csv")).string();
}

std::string ScratchArtifactPool::nonexistentPath(std::uint64_t & serial) const {
    return (_root_dir / ("__missing_scratch_" + std::to_string(++serial) + ".bin")).string();
}

void ScratchArtifactPool::recordSavedArtifact(
        std::string const & filepath,
        std::string const & format,
        DM_DataType dm_type,
        bool container_has_rows) {
    if (filepath.empty()) {
        return;
    }
    if (!_root_dir.empty()) {
        _ensureInitialized();
        _has_ephemeral_files = true;
    }
    auto const fname = std::filesystem::path(filepath).filename();
    if (_seed_baseline && (fname == "seed_points.csv" || fname == "seed_clock_32.bin")) {
        _baseline_modified = true;
    }
    if (!container_has_rows || format != "csv") {
        std::erase_if(_artifacts, [&](ScratchArtifactEntry const & entry) {
            return entry.filepath == filepath;
        });
        return;
    }
    std::string type_name = canonicalDataTypeName(dm_type);
    if (type_name.empty()) {
        return;
    }
    std::string load_opts = loadFormatOptionsJsonFor(dm_type);

    for (ScratchArtifactEntry & existing: _artifacts) {
        if (existing.filepath == filepath) {
            existing.format = format;
            existing.data_type_name = std::move(type_name);
            existing.dm_type = dm_type;
            existing.load_format_options_json = std::move(load_opts);
            return;
        }
    }

    _artifacts.push_back(ScratchArtifactEntry{
            .filepath = filepath,
            .format = format,
            .data_type_name = std::move(type_name),
            .dm_type = dm_type,
            .load_format_options_json = std::move(load_opts)});
}

std::string ScratchArtifactPool::saveFormatOptionsJsonFor(DM_DataType dm_type) {
    switch (dm_type) {
        case DM_DataType::Points:
            return R"({"delimiter":",","has_header":false})";
        case DM_DataType::Line:
            return R"({"save_type":"single"})";
        default:
            return {};
    }
}

std::string ScratchArtifactPool::canonicalDataTypeName(DM_DataType dm_type) {
    switch (dm_type) {
        case DM_DataType::Points:
            return "PointData";
        case DM_DataType::Line:
            return "LineData";
        case DM_DataType::Mask:
            return "MaskData";
        case DM_DataType::Analog:
            return "AnalogTimeSeries";
        case DM_DataType::DigitalEvent:
            return "DigitalEventSeries";
        case DM_DataType::DigitalInterval:
            return "DigitalIntervalSeries";
        case DM_DataType::Tensor:
            return "TensorData";
        case DM_DataType::Time:
            return "TimeFrame";
        default:
            return {};
    }
}

std::string ScratchArtifactPool::loadFormatOptionsJsonFor(DM_DataType dm_type) {
    switch (dm_type) {
        case DM_DataType::Points:
            return R"({"delimiter":","})";
        case DM_DataType::Analog:
            return R"({"delimiter":",","has_header":true,"single_column_format":false,"time_column":0,"data_column":1})";
        case DM_DataType::DigitalEvent:
        case DM_DataType::DigitalInterval:
            return R"({"delimiter":",","has_header":true})";
        default:
            return {};
    }
}

}// namespace Neuralyzer::TestStochastic
