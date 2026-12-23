/**
 * @file angle.test.cpp
 * @brief Unit tests for CoreGeometry planar angle utilities, including three-point vertex angles.
 */

#include "CoreGeometry/angle.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <cmath>
#include <limits>
#include <numbers>

namespace {

[[nodiscard]] float requireAngleValue(std::optional<float> const & opt) {
    REQUIRE(opt.has_value());
    return opt.value_or(std::numeric_limits<float>::quiet_NaN());
}

}// namespace

TEST_CASE("CoreGeometry - angle_between_three_points - standard unsigned angles",
          "[CoreGeometry][angle][angle_between_three_points]") {
    Point2D<float> const vertex{10.0f, 20.0f};
    Point2D<float> const a{15.0f, 20.0f};// +x ray of length 5

    SECTION("0 degrees (collinear same direction)") {
        Point2D<float> const c{12.5f, 20.0f};
        auto const angle = requireAngleValue(angle_between_three_points(a, vertex, c));
        REQUIRE_THAT(angle, Catch::Matchers::WithinAbs(0.0f, 1e-5f));
    }

    SECTION("45 degrees") {
        Point2D<float> const c{15.0f, 25.0f};
        auto const angle = requireAngleValue(angle_between_three_points(a, vertex, c));
        REQUIRE_THAT(angle, Catch::Matchers::WithinAbs(45.0f, 1e-4f));
    }

    SECTION("90 degrees (CCW and CW both return +90 unsigned)") {
        Point2D<float> const c_ccw{10.0f, 25.0f};
        Point2D<float> const c_cw{10.0f, 15.0f};

        auto const angle_ccw = requireAngleValue(angle_between_three_points(a, vertex, c_ccw));
        auto const angle_cw = requireAngleValue(angle_between_three_points(a, vertex, c_cw));

        REQUIRE_THAT(angle_ccw, Catch::Matchers::WithinAbs(90.0f, 1e-4f));
        REQUIRE_THAT(angle_cw, Catch::Matchers::WithinAbs(90.0f, 1e-4f));
    }

    SECTION("135 degrees") {
        Point2D<float> const c{5.0f, 25.0f};
        auto const angle = requireAngleValue(angle_between_three_points(a, vertex, c));
        REQUIRE_THAT(angle, Catch::Matchers::WithinAbs(135.0f, 1e-4f));
    }

    SECTION("180 degrees (collinear opposite direction)") {
        Point2D<float> const c{5.0f, 20.0f};
        auto const angle = requireAngleValue(angle_between_three_points(a, vertex, c));
        REQUIRE_THAT(angle, Catch::Matchers::WithinAbs(180.0f, 1e-4f));
    }
}

TEST_CASE("CoreGeometry - angle_between_three_points - signed angles",
          "[CoreGeometry][angle][angle_between_three_points]") {
    Point2D<float> const vertex{0.0f, 0.0f};
    Point2D<float> const a{1.0f, 0.0f};

    SECTION("CCW +90 degrees and CW -90 degrees") {
        auto const ccw = requireAngleValue(angle_between_three_points(a, vertex, Point2D<float>{0.0f, 1.0f}, true));
        auto const cw = requireAngleValue(angle_between_three_points(a, vertex, Point2D<float>{0.0f, -1.0f}, true));

        REQUIRE_THAT(ccw, Catch::Matchers::WithinAbs(90.0f, 1e-4f));
        REQUIRE_THAT(cw, Catch::Matchers::WithinAbs(-90.0f, 1e-4f));
    }

    SECTION("Straight angle wraps to +180 in (-180, 180]") {
        auto const straight = requireAngleValue(angle_between_three_points(a, vertex, Point2D<float>{-1.0f, 0.0f}, true));
        REQUIRE(straight > -180.0f);
        REQUIRE(straight <= 180.0f);
        REQUIRE_THAT(straight, Catch::Matchers::WithinAbs(180.0f, 1e-4f));
    }
}

TEST_CASE("CoreGeometry - angle_between_three_points - numerical precision near 0 and 180 degrees",
          "[CoreGeometry][angle][angle_between_three_points]") {
    Point2D<float> const vertex{0.0f, 0.0f};
    Point2D<float> const a{1.0f, 0.0f};

    double const small_deg = 0.01;
    double const small_rad = small_deg * (std::numbers::pi / 180.0);

    Point2D<float> const near_zero{
            static_cast<float>(std::cos(small_rad)),
            static_cast<float>(std::sin(small_rad))};
    auto const angle_near_zero = requireAngleValue(angle_between_three_points(a, vertex, near_zero));
    REQUIRE_THAT(angle_near_zero, Catch::Matchers::WithinAbs(0.01f, 1e-4f));

    Point2D<float> const near_pi{
            static_cast<float>(-std::cos(small_rad)),
            static_cast<float>(std::sin(small_rad))};
    auto const angle_near_pi = requireAngleValue(angle_between_three_points(a, vertex, near_pi));
    REQUIRE_THAT(angle_near_pi, Catch::Matchers::WithinAbs(179.99f, 1e-4f));
}

TEST_CASE("CoreGeometry - angle_between_three_points - degenerate and non-finite inputs",
          "[CoreGeometry][angle][angle_between_three_points]") {
    Point2D<float> const vertex{1.0f, 2.0f};
    Point2D<float> const valid_a{2.0f, 2.0f};
    Point2D<float> const valid_c{1.0f, 3.0f};
    float const nan = std::numeric_limits<float>::quiet_NaN();
    float const inf = std::numeric_limits<float>::infinity();

    SECTION("Coincident endpoint A or C returns nullopt") {
        CHECK_FALSE(angle_between_three_points(vertex, vertex, valid_c).has_value());
        CHECK_FALSE(angle_between_three_points(valid_a, vertex, vertex).has_value());
        CHECK_FALSE(angle_between_three_points(vertex, vertex, vertex).has_value());
    }

    SECTION("Ray length below eps returns nullopt") {
        Point2D<float> const tiny_a{1.0f + 5e-7f, 2.0f};
        CHECK_FALSE(angle_between_three_points(tiny_a, vertex, valid_c, false, 1e-6f).has_value());
        CHECK(angle_between_three_points(tiny_a, vertex, valid_c, false, 1e-7f).has_value());
    }

    SECTION("NaN or Inf coordinates or invalid eps return nullopt") {
        CHECK_FALSE(angle_between_three_points(Point2D<float>{nan, 0.0f}, vertex, valid_c).has_value());
        CHECK_FALSE(angle_between_three_points(valid_a, Point2D<float>{0.0f, nan}, valid_c).has_value());
        CHECK_FALSE(angle_between_three_points(valid_a, vertex, Point2D<float>{inf, 0.0f}).has_value());
        CHECK_FALSE(angle_between_three_points(valid_a, vertex, valid_c, false, -1.0f).has_value());
        CHECK_FALSE(angle_between_three_points(valid_a, vertex, valid_c, false, nan).has_value());
    }
}
