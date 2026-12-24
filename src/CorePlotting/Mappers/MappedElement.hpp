/**
 * @file MappedElement.hpp
 * @brief World-space mapped geometric primitives yielded by `CorePlotting` mappers.
 *
 * Defines lightweight value types (`MappedElement`, `IndexedMappedElement`, `MappedRectElement`,
 * `MappedVertex`, `MappedAnalogVertex`) separating plotted float world coordinates from entity
 * identifiers and exact 64-bit `ClockTicks` sample timestamps. Carrying `ClockTicks` alongside
 * view-relative float `x` allows downstream gap segmentation to stay bit-exact above $2^{24}$ ticks
 * without widening GPU vertex coordinates to `double`.
 *
 * @note Pure Tier-2 plotting data types: independent of rendering backends, Qt widgets, and
 *       container storage ownership.
 */
#ifndef COREPLOTTING_MAPPERS_MAPPEDELEMENT_HPP
#define COREPLOTTING_MAPPERS_MAPPEDELEMENT_HPP

#include "Entity/EntityTypes.hpp"
#include "TimeFrame/ClockTicks.hpp"

#include <glm/glm.hpp>

#include <cstddef>

namespace CorePlotting {

/**
 * @brief Common element type for discrete entities (events, points)
 * 
 * Yielded by mappers when transforming discrete data sources.
 * Contains world-space coordinates and entity identification.
 * 
 * @note X and Y coordinates are in world space after layout transforms
 *       have been applied by the mapper.
 */
struct MappedElement {
    float x;           ///< X position in world space
    float y;           ///< Y position in world space
    EntityId entity_id;///< Entity identifier for hit testing

    MappedElement() = default;

    MappedElement(float x_, float y_, EntityId id)
        : x(x_),
          y(y_),
          entity_id(id) {}

    /**
     * @brief Convert to glm::vec2 for direct use with rendering
     */
    [[nodiscard]] glm::vec2 position() const {
        return {x, y};
    }
};

/**
 * @brief Mapped point-cloud element carrying an explicit 0-based source point index
 *        alongside an optional real EntityId (`EntityId{0}` when the point has no direct entity).
 *
 * Decouples positional point-array indexing (used by multi-batch feature/group coloring
 * and point-index proximity hit-testing) from true `EntityId` identity handles.
 */
struct IndexedMappedElement {
    float x{0.0f};             ///< X position in world space
    float y{0.0f};             ///< Y position in world space
    std::size_t point_index{0};///< 0-based index into the source point array
    EntityId entity_id{0};     ///< Real EntityId handle, or EntityId{0} when unmapped

    IndexedMappedElement() = default;

    IndexedMappedElement(float x_, float y_, std::size_t idx, EntityId id = EntityId{0})
        : x(x_),
          y(y_),
          point_index(idx),
          entity_id(id) {}

    [[nodiscard]] glm::vec2 position() const {
        return {x, y};
    }
};

/**
 * @brief Element type for rectangles (intervals)
 * 
 * Yielded by mappers when transforming interval-based data sources.
 * Contains world-space bounds and entity identification.
 */
struct MappedRectElement {
    float x;           ///< Left edge X position in world space
    float y;           ///< Bottom edge Y position in world space
    float width;       ///< Width in world space
    float height;      ///< Height in world space
    EntityId entity_id;///< Entity identifier for hit testing

    MappedRectElement() = default;

    MappedRectElement(float x_, float y_, float w, float h, EntityId id)
        : x(x_),
          y(y_),
          width(w),
          height(h),
          entity_id(id) {}

    /**
     * @brief Get bounds as glm::vec4 (x, y, width, height)
     * 
     * Direct compatibility with RenderableRectangleBatch::bounds format.
     */
    [[nodiscard]] glm::vec4 bounds() const {
        return {x, y, width, height};
    }

    /**
     * @brief Get center position
     */
    [[nodiscard]] glm::vec2 center() const {
        return {x + width / 2.0f, y + height / 2.0f};
    }
};

/**
 * @brief Single vertex in a polyline (analog series, line data)
 * 
 * Yields world-space coordinates for line rendering.
 * Note: EntityId is typically per-line, not per-vertex, so it's tracked
 * at the MappedLineView level rather than per-vertex.
 */
struct MappedVertex {
    float x;///< X position in world space
    float y;///< Y position in world space

    MappedVertex() = default;

    MappedVertex(float x_, float y_)
        : x(x_),
          y(y_) {}

    /**
     * @brief Convert to glm::vec2 for direct use with rendering
     */
    [[nodiscard]] glm::vec2 position() const {
        return {x, y};
    }
};

/**
 * @brief Analog vertex carrying an exact 64-bit physical timestamp for gap detection.
 *
 * Separates plotted float coordinates (`x`, `y`, typically view-relative for float precision)
 * from the lossless 64-bit `ClockTicks` sample timestamp (`clock_time`) used to detect
 * physical temporal discontinuities without float rounding above $2^{24}$ ticks.
 */
struct MappedAnalogVertex {
    float x{0.0f};           ///< Plotted world-space X (view-relative for float precision)
    float y{0.0f};           ///< Layout-transformed Y value
    ClockTicks clock_time{0};///< Exact 64-bit physical timestamp for lossless ClockTicks gap checks

    MappedAnalogVertex() = default;
    MappedAnalogVertex(float x_, float y_, ClockTicks t_)
        : x(x_),
          y(y_),
          clock_time(t_) {}

    /// Convert to basic MappedVertex (drops clock_time)
    [[nodiscard]] MappedVertex toVertex() const noexcept {
        return MappedVertex{x, y};
    }
};

}// namespace CorePlotting

#endif// COREPLOTTING_MAPPERS_MAPPEDELEMENT_HPP
