/**
 * @file ParquetFormatLoader.hpp
 * @brief Format-centric IFormatLoader implementation for Apache Parquet files.
 */
#ifndef PARQUET_FORMAT_LOADER_HPP
#define PARQUET_FORMAT_LOADER_HPP

#include "../../core/IFormatLoader.hpp"

/**
 * @brief Apache Parquet format loader and saver.
 *
 * Supports:
 * - DM_DataType::Analog (AnalogTimeSeries)
 * - DM_DataType::Points (PointData)
 * - DM_DataType::Tensor (2D & 3D TensorData)
 */
class ParquetFormatLoader : public IFormatLoader {
public:
    ParquetFormatLoader() = default;
    ~ParquetFormatLoader() override = default;

    /**
     * @brief Load data from a .parquet file.
     */
    LoadResult load(std::string const & filepath,
                    DM_DataType dataType,
                    nlohmann::json const & config) const override;

    /**
     * @brief Atomically save data to a .parquet file.
     */
    LoadResult save(std::string const & filepath,
                    DM_DataType dataType,
                    nlohmann::json const & config,
                    void const * data) const override;

    /**
     * @brief Check if this loader supports the format/dataType combination.
     */
    bool supportsFormat(std::string const & format, DM_DataType dataType) const override;

    /**
     * @brief Return metadata for all Parquet load operations supported.
     */
    std::vector<LoaderInfo> getLoaderInfo() const override;

    /**
     * @brief Return metadata for all Parquet save operations supported.
     */
    std::vector<SaverInfo> getSaverInfo() const override;

    /**
     * @brief Get loader name for logging.
     */
    std::string getLoaderName() const override;

    /**
     * @brief Dry-run validate a Parquet load config without opening any files.
     */
    [[nodiscard]] std::optional<std::string> validateLoadConfig(
            std::string const & format,
            DM_DataType dataType,
            nlohmann::json const & config) const override;

    /**
     * @brief Dry-run validate a Parquet save config without creating any files.
     */
    [[nodiscard]] std::optional<std::string> validateSaveConfig(
            std::string const & format,
            DM_DataType dataType,
            nlohmann::json const & config) const override;

private:
    static LoadResult loadAnalogParquet(std::string const & filepath,
                                        nlohmann::json const & config);
    static LoadResult loadPointParquet(std::string const & filepath,
                                       nlohmann::json const & config);
    static LoadResult loadTensorParquet(std::string const & filepath,
                                        nlohmann::json const & config);
    static LoadResult saveAnalogParquet(std::string const & filepath,
                                        nlohmann::json const & config,
                                        void const * data);
    static LoadResult savePointParquet(std::string const & filepath,
                                       nlohmann::json const & config,
                                       void const * data);
    static LoadResult saveTensorParquet(std::string const & filepath,
                                        nlohmann::json const & config,
                                        void const * data);
};

#endif// PARQUET_FORMAT_LOADER_HPP
