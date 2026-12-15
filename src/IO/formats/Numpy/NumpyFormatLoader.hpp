#ifndef NUMPY_FORMAT_LOADER_HPP
#define NUMPY_FORMAT_LOADER_HPP

#include "../../core/IFormatLoader.hpp"

/**
 * @brief Numpy format loader
 * 
 * This loader provides numpy (.npy) loading capability for TensorData.
 * It wraps the existing numpy loading functionality.
 */
class NumpyFormatLoader : public IFormatLoader {
public:
    NumpyFormatLoader() = default;
    ~NumpyFormatLoader() override = default;

    /**
     * @brief Load data from .npy file
     */
    LoadResult load(std::string const & filepath,
                    DM_DataType dataType,
                    nlohmann::json const & config) const override;

    /**
     * @brief Save data to .npy file
     */
    LoadResult save(std::string const & filepath,
                    DM_DataType dataType,
                    nlohmann::json const & config,
                    void const * data) const override;

    /**
     * @brief Check if this loader supports the format/dataType combination
     */
    bool supportsFormat(std::string const & format, DM_DataType dataType) const override;

    /**
     * @brief Return metadata for all load operations this loader supports
     */
    std::vector<LoaderInfo> getLoaderInfo() const override;

    /**
     * @brief Return metadata for all save operations this loader supports
     */
    std::vector<SaverInfo> getSaverInfo() const override;

    /**
     * @brief Get loader name for logging
     */
    std::string getLoaderName() const override;

    /**
     * @brief Dry-run validate a Numpy load config without opening any files
     */
    [[nodiscard]] std::optional<std::string> validateLoadConfig(
            std::string const & format,
            DM_DataType dataType,
            nlohmann::json const & config) const override;

    /**
     * @brief Dry-run validate a Numpy save config without creating any files
     */
    [[nodiscard]] std::optional<std::string> validateSaveConfig(
            std::string const & format,
            DM_DataType dataType,
            nlohmann::json const & config) const override;

private:
    /**
     * @brief Load TensorData from .npy file using existing functionality
     */
    static LoadResult loadTensorDataNumpy(std::string const & filepath,
                                          nlohmann::json const & config);
};

#endif// NUMPY_FORMAT_LOADER_HPP
