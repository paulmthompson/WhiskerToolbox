/**
 * @file HDF5ImportPreview.test.cpp
 * @brief Unit tests for HDF5DatasetPreviewModel and HDF5ImportPreviewPanel.
 */

#include "ImportPreview/HDF5/HDF5DatasetPreviewModel.hpp"
#include "ImportPreview/HDF5/HDF5ImportPreviewPanel.hpp"
#include "ImportPreview/ImportPreviewRegistry.hpp"
#include "ParameterSchema/ParameterSchema.hpp"

#include <H5Cpp.h>

#include <QApplication>
#include <QSignalSpy>
#include <QTreeWidget>
#include <QTreeWidgetItem>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace {

struct QtAppGuard {
    QtAppGuard() {
        if (QApplication::instance() == nullptr) {
            static int argc = 1;
            static char const * argv[] = {"HDF5ImportPreview_test"};
            new QApplication(argc, const_cast<char **>(argv));
        }
    }
};

QtAppGuard const s_qt_guard;

struct TempDirGuard {
    std::filesystem::path dir;
    explicit TempDirGuard(std::string const & suffix)
        : dir(std::filesystem::temp_directory_path() / ("wt_hdf5_preview_" + suffix)) {
        std::filesystem::create_directories(dir);
    }
    ~TempDirGuard() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

void createSampleH5File(std::filesystem::path const & path) {
    H5::Exception::dontPrint();
    H5::H5File const file(path.string(), H5F_ACC_TRUNC);

    // 1D int32 dataset: /frames (120 rows: 0, 10, 20, ..., 1190)
    {
        std::vector<std::int32_t> frames(120);
        for (std::size_t i = 0; i < frames.size(); ++i) {
            frames[i] = static_cast<std::int32_t>(i * 10);
        }
        std::array<hsize_t, 1> dims{frames.size()};
        H5::DataSpace const space(1, dims.data());
        H5::DataSet const ds = file.createDataSet("/frames", H5::PredType::NATIVE_INT32, space);
        ds.write(frames.data(), H5::PredType::NATIVE_INT32);
    }

    // Scalar uint32 dataset: /sampling_rate = 30000
    {
        std::uint32_t const rate = 30000U;
        H5::DataSpace const space(H5S_SCALAR);
        H5::DataSet const ds = file.createDataSet("/sampling_rate", H5::PredType::NATIVE_UINT32, space);
        ds.write(&rate, H5::PredType::NATIVE_UINT32);
    }

    // Nested group: /whisker_0
    H5::Group const group = file.createGroup("/whisker_0");

    // 2D float dataset: /whisker_0/coords (5 x 2)
    {
        std::array<float, 10> coords{
                0.5F, 1.5F,
                2.5F, 3.5F,
                4.5F, 5.5F,
                6.5F, 7.5F,
                8.5F, 9.5F};
        std::array<hsize_t, 2> dims{5, 2};
        H5::DataSpace const space(2, dims.data());
        H5::DataSet const ds = group.createDataSet("coords", H5::PredType::NATIVE_FLOAT, space);
        ds.write(coords.data(), H5::PredType::NATIVE_FLOAT);
    }

    // 1D double dataset: /whisker_0/x (4 values)
    {
        std::array<double, 4> xs{1.25, 2.5, 3.75, 5.0};
        std::array<hsize_t, 1> dims{xs.size()};
        H5::DataSpace const space(1, dims.data());
        H5::DataSet const ds = group.createDataSet("x", H5::PredType::NATIVE_DOUBLE, space);
        ds.write(xs.data(), H5::PredType::NATIVE_DOUBLE);
    }
}

ParameterSchema makeMockHDF5LineSchema() {
    ParameterSchema schema;
    schema.params_type_name = "HDF5LineLoadFormat";

    auto add_field = [&](std::string name, std::string type_name, std::string display_name) {
        ParameterFieldDescriptor desc;
        desc.name = std::move(name);
        desc.type_name = std::move(type_name);
        desc.display_name = std::move(display_name);
        schema.fields.push_back(std::move(desc));
    };

    add_field("frame_key", "std::string", "Frame Key");
    add_field("x_key", "std::string", "X Key");
    add_field("y_key", "std::string", "Y Key");
    add_field("stride", "int", "Stride");
    return schema;
}

QTreeWidgetItem * findItemByPath(QTreeWidgetItem * item, QString const & target_path) {
    if (item == nullptr) {
        return nullptr;
    }
    if (item->data(0, Qt::UserRole).toString() == target_path) {
        return item;
    }
    for (int i = 0; i < item->childCount(); ++i) {
        if (auto * found = findItemByPath(item->child(i), target_path)) {
            return found;
        }
    }
    return nullptr;
}

QTreeWidgetItem * findItemByPath(QTreeWidget * tree, QString const & target_path) {
    for (int i = 0; i < tree->topLevelItemCount(); ++i) {
        if (auto * found = findItemByPath(tree->topLevelItem(i), target_path)) {
            return found;
        }
    }
    return nullptr;
}

}// namespace

