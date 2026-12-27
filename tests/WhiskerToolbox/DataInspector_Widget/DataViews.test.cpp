/**
 * @file DataViews.test.cpp
 * @brief Unit tests for the standalone DataViews library and detached data-object mode
 *
 * Verifies that DataViews links cleanly without DataInspector_Widget / TransformsV2 /
 * DeepLearning, and that all 9 BaseDataView subclasses render detached data objects
 * (with DataManager == nullptr) as well as transition cleanly between DataManager-backed
 * and detached modes.
 */

#include <catch2/catch_test_macros.hpp>

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "CoreGeometry/lines.hpp"
#include "CoreGeometry/masks.hpp"
#include "CoreGeometry/points.hpp"
#include "DataInspector_Widget/AnalogTimeSeries/AnalogTimeSeriesDataView.hpp"
#include "DataInspector_Widget/DigitalEventSeries/DigitalEventSeriesDataView.hpp"
#include "DataInspector_Widget/DigitalIntervalSeries/DigitalIntervalSeriesDataView.hpp"
#include "DataInspector_Widget/ImageData/ImageDataView.hpp"
#include "DataInspector_Widget/Inspectors/BaseDataView.hpp"
#include "DataInspector_Widget/Inspectors/ViewFactory.hpp"
#include "DataInspector_Widget/LineData/LineTableView.hpp"
#include "DataInspector_Widget/MaskData/MaskTableView.hpp"
#include "DataInspector_Widget/PointData/PointTableView.hpp"
#include "DataInspector_Widget/TensorData/TensorDataView.hpp"
#include "DataInspector_Widget/TimeFrameData/TimeFrameDataView.hpp"
#include "DataManager/DataManager.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Media/Media_Data.hpp"
#include "Points/Point_Data.hpp"
#include "TimeFrame/TimeFrame.hpp"

#undef slots
#include "Tensors/TensorData.hpp"
#define slots Q_SLOTS

#include <QApplication>
#include <QLabel>
#include <QTableView>

#include <memory>
#include <string>
#include <variant>
#include <vector>

namespace {

void ensureQApp() {
    if (QApplication::instance() == nullptr) {
        static int argc = 1;
        static char arg0[] = "DataViews_test";
        static char * argv[] = {arg0, nullptr};
        new QApplication(argc, argv);
    }
}

}// namespace

TEST_CASE("ViewFactory creates detached views without DataManager", "[DataViews]") {
    ensureQApp();

    std::vector<DM_DataType> const supported_types = {
            DM_DataType::Points,
            DM_DataType::Line,
            DM_DataType::Mask,
            DM_DataType::Images,
            DM_DataType::Video,
            DM_DataType::Analog,
            DM_DataType::DigitalEvent,
            DM_DataType::DigitalInterval,
            DM_DataType::Tensor,
            DM_DataType::Time,
    };

    for (auto const type: supported_types) {
        CHECK(ViewFactory::hasView(type));
        auto view = ViewFactory::createView(type, nullptr);
        REQUIRE(view != nullptr);
        CHECK_FALSE(view->isDetached());
        CHECK(view->getActiveKey().empty());
    }

    CHECK_FALSE(ViewFactory::hasView(DM_DataType::Unknown));
    CHECK(ViewFactory::createView(DM_DataType::Unknown, nullptr) == nullptr);
}

