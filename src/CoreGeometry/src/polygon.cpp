#include "CoreGeometry/polygon.hpp"
#include "CoreGeometry/polygon_adapter.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

Polygon::Polygon(std::vector<Point2D<float>> const & vertices)
    : _vertices(vertices),
      _bounding_box(0.0f, 0.0f, 0.0f, 0.0f) {

    if (_vertices.empty()) {
        return;
    }

    // Calculate bounding box
    float min_x = _vertices[0].x;
    float max_x = _vertices[0].x;
    float min_y = _vertices[0].y;
    float max_y = _vertices[0].y;

    for (auto const & vertex: _vertices) {
        min_x = std::min(min_x, vertex.x);
        max_x = std::max(max_x, vertex.x);
        min_y = std::min(min_y, vertex.y);
        max_y = std::max(max_y, vertex.y);
    }

    _bounding_box = BoundingBox(min_x, min_y, max_x, max_y);
}

Polygon::Polygon(BoundingBox const & bbox)
    : _bounding_box(bbox) {

    // Create rectangular polygon from bounding box
    // Vertices ordered counter-clockwise starting from bottom-left
    _vertices = {
            {bbox.min_x, bbox.min_y},// Bottom-left
            {bbox.max_x, bbox.min_y},// Bottom-right
            {bbox.max_x, bbox.max_y},// Top-right
            {bbox.min_x, bbox.max_y} // Top-left
    };
}

bool Polygon::containsPoint(Point2D<float> const & point) const {
    if (!isValid()) {
        return false;
    }

    // Quick bounding box check first for optimization
    if (!_bounding_box.contains(point.x, point.y)) {
        return false;
    }

    // Ray casting algorithm for point-in-polygon test
    bool inside = false;
    size_t j = _vertices.size() - 1;

    for (size_t i = 0; i < _vertices.size(); ++i) {
        float const xi = _vertices[i].x;
        float const yi = _vertices[i].y;
        float const xj = _vertices[j].x;
        float const yj = _vertices[j].y;

        // Check if point is on a horizontal ray from the test point
        if (((yi > point.y) != (yj > point.y)) &&
            (point.x < (xj - xi) * (point.y - yi) / (yj - yi) + xi)) {
            inside = !inside;
        }
        j = i;
    }

    return inside;
}

BoundingBox Polygon::getBoundingBox() const {
    return _bounding_box;
}

bool Polygon::intersects(Polygon const & other) const {
    if (!isValid() || !other.isValid()) {
        return false;
    }

    // Quick bounding box check
    if (!_bounding_box.intersects(other._bounding_box)) {
        return false;
    }

    // Check if any vertex of one polygon is inside the other
    for (auto const & vertex: _vertices) {
        if (other.containsPoint(vertex)) {
            return true;
        }
    }

    for (auto const & vertex: other._vertices) {
        if (containsPoint(vertex)) {
            return true;
        }
    }

    // Check for edge intersections using line segment intersection
    for (size_t i = 0; i < _vertices.size(); ++i) {
        size_t const next_i = (i + 1) % _vertices.size();
        Point2D<float> const edge1_start = _vertices[i];
        Point2D<float> const edge1_end = _vertices[next_i];

        for (size_t j = 0; j < other._vertices.size(); ++j) {
            size_t const next_j = (j + 1) % other._vertices.size();
            Point2D<float> const edge2_start = other._vertices[j];
            Point2D<float> const edge2_end = other._vertices[next_j];

            // Check if line segments intersect
            float const d1 = (edge2_end.x - edge2_start.x) * (edge1_start.y - edge2_start.y) -
                             (edge2_end.y - edge2_start.y) * (edge1_start.x - edge2_start.x);
            float const d2 = (edge2_end.x - edge2_start.x) * (edge1_end.y - edge2_start.y) -
                             (edge2_end.y - edge2_start.y) * (edge1_end.x - edge2_start.x);
            float const d3 = (edge1_end.x - edge1_start.x) * (edge2_start.y - edge1_start.y) -
                             (edge1_end.y - edge1_start.y) * (edge2_start.x - edge1_start.x);
            float const d4 = (edge1_end.x - edge1_start.x) * (edge2_end.y - edge1_start.y) -
                             (edge1_end.y - edge1_start.y) * (edge2_end.x - edge1_start.x);

            if (((d1 > 0 && d2 < 0) || (d1 < 0 && d2 > 0)) &&
                ((d3 > 0 && d4 < 0) || (d3 < 0 && d4 > 0))) {
                return true;// Segments intersect
            }
        }
    }

    return false;
}

Polygon Polygon::unionWith(Polygon const & other) const {
    return PolygonAdapter::performUnion(*this, other);
}

Polygon Polygon::intersectionWith(Polygon const & other) const {
    return PolygonAdapter::performIntersection(*this, other);
}

Polygon Polygon::differenceWith(Polygon const & other) const {
    return PolygonAdapter::performDifference(*this, other);
}