TEST_CASE("HDF5DatasetPreviewModel lazily loads 1D, 2D, and scalar datasets via hyperslabs",
          "[ImportPreview][HDF5]") {
    TempDirGuard const temp("model");
    auto const h5_path = temp.dir / "sample.h5";
    createSampleH5File(h5_path);
    auto const qpath = QString::fromStdString(h5_path.string());

    ImportPreview::HDF5DatasetPreviewModel model;
    model.setChunkSize(25);
    CHECK(model.chunkSize() == 25);

    // 1D int32 dataset crossing multiple chunks
    REQUIRE(model.loadDataset(qpath, QStringLiteral("/frames")));
    CHECK(model.hasDataset());
    CHECK(model.rowCount() == 120);
    CHECK(model.columnCount() == 1);
    CHECK(model.totalElements() == 120);
    CHECK(model.headerData(0, Qt::Horizontal).toString() == QStringLiteral("Value"));
    CHECK(model.headerData(0, Qt::Vertical).toString() == QStringLiteral("0"));
    CHECK(model.data(model.index(0, 0)).toString() == QStringLiteral("0"));
    CHECK(model.data(model.index(24, 0)).toString() == QStringLiteral("240"));
    CHECK(model.data(model.index(25, 0)).toString() == QStringLiteral("250"));
    CHECK(model.data(model.index(115, 0)).toString() == QStringLiteral("1150"));
    CHECK(model.data(model.index(119, 0)).toString() == QStringLiteral("1190"));

    // 2D float dataset inside nested group
    REQUIRE(model.loadDataset(qpath, QStringLiteral("/whisker_0/coords")));
    CHECK(model.rowCount() == 5);
    CHECK(model.columnCount() == 2);
    CHECK(model.totalElements() == 10);
    CHECK(model.headerData(0, Qt::Horizontal).toString() == QStringLiteral("[0]"));
    CHECK(model.headerData(1, Qt::Horizontal).toString() == QStringLiteral("[1]"));
    CHECK(model.data(model.index(0, 0)).toString() == QStringLiteral("0.5"));
    CHECK(model.data(model.index(4, 1)).toString() == QStringLiteral("9.5"));

    // 0D scalar uint32 dataset
    REQUIRE(model.loadDataset(qpath, QStringLiteral("/sampling_rate")));
    CHECK(model.rowCount() == 1);
    CHECK(model.columnCount() == 1);
    CHECK(model.totalElements() == 1);
    CHECK(model.data(model.index(0, 0)).toString() == QStringLiteral("30000"));

    // Missing dataset emits loadError and resets state
    QSignalSpy const err_spy(&model, &ImportPreview::HDF5DatasetPreviewModel::loadError);
    CHECK_FALSE(model.loadDataset(qpath, QStringLiteral("/does_not_exist")));
    CHECK_FALSE(model.hasDataset());
    CHECK(err_spy.count() == 1);

    model.clear();
    CHECK(model.rowCount() == 0);
    CHECK(model.columnCount() == 0);
}