TEST_CASE("DataViews render detached PointData, LineData, and MaskData without DataManager",
          "[DataViews]") {
    ensureQApp();

    SECTION("PointTableView") {
        auto points_builder = PointData::builder();
        points_builder.append(TimeFrameIndex(0), Point2D<float>{10.0F, 20.0F});
        points_builder.append(TimeFrameIndex(1), Point2D<float>{30.0F, 40.0F});
        points_builder.append(TimeFrameIndex(2), Point2D<float>{50.0F, 60.0F});
        auto points = std::move(points_builder).build();

        auto view = ViewFactory::createView(DM_DataType::Points, nullptr);
        REQUIRE(view != nullptr);
        view->setDataObject(points, "preview_points");

        CHECK(view->isDetached());
        CHECK(view->getActiveKey().empty());
        CHECK(view->displayLabel() == "preview_points");

        auto * point_view = dynamic_cast<PointTableView *>(view.get());
        REQUIRE(point_view != nullptr);
        REQUIRE(point_view->tableView()->model() != nullptr);
        CHECK(point_view->tableView()->model()->rowCount() == 3);

        // Clearing via std::monostate empties the table
        view->setDataObject(std::monostate{});
        CHECK(point_view->tableView()->model()->rowCount() == 0);
    }

    SECTION("LineTableView") {
        auto lines_builder = LineData::builder();
        lines_builder.append(TimeFrameIndex(0),
                             Line2D({Point2D<float>{0.0F, 0.0F}, Point2D<float>{5.0F, 5.0F}}));
        lines_builder.append(TimeFrameIndex(4),
                             Line2D({Point2D<float>{1.0F, 2.0F}, Point2D<float>{3.0F, 4.0F}, Point2D<float>{6.0F, 8.0F}}));
        auto lines = std::move(lines_builder).build();

        auto view = ViewFactory::createView(DM_DataType::Line, nullptr);
        REQUIRE(view != nullptr);
        view->setDataObject(lines, "preview_lines");

        CHECK(view->isDetached());
        auto * line_view = dynamic_cast<LineTableView *>(view.get());
        REQUIRE(line_view != nullptr);
        CHECK(line_view->tableView()->model()->rowCount() == 2);

        view->setDataObject(std::monostate{});
        CHECK(line_view->tableView()->model()->rowCount() == 0);
    }

    SECTION("MaskTableView") {
        auto masks_builder = MaskData::builder();
        masks_builder.append(TimeFrameIndex(0),
                             Mask2D({Point2D<uint32_t>{1, 1}, Point2D<uint32_t>{1, 2}}));
        masks_builder.append(TimeFrameIndex(5),
                             Mask2D({Point2D<uint32_t>{3, 4}}));
        auto masks = std::move(masks_builder).build();

        auto view = ViewFactory::createView(DM_DataType::Mask, nullptr);
        REQUIRE(view != nullptr);
        view->setDataObject(masks, "preview_masks");

        CHECK(view->isDetached());
        auto * mask_view = dynamic_cast<MaskTableView *>(view.get());
        REQUIRE(mask_view != nullptr);
        CHECK(mask_view->tableView()->model()->rowCount() == 2);

        view->setDataObject(std::monostate{});
        CHECK(mask_view->tableView()->model()->rowCount() == 0);
    }
}

