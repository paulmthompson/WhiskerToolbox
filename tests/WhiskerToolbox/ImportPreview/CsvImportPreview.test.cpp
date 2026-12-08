/**
 * @file CsvImportPreview.test.cpp
 * @brief Unit tests for the lightweight CsvImportPreviewPanel raw-head discovery widget.
 */

#include "ImportPreview/CSV/CsvImportPreviewPanel.hpp"
#include "ImportPreview/ImportPreviewRegistry.hpp"

#include <QApplication>
#include <QBrush>
#include <QFont>
#include <QTableWidget>

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

namespace {

struct QtAppGuard {
    QtAppGuard() {
        if (QApplication::instance() == nullptr) {
            static int argc = 1;
            static char arg0[] = "CsvImportPreview_test";
            static char * argv[] = {arg0, nullptr};
            new QApplication(argc, argv);
        }
    }
};

QtAppGuard const s_qt_guard;

struct TempDirGuard {
    std::filesystem::path dir;
    explicit TempDirGuard(std::string const & suffix) {
        auto const stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        dir = std::filesystem::temp_directory_path() /
              ("wt_csv_preview_" + suffix + "_" + std::to_string(stamp));
        std::filesystem::create_directories(dir);
    }
    ~TempDirGuard() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

ParameterSchema makePointCsvSchema() {
    ParameterSchema schema;
    schema.params_type_name = "CSVPointLoadFormat";
    schema.fields.push_back(ParameterFieldDescriptor{
            .name = "frame_column",
            .type_name = "int",
            .display_name = "Frame Column"});
    schema.fields.push_back(ParameterFieldDescriptor{
            .name = "x_column",
            .type_name = "int",
            .display_name = "X Column"});
    schema.fields.push_back(ParameterFieldDescriptor{
            .name = "y_column",
            .type_name = "int",
            .display_name = "Y Column"});
    schema.fields.push_back(ParameterFieldDescriptor{
            .name = "delimiter",
            .type_name = "std::string",
            .display_name = "Delimiter"});
    return schema;
}

}// namespace

TEST_CASE("CsvImportPreviewPanel parses quotes, CRLF, and caps raw head at kMaxPreviewRows",
          "[ImportPreview][CSV][Panel]") {
    TempDirGuard const temp("head");

    SECTION("Quoted fields, escaped quotes, and CRLF line endings") {
        auto const path = temp.dir / "quoted.csv";
        {
            std::ofstream f(path, std::ios::binary);
            f << "id,label,value\r\n";
            f << "1,\"hello, world\",10.5\r\n";
            f << "2,\"say \"\"hi\"\"\",20.0\r\n";
        }

        ImportPreview::CsvImportPreviewPanel panel;
        panel.updatePreview(
                path.string(),
                DM_DataType::Tensor,
                "csv",
                ParameterSchema{},
                nlohmann::json{{"delimiter", ","}, {"has_header", true}});

        auto * table = panel.tableWidget();
        REQUIRE(table->rowCount() == 2);
        REQUIRE(table->columnCount() == 3);
        CHECK(table->horizontalHeaderItem(1)->text() == QStringLiteral("label"));
        CHECK(table->item(0, 1)->text() == QStringLiteral("hello, world"));
        CHECK(table->item(1, 1)->text() == QStringLiteral("say \"hi\""));
    }

    SECTION("Large files are capped to kMaxPreviewRows without scanning full file") {
        auto const path = temp.dir / "large.csv";
        {
            std::ofstream f(path);
            for (int i = 0; i < 150; ++i) {
                f << i << ";" << (i * 2) << ";" << (i * 3) << "\n";
            }
        }

        ImportPreview::CsvImportPreviewPanel panel;
        panel.updatePreview(
                path.string(),
                DM_DataType::Points,
                "csv",
                makePointCsvSchema(),
                nlohmann::json{{"delimiter", ";"}, {"has_header", false}});

        auto * table = panel.tableWidget();
        CHECK(table->rowCount() == ImportPreview::CsvImportPreviewPanel::kMaxPreviewRows);
        CHECK(table->columnCount() == 3);
        CHECK(table->item(0, 0)->text() == QStringLiteral("0"));
        CHECK(table->item(49, 2)->text() == QStringLiteral("147"));
        CHECK(panel.metadataText().contains(QStringLiteral("first 50 rows shown")));
    }

    SECTION("Missing and empty files report clear metadata errors") {
        ImportPreview::CsvImportPreviewPanel panel;
        panel.updatePreview(
                (temp.dir / "missing.csv").string(),
                DM_DataType::Points,
                "csv",
                ParameterSchema{},
                nlohmann::json::object());
        CHECK(panel.tableWidget()->rowCount() == 0);
        CHECK(panel.metadataText().contains(QStringLiteral("File not found")));

        auto const empty_path = temp.dir / "empty.csv";
        {
            std::ofstream const f(empty_path);
        }
        panel.updatePreview(
                empty_path.string(),
                DM_DataType::Points,
                "csv",
                ParameterSchema{},
                nlohmann::json::object());
        CHECK(panel.tableWidget()->rowCount() == 0);
        CHECK(panel.metadataText().contains(QStringLiteral("empty")));
    }
}

TEST_CASE("CsvImportPreviewPanel highlights schema-mapped columns, dims unused columns, and re-parses live",
          "[ImportPreview][CSV][Panel]") {
    TempDirGuard const temp("panel");
    auto const path = temp.dir / "multi_col.csv";
    {
        std::ofstream f(path);
        f << "frame;extra_a;x_coord;y_coord;extra_b\n";
        f << "0;99;12.5;34.5;100\n";
        f << "1;98;15.0;40.0;101\n";
    }

    ImportPreview::CsvImportPreviewPanel panel;
    auto const schema = makePointCsvSchema();

    // Start with wrong delimiter (",") -> 1 column
    panel.updatePreview(
            path.string(),
            DM_DataType::Points,
            "csv",
            schema,
            nlohmann::json{
                    {"delimiter", ","},
                    {"has_header", true},
                    {"frame_column", 0},
                    {"x_column", 2},
                    {"y_column", 3}});
    CHECK(panel.tableWidget()->columnCount() == 1);

    // Switch delimiter to ";" -> live re-parse reveals 5 columns with role badges & dimming
    panel.updatePreview(
            path.string(),
            DM_DataType::Points,
            "csv",
            schema,
            nlohmann::json{
                    {"delimiter", ";"},
                    {"has_header", true},
                    {"frame_column", 0},
                    {"x_column", 2},
                    {"y_column", 3}});

    auto * table = panel.tableWidget();
    REQUIRE(table->rowCount() == 2);
    REQUIRE(table->columnCount() == 5);
    CHECK(table->horizontalHeaderItem(0)->text() == QStringLiteral("frame [Frame]"));
    CHECK(table->horizontalHeaderItem(1)->text() == QStringLiteral("extra_a"));
    CHECK(table->horizontalHeaderItem(2)->text() == QStringLiteral("x_coord [X]"));
    CHECK(table->horizontalHeaderItem(3)->text() == QStringLiteral("y_coord [Y]"));

    // Mapped column gets background tint & bold header; unmapped column gets muted foreground
    CHECK(table->item(0, 2)->background().style() != Qt::NoBrush);
    CHECK(table->item(0, 1)->background().style() == Qt::NoBrush);
    CHECK(table->item(0, 1)->foreground().style() != Qt::NoBrush);
    CHECK(table->horizontalHeaderItem(2)->font().bold());

    // Two-way assignment emits suggestedParametersChanged JSON patch
    nlohmann::json received_patch;
    QObject::connect(&panel, &ImportPreview::IImportPreviewPanel::suggestedParametersChanged,
                     &panel, [&](nlohmann::json const & patch) { received_patch = patch; });
    panel.assignColumnField("y_column", 4);
    CHECK(received_patch == nlohmann::json{{"y_column", 4}});

    // Clear resets table
    panel.clearPreview();
    CHECK(table->rowCount() == 0);
    CHECK(table->columnCount() == 0);
}

TEST_CASE("CsvImportPreviewPanel handles single_column_format and header_lines_to_skip",
          "[ImportPreview][CSV][Panel]") {
    TempDirGuard const temp("special");
    auto const path = temp.dir / "multi_bin.tsv";
    {
        std::ofstream f(path);
        f << "# Meta 1\n# Meta 2\n# Meta 3\n";
        f << "0.0\t1\t0\n";
        f << "0.1\t0\t1\n";
    }

    ParameterSchema schema;
    schema.fields.push_back(ParameterFieldDescriptor{.name = "time_column", .type_name = "int"});
    schema.fields.push_back(ParameterFieldDescriptor{.name = "data_column", .type_name = "int"});

    ImportPreview::CsvImportPreviewPanel panel;
    panel.updatePreview(
            path.string(),
            DM_DataType::DigitalInterval,
            "csv_binary_state",
            schema,
            nlohmann::json{
                    {"delimiter", "\\t"},
                    {"header_lines_to_skip", 3},
                    {"time_column", 0},
                    {"data_column", 1}});

    auto * table = panel.tableWidget();
    REQUIRE(table->rowCount() == 2);
    REQUIRE(table->columnCount() == 3);
    CHECK(table->horizontalHeaderItem(0)->text() == QStringLiteral("Col0 [Time]"));
    CHECK(table->horizontalHeaderItem(1)->text() == QStringLiteral("Col1 [Data]"));
    CHECK(table->item(0, 0)->text() == QStringLiteral("0.0"));

    // single_column_format overrides time/data columns and highlights only column 0 as [Data]
    panel.updatePreview(
            path.string(),
            DM_DataType::Analog,
            "csv",
            schema,
            nlohmann::json{
                    {"delimiter", "\\t"},
                    {"header_lines_to_skip", 3},
                    {"single_column_format", true},
                    {"time_column", 0},
                    {"data_column", 1}});
    CHECK(table->horizontalHeaderItem(0)->text() == QStringLiteral("Col0 [Data]"));
    CHECK(table->horizontalHeaderItem(1)->text() == QStringLiteral("Col1"));
}
