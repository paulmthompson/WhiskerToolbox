/**
 * @file whiskertoolbox_qt_test_pch.hpp
 * @brief Precompiled header for Qt6 + Catch2 widget test targets.
 *
 * Extends the Qt6 widget PCH (STL + Qt6 Core/Gui/Widgets) with Catch2 headers
 * so Qt widget test suites avoid reparsing both QWidget and Catch2 in every TU.
 *
 * Deliberately excludes Qt6::Test headers (e.g. <QSignalSpy>) because several
 * Qt widget tests do not link Qt6::Test; keeping the host linked solely to
 * Qt6::Widgets and Catch2::Catch2 preserves macro compatibility with all
 * Qt Catch2 test executables.
 */

#ifndef WHISKERTOOLBOX_QT_TEST_PCH_HPP
#define WHISKERTOOLBOX_QT_TEST_PCH_HPP

// ── Qt6 + STL Project PCH ────────────────────────────────────────────
#include "../src/WhiskerToolbox/whiskertoolbox_qt_pch.hpp"

// ── Catch2 headers ───────────────────────────────────────────────────
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#endif// WHISKERTOOLBOX_QT_TEST_PCH_HPP
