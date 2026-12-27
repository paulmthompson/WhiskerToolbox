#ifndef POINT_DATA_HPP
#define POINT_DATA_HPP

#include "CoreGeometry/ImageSize.hpp"
#include "CoreGeometry/points.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Entity/EntityTypes.hpp"
#include "Observer/Observer_Data.hpp"
#include "RaggedTimeSeries/SpatialRaggedTimeSeries.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/interval_data.hpp"
#include "TypeTraits/DataTypeTraits.hpp"

#include <map>
#include <optional>
#include <ranges>
#include <unordered_set>
#include <vector>

template<>
struct RaggedElementTraits<Point2D<float>> {
    static constexpr DM_DataType dm_data_type = DM_DataType::Points;
    static constexpr bool has_entity_kind = true;
    static constexpr EntityKind entity_kind = EntityKind::PointEntity;
};

extern template class OwningRaggedStorage<Point2D<float>>;
extern template class ViewRaggedStorage<Point2D<float>>;
extern template class RaggedStorageWrapper<Point2D<float>>;
extern template class RaggedTimeSeries<Point2D<float>>;
extern template class RaggedTimeSeriesView<Point2D<float>>;
extern template class SpatialRaggedTimeSeries<Point2D<float>>;

/**
 * @brief PointData
 *
 * PointData is used for storing 2D point collections at specific time frames.
 * Each time frame can contain multiple points, making it suitable for tracking
 * multiple features or keypoints over time.
 *
 * For example, keypoints for multiple body points could be a PointData object
 */
class PointData : public SpatialRaggedTimeSeries<Point2D<float>> {
public:
    // ========== Type Traits ==========
    /**
     * @brief Type traits for PointData
     * 
     * Defines compile-time properties of PointData for use in generic algorithms
     * and the transformation system.
     */
    struct DataTraits : Neuralyzer::TypeTraits::DataTypeTraitsBase<PointData, Point2D<float>> {
        static constexpr std::string_view type_name{"PointData"};
        static constexpr DM_DataType dm_data_type = DM_DataType::Points;
        static constexpr bool is_ragged = true;
        static constexpr bool is_temporal = true;
        static constexpr bool has_entity_ids = true;
        static constexpr bool is_spatial = true;
    };

    // ========== Constructors ==========
    /**
     * @brief Default constructor
     * 
     * This constructor creates an empty PointData with no data
     */
    PointData() = default;

    /**
     * @brief Constructor for PointData from a map of TimeFrameIndex to Point2D<float>
     * 
     * @param data Map of TimeFrameIndex to Point2D<float>
     */
    explicit PointData(std::map<TimeFrameIndex, Point2D<float>> const & data);

    /**
     * @brief Constructor for PointData from a map of TimeFrameIndex to vector of Point2D<float>
     * 
     * @param data Map of TimeFrameIndex to vector of Point2D<float>
     */
    explicit PointData(std::map<TimeFrameIndex, std::vector<Point2D<float>>> const & data);

    // Inherit range constructor from base class for view-based construction
    using SpatialRaggedTimeSeries<Point2D<float>>::SpatialRaggedTimeSeries;

    /**
     * @brief Create a scoped unbound builder for zero-copy 1-by-1 `PointData` construction.
     */
    [[nodiscard]] static RaggedTimeSeriesBuilder<PointData> builder() {
        return createBuilder<PointData>();
    }

    // ========== Image Size ==========
    /*
    Image size is used to store the size of the image that the points belong to.
    */

    /**
     * @brief Change the size of the canvas the points belong to
     *
     * This will scale all points in the data structure by the ratio of the
     * new size to the old size.
     *
     * @param image_size
     */
    void changeImageSize(ImageSize const & image_size);
};

using PointDataView = RaggedTimeSeriesView<Point2D<float>>;

#endif// POINT_DATA_HPP
