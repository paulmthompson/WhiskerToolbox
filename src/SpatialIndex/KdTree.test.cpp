#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "CoreGeometry/points.hpp"
#include "KdTree.hpp"

#include <vector>

TEST_CASE("KD-Tree Construction", "[kdtree]") {
    std::vector<Kdtree::KdNode<float>> nodes;
    nodes.push_back(Kdtree::KdNode<float>(Point2D<float>(1.0f, 2.0f)));
    nodes.push_back(Kdtree::KdNode<float>(Point2D<float>(3.0f, 4.0f)));
    nodes.push_back(Kdtree::KdNode<float>(Point2D<float>(5.0f, 6.0f)));

    Kdtree::KdTree<float> tree(&nodes);

    REQUIRE(tree.allnodes.size() == 3);
}

TEST_CASE("KD-Tree Nearest Neighbor", "[kdtree]") {
    std::vector<Kdtree::KdNode<float>> nodes;
    nodes.push_back(Kdtree::KdNode<float>(Point2D<float>(1.0f, 2.0f)));
    nodes.push_back(Kdtree::KdNode<float>(Point2D<float>(3.0f, 4.0f)));
    nodes.push_back(Kdtree::KdNode<float>(Point2D<float>(5.0f, 6.0f)));

    Kdtree::KdTree<float> tree(&nodes);

    Point2D<float> query_point(1.1f, 2.1f);
    std::vector<Kdtree::KdNode<float>> result;
    tree.k_nearest_neighbors(query_point, 1, &result);

    REQUIRE(result.size() == 1);
    REQUIRE(result[0].point.x == Catch::Approx(1.0f));
    REQUIRE(result[0].point.y == Catch::Approx(2.0f));
}

TEST_CASE("KD-Tree uint32_t Nearest Neighbor Without Unsigned Underflow", "[kdtree]") {
    std::vector<Kdtree::KdNode<uint32_t>> nodes;
    nodes.emplace_back(Point2D<uint32_t>(10U, 20U));
    nodes.emplace_back(Point2D<uint32_t>(100U, 200U));
    nodes.emplace_back(Point2D<uint32_t>(500U, 600U));

    // Test L0 (max), L1 (Manhattan), and L2 (squared Euclidean) metrics when
    // query coordinates are strictly less than the nearest node's coordinates.
    for (int distance_type = 0; distance_type <= 2; ++distance_type) {
        Kdtree::KdTree<uint32_t> tree(&nodes, distance_type);
        Point2D<uint32_t> const query_point(95U, 195U);
        std::vector<Kdtree::KdNode<uint32_t>> result;
        tree.k_nearest_neighbors(query_point, 1, &result);

        REQUIRE(result.size() == 1);
        REQUIRE(result[0].point.x == 100U);
        REQUIRE(result[0].point.y == 200U);
    }
}
