#include "SceneBuilder.hpp"

#include "CoordinateTransform/ViewState.hpp"

#include "CoreGeometry/boundingbox.hpp"
#include "SpatialIndex/QuadTree.hpp"

#include <stdexcept>

namespace CorePlotting {

SceneBuilder & SceneBuilder::setBounds(BoundingBox const & bounds) {
    _bounds = bounds;
    return *this;
}

SceneBuilder & SceneBuilder::setViewState(ViewState const & state) {
    computeMatricesFromViewState(state, _scene.view_matrix, _scene.projection_matrix);
    _has_matrices = true;
    return *this;
}

SceneBuilder & SceneBuilder::setMatrices(glm::mat4 const & view, glm::mat4 const & projection) {
    _scene.view_matrix = view;
    _scene.projection_matrix = projection;
    _has_matrices = true;
    return *this;
}

SceneBuilder & SceneBuilder::setSelectedEntities(std::unordered_set<EntityId> const & selected) {
    _selected_entities = selected;
    return *this;
}

SceneBuilder & SceneBuilder::setSelectedEntities(std::unordered_set<EntityId> && selected) {
    _selected_entities = std::move(selected);
    return *this;
}

// ============================================================================
// Low-level batch methods
// ============================================================================

SceneBuilder & SceneBuilder::addPolyLineBatch(RenderablePolyLineBatch const & batch) {
    _scene.poly_line_batches.push_back(batch);
    return *this;
}

SceneBuilder & SceneBuilder::addPolyLineBatch(RenderablePolyLineBatch && batch) {
    _scene.poly_line_batches.push_back(std::move(batch));
    return *this;
}

SceneBuilder & SceneBuilder::addGlyphBatch(RenderableGlyphBatch const & batch) {
    _scene.glyph_batches.push_back(batch);
    return *this;
}

SceneBuilder & SceneBuilder::addGlyphBatch(RenderableGlyphBatch && batch) {
    _scene.glyph_batches.push_back(std::move(batch));
    return *this;
}

SceneBuilder & SceneBuilder::addRectangleBatch(RenderableRectangleBatch const & batch) {
    _scene.rectangle_batches.push_back(batch);
    return *this;
}

SceneBuilder & SceneBuilder::addRectangleBatch(RenderableRectangleBatch && batch) {
    _scene.rectangle_batches.push_back(std::move(batch));
    return *this;
}

SceneBuilder & SceneBuilder::buildSpatialIndex(BoundingBox const & bounds) {
    // Create QuadTree with given bounds
    _scene.spatial_index = std::make_unique<QuadTree<EntityId>>(bounds);

    // Insert polyline vertices
    for (auto const & batch: _scene.poly_line_batches) {
        // Apply Model matrix to vertices for world-space positions
        glm::mat4 const & M = batch.model_matrix;

        for (size_t i = 0; i < batch.vertices.size(); i += 2) {
            float const x = batch.vertices[i];
            float const y = batch.vertices[i + 1];

            // Transform to world space
            glm::vec4 const world_pos = M * glm::vec4(x, y, 0.0f, 1.0f);

            // Determine EntityId for this vertex
            // Find which line this vertex belongs to
            EntityId entity_id = batch.global_entity_id;

            if (!batch.entity_ids.empty()) {
                // Find line index for this vertex
                int const vertex_index = static_cast<int>(i / 2);
                std::size_t line_index = 0;
                int accumulated_vertices = 0;

                for (std::size_t j = 0; j < batch.line_vertex_counts.size(); ++j) {
                    accumulated_vertices += batch.line_vertex_counts[j];
                    if (vertex_index < accumulated_vertices) {
                        line_index = j;
                        break;
                    }
                }

                if (line_index < batch.entity_ids.size()) {
                    entity_id = batch.entity_ids[line_index];
                }
            }

            _scene.spatial_index->insert(world_pos.x, world_pos.y, entity_id);
        }
    }

    // Insert glyph positions
    for (auto const & batch: _scene.glyph_batches) {
        glm::mat4 const & M = batch.model_matrix;

        for (size_t i = 0; i < batch.positions.size(); ++i) {
            glm::vec2 const & pos = batch.positions[i];

            // Transform to world space
            glm::vec4 const world_pos = M * glm::vec4(pos.x, pos.y, 0.0f, 1.0f);

            if (i < batch.point_indices.size()) {
                if (!_scene.point_spatial_index) {
                    _scene.point_spatial_index = std::make_unique<QuadTree<std::size_t>>(bounds);
                }
                _scene.point_spatial_index->insert(world_pos.x, world_pos.y, batch.point_indices[i]);
            }

            // Get EntityId for this glyph (skip unmapped EntityId{0} on indexed point batches)
            EntityId const entity_id = (i < batch.entity_ids.size()) ? batch.entity_ids[i] : EntityId(0);
            if (batch.point_indices.empty() || entity_id.isValid()) {
                _scene.spatial_index->insert(world_pos.x, world_pos.y, entity_id);
            }
        }
    }

    // Insert rectangle centers
    for (auto const & batch: _scene.rectangle_batches) {
        glm::mat4 const & M = batch.model_matrix;

        for (size_t i = 0; i < batch.bounds.size(); ++i) {
            glm::vec4 const & rect = batch.bounds[i];// {x, y, width, height}

            // Use rectangle center for spatial indexing
            float const center_x = rect.x + rect.z * 0.5f;
            float const center_y = rect.y + rect.w * 0.5f;

            // Transform to world space
            glm::vec4 const world_pos = M * glm::vec4(center_x, center_y, 0.0f, 1.0f);

            // Get EntityId for this rectangle
            EntityId const entity_id = (i < batch.entity_ids.size()) ? batch.entity_ids[i] : EntityId(0);

            _scene.spatial_index->insert(world_pos.x, world_pos.y, entity_id);
        }
    }

    return *this;
}

void SceneBuilder::buildSpatialIndexFromPending() {
    if (!_bounds.has_value()) {
        throw std::runtime_error("SceneBuilder: Cannot build spatial index - bounds not set");
    }

    if (!_pending_spatial_inserts.empty()) {
        _scene.spatial_index = std::make_unique<QuadTree<EntityId>>(_bounds.value());
        for (auto const & insert: _pending_spatial_inserts) {
            _scene.spatial_index->insert(insert.x, insert.y, insert.entity_id);
        }
        assert(_scene.spatial_index->size() == _pending_spatial_inserts.size() &&
               "SceneBuilder: Not all points inserted into spatial index - check bounds vs coordinates");
    }

    if (!_pending_point_spatial_inserts.empty()) {
        _scene.point_spatial_index = std::make_unique<QuadTree<std::size_t>>(_bounds.value());
        for (auto const & insert: _pending_point_spatial_inserts) {
            _scene.point_spatial_index->insert(insert.x, insert.y, insert.point_index);
        }
        assert(_scene.point_spatial_index->size() == _pending_point_spatial_inserts.size() &&
               "SceneBuilder: Not all point indices inserted into point_spatial_index - check bounds vs coordinates");
    }
}

RenderableScene SceneBuilder::build() {
    // Automatically build spatial index if we have pending discrete elements or point indices
    if (_has_discrete_elements &&
        (!_pending_spatial_inserts.empty() || !_pending_point_spatial_inserts.empty())) {
        buildSpatialIndexFromPending();
    }

    // Diagnostic: if we have pending discrete EntityId elements, we MUST have a spatial index
    assert((!_has_discrete_elements || _pending_spatial_inserts.empty() || _scene.spatial_index != nullptr) &&
           "SceneBuilder::build(): discrete elements added but spatial index is null");

    // Copy selection state to the scene (makes it queryable)
    _scene.selected_entities = _selected_entities;

    // Copy entity → series_key mapping for hit test enrichment
    _scene.entity_to_series_key = _entity_to_series_key;

    // Apply selection flags to all rectangle batches
    for (auto & batch: _scene.rectangle_batches) {
        batch.selection_flags.resize(batch.entity_ids.size(), 0);
        for (size_t i = 0; i < batch.entity_ids.size(); ++i) {
            if (_selected_entities.contains(batch.entity_ids[i])) {
                batch.selection_flags[i] = 1;
            }
        }
    }

    RenderableScene result = std::move(_scene);
    reset();
    return result;
}

void SceneBuilder::reset() {
    _scene = RenderableScene{};
    _has_matrices = false;
    _has_discrete_elements = false;
    _bounds.reset();
    _pending_spatial_inserts.clear();
    _pending_point_spatial_inserts.clear();
    _rectangle_batch_key_map.clear();
    _glyph_batch_key_map.clear();
    _entity_to_series_key.clear();
    _selected_entities.clear();
}

}// namespace CorePlotting