TEST_CASE("DataViews render detached Analog, Digital, Tensor, TimeFrame, and Image data",
          "[DataViews]") {
    ensureQApp();

    SECTION("AnalogTimeSeriesDataView") {
        auto analog = std::make_shared<AnalogTimeSeries>(
                std::vector<float>{1.0F, 2.0F, 3.0F, 4.0F}, 4);

        auto view = ViewFactory::createView(DM_DataType::Analog, nullptr);
        REQUIRE(view != nullptr);
        view->setDataObject(analog, "ch_0");

        CHECK(view->isDetached());
        auto * label = view->findChild<QLabel *>();
        REQUIRE(label != nullptr);
        CHECK(label->text().contains(QStringLiteral("ch_0")));
        CHECK(label->text().contains(QStringLiteral("4")));

        view->setDataObject(std::monostate{});
        CHECK(label->text().contains(QStringLiteral("No analog data")));
    }

    SECTION("DigitalEventSeriesDataView") {
        auto events = std::make_shared<DigitalEventSeries>(
                std::vector<TimeFrameIndex>{TimeFrameIndex(10), TimeFrameIndex(20), TimeFrameIndex(35)});

        auto view = ViewFactory::createView(DM_DataType::DigitalEvent, nullptr);
        REQUIRE(view != nullptr);
        view->setDataObject(events, "spikes");

        CHECK(view->isDetached());
        auto * event_view = dynamic_cast<DigitalEventSeriesDataView *>(view.get());
        REQUIRE(event_view != nullptr);
        CHECK(event_view->tableView()->model()->rowCount() == 3);

        view->setDataObject(std::monostate{});
        CHECK(event_view->tableView()->model()->rowCount() == 0);
    }

    SECTION("DigitalIntervalSeriesDataView") {
        auto intervals = std::make_shared<DigitalIntervalSeries>(
                std::vector<TimeFrameInterval>{
                        TimeFrameInterval{TimeFrameIndex(0), TimeFrameIndex(10)},
                        TimeFrameInterval{TimeFrameIndex(20), TimeFrameIndex(45)}});

        auto view = ViewFactory::createView(DM_DataType::DigitalInterval, nullptr);
        REQUIRE(view != nullptr);
        view->setDataObject(intervals, "contacts");

        CHECK(view->isDetached());
        auto * interval_view = dynamic_cast<DigitalIntervalSeriesDataView *>(view.get());
        REQUIRE(interval_view != nullptr);
        CHECK(interval_view->tableView()->model()->rowCount() == 2);

        view->setDataObject(std::monostate{});
        CHECK(interval_view->tableView()->model()->rowCount() == 0);
    }

    SECTION("TensorDataView") {
        auto tensor = std::make_shared<TensorData>(TensorData::createOrdinal2D(
                std::vector<float>{1.0F, 2.0F, 3.0F, 4.0F, 5.0F, 6.0F},
                3, 2, {"col_a", "col_b"}));

        auto view = ViewFactory::createView(DM_DataType::Tensor, nullptr);
        REQUIRE(view != nullptr);
        view->setDataObject(tensor, "features");

        CHECK(view->isDetached());
        auto * tensor_view = dynamic_cast<TensorDataView *>(view.get());
        REQUIRE(tensor_view != nullptr);
        CHECK(tensor_view->tableView()->model()->rowCount() == 3);
        CHECK(tensor_view->tableView()->model()->columnCount() == 2);

        view->setDataObject(std::monostate{});
        CHECK(tensor_view->tableView()->model()->rowCount() == 0);
    }

    SECTION("TimeFrameDataView") {
        auto tf = std::make_shared<TimeFrame>(std::vector<int>{0, 100, 200, 300, 400});

        auto view = ViewFactory::createView(DM_DataType::Time, nullptr);
        REQUIRE(view != nullptr);
        view->setDataObject(tf, "camera_clock");

        CHECK(view->isDetached());
        auto * tf_view = dynamic_cast<TimeFrameDataView *>(view.get());
        REQUIRE(tf_view != nullptr);
        CHECK(tf_view->tableView()->model()->rowCount() == 5);

        view->setDataObject(std::monostate{});
        CHECK(tf_view->tableView()->model()->rowCount() == 0);
    }

    SECTION("ImageDataView") {
        auto images = std::make_shared<MediaData>();
        auto view = ViewFactory::createView(DM_DataType::Images, nullptr);
        REQUIRE(view != nullptr);
        view->setDataObject(images, "stack");

        CHECK(view->isDetached());
        auto * img_view = dynamic_cast<ImageDataView *>(view.get());
        REQUIRE(img_view != nullptr);
        CHECK(img_view->tableView()->model()->rowCount() == 0);
    }
}

TEST_CASE("BaseDataView transitions cleanly between DataManager-backed and detached modes",
          "[DataViews]") {
    ensureQApp();

    auto dm = std::make_shared<DataManager>();
    auto dm_points_builder = PointData::builder();
    dm_points_builder.append(TimeFrameIndex(0), Point2D<float>{1.0F, 2.0F});
    auto dm_points = std::move(dm_points_builder).build();
    dm->setData<PointData>("dm_pts", dm_points, TimeKey("time"));

    auto preview_points_builder = PointData::builder();
    preview_points_builder.append(TimeFrameIndex(10), Point2D<float>{5.0F, 6.0F});
    preview_points_builder.append(TimeFrameIndex(11), Point2D<float>{7.0F, 8.0F});
    auto preview_points = std::move(preview_points_builder).build();

    auto view = ViewFactory::createView(DM_DataType::Points, dm);
    auto * point_view = dynamic_cast<PointTableView *>(view.get());
    REQUIRE(point_view != nullptr);

    // 1. Bind to DataManager key
    view->setActiveKey("dm_pts");
    CHECK_FALSE(view->isDetached());
    CHECK(view->getActiveKey() == "dm_pts");
    CHECK(point_view->tableView()->model()->rowCount() == 1);

    // 2. Switch to detached object via setDataObjectFromVariant
    using SampleVariant = std::variant<std::shared_ptr<PointData>, std::shared_ptr<LineData>>;
    SampleVariant const sample = preview_points;
    view->setDataObjectFromVariant(sample, "dry_run_pts");
    CHECK(view->isDetached());
    CHECK(view->getActiveKey().empty());
    CHECK(view->displayLabel() == "dry_run_pts");
    CHECK(point_view->tableView()->model()->rowCount() == 2);

    // 3. Switch back to DataManager key
    view->setActiveKey("dm_pts");
    CHECK_FALSE(view->isDetached());
    CHECK(view->getActiveKey() == "dm_pts");
    CHECK(point_view->tableView()->model()->rowCount() == 1);
}
