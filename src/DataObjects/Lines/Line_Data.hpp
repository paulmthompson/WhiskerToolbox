#ifndef LINE_DATA_HPP
#define LINE_DATA_HPP

#include "CoreGeometry/ImageSize.hpp"
#include "CoreGeometry/lines.hpp"
#include "CoreGeometry/points.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Entity/EntityTypes.hpp"
#include "Observer/Observer_Data.hpp"
#include "RaggedTimeSeries/SpatialRaggedTimeSeries.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/interval_data.hpp"
#include "TypeTraits/DataTypeTraits.hpp"

#include <cstddef>
#include <functional>
#include <map>
#include <ranges>
#include <vector>

template<>
struct RaggedElementTraits<Line2D> {
    static constexpr DM_DataType dm_data_type = DM_DataType::Line;
    static constexpr bool has_entity_kind = true;
    static constexpr EntityKind entity_kind = EntityKind::LineEntity;
};

extern template class OwningRaggedStorage<Line2D>;
extern template class ViewRaggedStorage<Line2D>;
extern template class RaggedStorageWrapper<Line2D>;
extern template class RaggedTimeSeries<Line2D>;
extern template class RaggedTimeSeriesView<Line2D>;
extern template class SpatialRaggedTimeSeries<Line2D>;

/*
 * @brief LineData
 *
 * LineData is used for storing 2D lines
 * Line data implies that the elements in the line have an order
 * Compare to MaskData where the elements in the mask have no order
 */
class LineData : public SpatialRaggedTimeSeries<Line2D> {
public:
    // ========== Type Traits ==========
    /**
     * @brief Type traits for LineData
     * 
     * Defines compile-time properties of LineData for use in generic algorithms
     * and the transformation system.
     */
    struct DataTraits : Neuralyzer::TypeTraits::DataTypeTraitsBase<LineData, Line2D> {
        static constexpr std::string_view type_name{"LineData"};
        static constexpr DM_DataType dm_data_type = DM_DataType::Line;
        static constexpr bool is_ragged = true;
        static constexpr bool is_temporal = true;
        static constexpr bool has_entity_ids = true;
        static constexpr bool is_spatial = true;
    };

    // ========== Constructors ==========
    /**
     * @brief Default constructor
     * 
     * This constructor creates an empty LineData with no data
     */
    LineData() = default;

    /**
     * @brief Constructor with data
     * 
     * This constructor creates a LineData with the given data
     * 
     * @param data The data to initialize the LineData with
     */
    explicit LineData(std::map<TimeFrameIndex, std::vector<Line2D>> const & data);

    // Inherit range constructor from base class for view-based construction
    using SpatialRaggedTimeSeries<Line2D>::SpatialRaggedTimeSeries;

    /**
     * @brief Create a scoped unbound builder for zero-copy 1-by-1 `LineData` construction.
     */
    [[nodiscard]] static RaggedTimeSeriesBuilder<LineData> builder() {
        return createBuilder<LineData>();
    }

    // ========== Image Size ==========

    /**
     * @brief Change the size of the canvas the line belongs to
     *
     * This will scale all lines in the data structure by the ratio of the
     * new size to the old size.
     *
     * @param image_size
     */
    void changeImageSize(ImageSize const & image_size);
};

using LineDataView = RaggedTimeSeriesView<Line2D>;

#endif// LINE_DATA_HPP
