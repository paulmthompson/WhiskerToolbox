/**
 * @file mask_csv_rle_unit.test.cpp
 * @brief Deterministic round-trip unit tests for MaskData CSV RLE save/load
 *
 * Tests include:
 * 1. Single mask round-trip
 * 2. Multiple frames round-trip
 * 3. Empty MaskData save returns true
 * 4. Large pixel coordinates round-trip
 * 5. Custom RLE delimiter round-trip
 * 6. CSV file contents verification
 */

#include <catch2/catch_test_macros.hpp>

#include "IO/formats/CSV/mask/Mask_Data_CSV.hpp"
#include "Masks/Mask_Data.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

class MaskCSVRLEUnitTestFixture {
public:
    MaskCSVRLEUnitTestFixture() {
        test_dir = std::filesystem::current_path() / "test_mask_csv_rle_unit_output";
        std::filesystem::create_directories(test_dir);
        csv_filename = "test_mask_rle.csv";
        csv_filepath = test_dir / csv_filename;
    }

    ~MaskCSVRLEUnitTestFixture() {
        cleanup();
    }

protected:
    void cleanup() {
        try {
            if (std::filesystem::exists(test_dir)) {
                std::filesystem::remove_all(test_dir);
            }
        } catch (std::exception const & e) {
            // Ignore cleanup errors in destructor
            static_cast<void>(e);
        }
    }

    [[nodiscard]] CSVMaskRLESaveFormat defaultSaveFormat() const {
        CSVMaskRLESaveFormat fmt;
        fmt.delimiter = ",";
        fmt.rle_delimiter = ",";
        fmt.has_header = true;
        fmt.header = "Frame,RLE";
        return fmt;
    }

    [[nodiscard]] CSVMaskRLELoadFormat defaultLoadFormat() const {
        CSVMaskRLELoadFormat fmt;
        fmt.delimiter = ",";
        fmt.rle_delimiter = ",";
        fmt.has_header = true;
        fmt.header_identifier = "Frame";
        return fmt;
    }

    /// Compare two masks by sorting points (y,x) and checking equality
    static void verifyMaskEquality(Mask2D const & original, Mask2D const & loaded) {
        REQUIRE(loaded.size() == original.size());

        auto orig_pts = original.points();
        auto loaded_pts = loaded.points();
        auto cmp = [](auto const & a, auto const & b) {
            return (a.y < b.y) || (a.y == b.y && a.x < b.x);
        };
        std::sort(orig_pts.begin(), orig_pts.end(), cmp);
        std::sort(loaded_pts.begin(), loaded_pts.end(), cmp);

        for (size_t i = 0; i < orig_pts.size(); ++i) {
            CHECK(loaded_pts[i].x == orig_pts[i].x);
            CHECK(loaded_pts[i].y == orig_pts[i].y);
        }
    }

protected:
    std::filesystem::path test_dir;
    std::string csv_filename;
    std::filesystem::path csv_filepath;
};

