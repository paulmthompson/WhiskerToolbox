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

}// namespace

ScratchArtifactPool::ScratchArtifactPool(std::string_view unique_tag, bool seed_baseline) {
    std::uint64_t const instance_id =
            g_scratch_pool_instance_counter.fetch_add(1ULL, std::memory_order_relaxed) + 1ULL;
    std::string dir_name = "wt_scratch_";
    dir_name.append(unique_tag);
    dir_name.append("_p");
    dir_name.append(std::to_string(currentProcessId()));
    dir_name.push_back('_');
    dir_name.append(std::to_string(instance_id));

    std::error_code ec;
    _root_dir = std::filesystem::temp_directory_path(ec) / dir_name;
    if (ec) {
        _root_dir = std::filesystem::path("/tmp") / dir_name;
        ec.clear();
    }
    std::filesystem::create_directories(_root_dir, ec);

    if (seed_baseline) {
        _seedBaselineArtifacts();
    }
}

ScratchArtifactPool::~ScratchArtifactPool() {
    cleanup();
}

ScratchArtifactPool::ScratchArtifactPool(ScratchArtifactPool && other) noexcept
    : _root_dir(std::move(other._root_dir)),
      _artifacts(std::move(other._artifacts)) {
    other._root_dir.clear();
    other._artifacts.clear();
}

ScratchArtifactPool & ScratchArtifactPool::operator=(ScratchArtifactPool && other) noexcept {
    if (this != &other) {
        cleanup();
        _root_dir = std::move(other._root_dir);
        _artifacts = std::move(other._artifacts);
        other._root_dir.clear();
        other._artifacts.clear();
    }
    return *this;
}

void ScratchArtifactPool::cleanup() noexcept {
    if (!_root_dir.empty()) {
        std::error_code ec;
        std::filesystem::remove_all(_root_dir, ec);
        _root_dir.clear();
    }
    _artifacts.clear();
}

void ScratchArtifactPool::_seedBaselineArtifacts() {
    // 1. Compact baseline PointData CSV (comma-delimited, headerless)
    auto const pts_path = _root_dir / "seed_points.csv";
    {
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
    {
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
}

ScratchArtifactEntry const * ScratchArtifactPool::findByPath(
        std::string_view filepath) const noexcept {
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
    if ((rng() % 3ULL) == 0ULL) {
        std::vector<ScratchArtifactEntry const *> same_type;
        for (ScratchArtifactEntry const & entry: _artifacts) {
            if (entry.dm_type == dm_type && entry.format == "csv") {
                same_type.push_back(&entry);
            }
        }
        if (!same_type.empty()) {
            return same_type[randomIndex(rng, same_type.size())]->filepath;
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