TEST_CASE("HDF5ImportPreviewPanel browses hierarchy, previews datasets, and supports two-way schema assignment",
          "[ImportPreview][HDF5]") {
    TempDirGuard const temp("panel");
    auto const h5_path = temp.dir / "whisker.h5";
    createSampleH5File(h5_path);

    auto const schema = makeMockHDF5LineSchema();
    ImportPreview::HDF5ImportPreviewPanel panel;

    // Initial update with frame_key set without leading '/'
    panel.updatePreview(
            h5_path.string(),
            DM_DataType::Line,
            "hdf5",
            schema,
            nlohmann::json{{"frame_key", "frames"}});

    REQUIRE(panel.treeWidget() != nullptr);
    REQUIRE(panel.treeWidget()->topLevelItemCount() == 1);

    auto * frames_item = findItemByPath(panel.treeWidget(), QStringLiteral("/frames"));
    auto * coords_item = findItemByPath(panel.treeWidget(), QStringLiteral("/whisker_0/coords"));
    auto * x_item = findItemByPath(panel.treeWidget(), QStringLiteral("/whisker_0/x"));
    REQUIRE(frames_item != nullptr);
    REQUIRE(coords_item != nullptr);
    REQUIRE(x_item != nullptr);

    // Assigned badge highlights /frames even when option omitted leading '/'
    CHECK(frames_item->text(3) == QStringLiteral("Frame Key"));
    CHECK(x_item->text(3).isEmpty());

    // Selecting a dataset loads it into the hyperslab table preview
    REQUIRE(panel.selectDatasetByPath(QStringLiteral("/whisker_0/coords")));
    CHECK(panel.selectedDatasetPath() == QStringLiteral("/whisker_0/coords"));
    REQUIRE(panel.model() != nullptr);
    CHECK(panel.model()->hasDataset());
    CHECK(panel.model()->rowCount() == 5);
    CHECK(panel.model()->columnCount() == 2);
    CHECK(panel.model()->data(panel.model()->index(2, 1)).toString() == QStringLiteral("5.5"));

    // Two-way schema assignment emits suggestedParametersChanged
    nlohmann::json received_patch;
    QObject::connect(&panel, &ImportPreview::IImportPreviewPanel::suggestedParametersChanged,
                     &panel, [&](nlohmann::json const & patch) { received_patch = patch; });
    panel.assignDatasetField("x_key", "/whisker_0/x");
    CHECK(received_patch == nlohmann::json{{"x_key", "/whisker_0/x"}});

    // Re-updating with merged options updates badges while keeping tree intact
    panel.updatePreview(
            h5_path.string(),
            DM_DataType::Line,
            "hdf5",
            schema,
            nlohmann::json{{"frame_key", "/frames"}, {"x_key", "/whisker_0/x"}});
    CHECK(frames_item->text(3) == QStringLiteral("Frame Key"));
    CHECK(x_item->text(3) == QStringLiteral("X Key"));

    // clearPreview resets both tree and dataset model
    panel.clearPreview();
    CHECK(panel.treeWidget()->topLevelItemCount() == 0);
    CHECK_FALSE(panel.model()->hasDataset());
}

TEST_CASE("HDF5ImportPreviewPanel handles missing and invalid HDF5 files gracefully",
          "[ImportPreview][HDF5]") {
    TempDirGuard const temp("invalid");
    auto const schema = makeMockHDF5LineSchema();
    ImportPreview::HDF5ImportPreviewPanel panel;

    // Missing file
    panel.updatePreview(
            (temp.dir / "nonexistent.h5").string(),
            DM_DataType::Line,
            "hdf5",
            schema,
            nlohmann::json::object());
    CHECK(panel.statusText().startsWith(QStringLiteral("\u2717")));
    CHECK(panel.treeWidget()->topLevelItemCount() == 0);
    CHECK_FALSE(panel.model()->hasDataset());

    // Corrupted / non-HDF5 file
    auto const bad_path = temp.dir / "not_an_h5.h5";
    {
        std::ofstream out(bad_path);
        out << "plain text, not an hdf5 file\n";
    }
    panel.updatePreview(
            bad_path.string(),
            DM_DataType::Line,
            "hdf5",
            schema,
            nlohmann::json::object());
    CHECK(panel.statusText().startsWith(QStringLiteral("\u2717")));
    CHECK(panel.treeWidget()->topLevelItemCount() == 0);
    CHECK_FALSE(panel.model()->hasDataset());
}
