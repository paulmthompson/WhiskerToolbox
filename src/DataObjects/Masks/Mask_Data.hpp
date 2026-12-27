#ifndef MASK_DATA_HPP
#define MASK_DATA_HPP

#include "CoreGeometry/ImageSize.hpp"
#include "CoreGeometry/masks.hpp"
#include "CoreGeometry/points.hpp"
#include "Entity/EntityRegistry.hpp"
#include "Entity/EntityTypes.hpp"
#include "Observer/Observer_Data.hpp"
#include "RaggedTimeSeries/SpatialRaggedTimeSeries.hpp"
#include "TimeFrame/TimeFrame.hpp"
#include "TimeFrame/interval_data.hpp"
#include "TypeTraits/DataTypeTraits.hpp"

#include <cstddef>
#include <map>
#include <optional>
#include <ranges>
#include <span>
#include <unordered_set>
#include <vector>

template<>
struct RaggedElementTraits<Mask2D> {
    static constexpr DM_DataType dm_data_type = DM_DataType::Mask;
    static constexpr bool has_entity_kind = true;
    static constexpr EntityKind entity_kind = EntityKind::MaskEntity;
};

extern template class OwningRaggedStorage<Mask2D>;
extern template class ViewRaggedStorage<Mask2D>;
extern template class RaggedStorageWrapper<Mask2D>;
extern template class RaggedTimeSeries<Mask2D>;
extern template class RaggedTimeSeriesView<Mask2D>;
extern template class SpatialRaggedTimeSeries<Mask2D>;

/**
 * @brief The MaskData class
 *
 * MaskData is used for 2D data where the collection of 2D points has *no* order
 * Compare to LineData where the collection of 2D points has an order
 *
 */
class MaskData : public SpatialRaggedTimeSeries<Mask2D> {
public:
    // ========== Type Traits ==========
    /**
     * @brief Type traits for MaskData
     * 
     * Defines compile-time properties of MaskData for use in generic algorithms
     * and the transformation system.
     */
    struct DataTraits : Neuralyzer::TypeTraits::DataTypeTraitsBase<MaskData, Mask2D> {
        static constexpr std::string_view type_name{"MaskData"};
        static constexpr DM_DataType dm_data_type = DM_DataType::Mask;
        static constexpr bool is_ragged = true;
        static constexpr bool is_temporal = true;
        static constexpr bool has_entity_ids = true;
        static constexpr bool is_spatial = true;
    };

    // ========== Constructors ==========
    MaskData() = default;

    // Inherit range constructor from base class for view-based construction
    using SpatialRaggedTimeSeries<Mask2D>::SpatialRaggedTimeSeries;

    /**
     * @brief Create a scoped unbound builder for zero-copy 1-by-1 `MaskData` construction.
     */
    [[nodiscard]] static RaggedTimeSeriesBuilder<MaskData> builder() {
        return createBuilder<MaskData>();
    }

    // ========== Image Size ==========
    /**
     * @brief Change the size of the canvas the mask belongs to
     *
     * This will scale all mask in the data structure by the ratio of the
     * new size to the old size.
     *
     * @param image_size
     */
    void changeImageSize(ImageSize const & image_size);
};

using MaskDataView = RaggedTimeSeriesView<Mask2D>;

#endif// MASK_DATA_HPP
