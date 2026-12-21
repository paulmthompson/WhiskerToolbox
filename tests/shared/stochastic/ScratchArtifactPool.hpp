/**
 * @file ScratchArtifactPool.hpp
 * @brief Ephemeral RAII `/tmp` scratch directory and `SaveData -> LoadData` artifact pool
 *
 * Manages an isolated temporary directory under `std::filesystem::temp_directory_path()` for
 * `ShadowOracle` v2 contract fuzzing (`Phase S3 Step S3c` & `Step S3d`). Tracks saved files
 * alongside their compatible `LoadData` format/type/options metadata and unconditionally
 * removes the entire scratch directory tree on destruction (`0` `/tmp` file leaks).
 */
#ifndef NEURALYZER_TESTS_SHARED_STOCHASTIC_SCRATCH_ARTIFACT_POOL_HPP
#define NEURALYZER_TESTS_SHARED_STOCHASTIC_SCRATCH_ARTIFACT_POOL_HPP

#include "DataTypeEnum/DM_DataType.hpp"

#include <cstdint>
#include <filesystem>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Neuralyzer::TestStochastic {

/**
 * @brief Metadata for one loadable scratch file inside a `ScratchArtifactPool`.
 */
struct ScratchArtifactEntry {
    std::string filepath;
    std::string format;        ///< LoaderRegistry format identifier (e.g. "csv", "uint16_length")
    std::string data_type_name;///< Canonical LoadData::data_type string (e.g. "PointData", "TimeFrame")
    DM_DataType dm_type{DM_DataType::Unknown};
    std::string load_format_options_json{};///< Matching format_options JSON for LoadData (empty = omit)
};

/**
 * @brief RAII ephemeral `/tmp` scratch directory pairing `SaveData` outputs with `LoadData` inputs.
 */
class ScratchArtifactPool {
public:
    /**
     * @brief Create an isolated `/tmp` scratch directory named with @p unique_tag and optionally
     *        seed compact baseline CSV/binary artifacts so step-0 `LoadData` calls have valid inputs.
     */
    explicit ScratchArtifactPool(std::string_view unique_tag, bool seed_baseline = true);

    ~ScratchArtifactPool();

    ScratchArtifactPool(ScratchArtifactPool const &) = delete;
    ScratchArtifactPool & operator=(ScratchArtifactPool const &) = delete;
    ScratchArtifactPool(ScratchArtifactPool &&) noexcept = default;
    ScratchArtifactPool & operator=(ScratchArtifactPool &&) noexcept = default;

    /// Root temporary directory owned by this pool (removed recursively by destructor).
    [[nodiscard]] std::filesystem::path const & rootDir() const noexcept { return _root_dir; }

    /// Explicitly remove the owned scratch directory tree (safe to call multiple times).
    void cleanup() noexcept;

    /// All currently loadable scratch artifacts in this pool.
    [[nodiscard]] std::span<ScratchArtifactEntry const> artifacts() const noexcept {
        return _artifacts;
    }

    /// Look up a recorded loadable artifact by exact `filepath` (`nullptr` if unknown).
    [[nodiscard]] ScratchArtifactEntry const * findByPath(std::string_view filepath) const noexcept;

    /// Allocate a fresh `.csv` save path inside `rootDir()` (or occasionally reuse an existing
    /// path of the same `dm_type` to exercise `SaveData::backup_existing`).
    [[nodiscard]] std::string allocateSavePath(
            DM_DataType dm_type,
            std::uint64_t & serial,
            std::mt19937_64 & rng) const;

    /// Return a path inside `rootDir()` guaranteed not to exist on disk (for negative fault tests).
    [[nodiscard]] std::string nonexistentPath(std::uint64_t & serial) const;

    /// Record a successful `SaveData` output file into the pool when non-empty and load-compatible.
    void recordSavedArtifact(
            std::string const & filepath,
            std::string const & format,
            DM_DataType dm_type,
            bool container_has_rows);

    /// Return compatible `SaveData::format_options` JSON string for @p dm_type (empty = default `{}`).
    [[nodiscard]] static std::string saveFormatOptionsJsonFor(DM_DataType dm_type);

    /// Return canonical `LoadData::data_type` string for @p dm_type (empty if unsupported).
    [[nodiscard]] static std::string canonicalDataTypeName(DM_DataType dm_type);

    /// Return compatible `LoadData::format_options` JSON string matching default CSV save output.
    [[nodiscard]] static std::string loadFormatOptionsJsonFor(DM_DataType dm_type);

private:
    void _seedBaselineArtifacts();

    std::filesystem::path _root_dir;
    std::vector<ScratchArtifactEntry> _artifacts;
};

}// namespace Neuralyzer::TestStochastic

#endif// NEURALYZER_TESTS_SHARED_STOCHASTIC_SCRATCH_ARTIFACT_POOL_HPP