TEST_CASE_METHOD(MaskCSVRLEUnitTestFixture,
                 "DM - IO - MaskData - CSV RLE save and load round-trip",
                 "[MaskData][CSV][RLE][IO][unit]") {

    SECTION("Single mask round-trip") {
        auto builder = MaskData::builder();
        Mask2D mask({{10, 5}, {11, 5}, {12, 5}});
        builder.append(TimeFrameIndex(0), std::move(mask));
        auto mask_data = std::move(builder).build();

        bool const save_ok = save(csv_filepath.string(), mask_data.get(), defaultSaveFormat());
        REQUIRE(save_ok);
        REQUIRE(std::filesystem::exists(csv_filepath));

        auto loaded_map = load(csv_filepath.string(), defaultLoadFormat());
        REQUIRE(loaded_map.size() == 1);
        REQUIRE(loaded_map.count(TimeFrameIndex(0)) == 1);
        REQUIRE(loaded_map[TimeFrameIndex(0)].size() == 1);

        Mask2D const original_mask({{10, 5}, {11, 5}, {12, 5}});
        verifyMaskEquality(original_mask, loaded_map[TimeFrameIndex(0)][0]);
    }

    SECTION("Multiple frames round-trip") {
        auto builder = MaskData::builder();

        Mask2D mask0({{0, 0}, {1, 0}, {2, 0}});
        builder.append(TimeFrameIndex(0), std::move(mask0));

        Mask2D mask5({{5, 10}, {6, 10}});
        builder.append(TimeFrameIndex(5), std::move(mask5));

        Mask2D mask100({{100, 200}});
        builder.append(TimeFrameIndex(100), std::move(mask100));

        auto mask_data = std::move(builder).build();

        bool const save_ok = save(csv_filepath.string(), mask_data.get(), defaultSaveFormat());
        REQUIRE(save_ok);

        auto loaded_map = load(csv_filepath.string(), defaultLoadFormat());
        REQUIRE(loaded_map.size() == 3);

        // Frame 0: 3 pixels
        REQUIRE(loaded_map[TimeFrameIndex(0)].size() == 1);
        CHECK(loaded_map[TimeFrameIndex(0)][0].size() == 3);

        // Frame 5: 2 pixels
        REQUIRE(loaded_map[TimeFrameIndex(5)].size() == 1);
        CHECK(loaded_map[TimeFrameIndex(5)][0].size() == 2);

        // Frame 100: 1 pixel
        REQUIRE(loaded_map[TimeFrameIndex(100)].size() == 1);
        CHECK(loaded_map[TimeFrameIndex(100)][0].size() == 1);
        CHECK(loaded_map[TimeFrameIndex(100)][0][0].x == 100);
        CHECK(loaded_map[TimeFrameIndex(100)][0][0].y == 200);
    }

    SECTION("Empty MaskData save returns true") {
        auto mask_data = std::make_shared<MaskData>();

        bool const save_ok = save(csv_filepath.string(), mask_data.get(), defaultSaveFormat());
        REQUIRE(save_ok);
        REQUIRE(std::filesystem::exists(csv_filepath));

        // Loading should return empty map (only header in the file)
        auto loaded_map = load(csv_filepath.string(), defaultLoadFormat());
        CHECK(loaded_map.empty());
    }

    SECTION("Large pixel coordinates round-trip") {
        auto builder = MaskData::builder();
        Mask2D mask({{500, 400}, {501, 400}, {502, 400}, {800, 900}, {801, 900}, {802, 900}, {803, 900}});
        builder.append(TimeFrameIndex(42), std::move(mask));
        auto mask_data = std::move(builder).build();

        bool const save_ok = save(csv_filepath.string(), mask_data.get(), defaultSaveFormat());
        REQUIRE(save_ok);

        auto loaded_map = load(csv_filepath.string(), defaultLoadFormat());
        REQUIRE(loaded_map.size() == 1);
        REQUIRE(loaded_map[TimeFrameIndex(42)].size() == 1);

        Mask2D const expected({{500, 400}, {501, 400}, {502, 400}, {800, 900}, {801, 900}, {802, 900}, {803, 900}});
        verifyMaskEquality(expected, loaded_map[TimeFrameIndex(42)][0]);
    }

    SECTION("No-header save and load round-trip") {
        auto builder = MaskData::builder();
        Mask2D mask({{3, 7}, {4, 7}});
        builder.append(TimeFrameIndex(1), std::move(mask));
        auto mask_data = std::move(builder).build();

        auto save_fmt = defaultSaveFormat();
        save_fmt.has_header = false;

        bool const save_ok = save(csv_filepath.string(), mask_data.get(), save_fmt);
        REQUIRE(save_ok);

        auto load_fmt = defaultLoadFormat();
        load_fmt.has_header = false;

        auto loaded_map = load(csv_filepath.string(), load_fmt);
        REQUIRE(loaded_map.size() == 1);
        REQUIRE(loaded_map[TimeFrameIndex(1)].size() == 1);
        CHECK(loaded_map[TimeFrameIndex(1)][0].size() == 2);
    }

    SECTION("CSV file contents are correct") {
        auto builder = MaskData::builder();
        // Row y=5, pixels at x=10,11,12 -> RLE triplet: 5,10,3
        Mask2D mask({{10, 5}, {11, 5}, {12, 5}});
        builder.append(TimeFrameIndex(7), std::move(mask));
        auto mask_data = std::move(builder).build();

        bool const save_ok = save(csv_filepath.string(), mask_data.get(), defaultSaveFormat());
        REQUIRE(save_ok);

        std::ifstream file(csv_filepath);
        std::string line;

        REQUIRE(std::getline(file, line));
        REQUIRE(line == "Frame,RLE");

        REQUIRE(std::getline(file, line));
        REQUIRE(line == "7,\"5,10,3\"");

        file.close();
    }

    SECTION("Path-free Format structs round-trip with custom delimiters") {
        auto builder = MaskData::builder();
        Mask2D const expected({{10, 5}, {11, 5}, {12, 5}, {20, 8}, {21, 8}});
        builder.append(TimeFrameIndex(14), Mask2D(expected));
        auto mask_data = std::move(builder).build();

        auto const fmt_path = (test_dir / "fmt_mask_rle.csv").string();
        CSVMaskRLESaveFormat save_fmt;
        save_fmt.delimiter = "\t";
        save_fmt.rle_delimiter = ";";
        save_fmt.has_header = true;
        save_fmt.header = "Frame\tRLE";
        REQUIRE(save(fmt_path, mask_data.get(), save_fmt));

        CSVMaskRLELoadFormat load_fmt;
        load_fmt.delimiter = "\t";
        load_fmt.rle_delimiter = ";";
        load_fmt.has_header = true;
        auto loaded_map = load(fmt_path, load_fmt);
        REQUIRE(loaded_map.size() == 1);
        REQUIRE(loaded_map[TimeFrameIndex(14)].size() == 1);
        verifyMaskEquality(expected, loaded_map[TimeFrameIndex(14)][0]);
    }
}
