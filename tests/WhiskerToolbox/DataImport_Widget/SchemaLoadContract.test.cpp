/**
 * @file SchemaLoadContract.test.cpp
 * @brief Contract tests verifying the live seam between LoaderInfo::schema, AutoParamWidget,
 *        commands::LoadData, CommandRecorder, and LoadConfigBuilder across every registered loader.
 */

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AutoParamWidget/AutoParamWidget.hpp"
#include "Commands/Core/CommandContext.hpp"
#include "Commands/Core/CommandRecorder.hpp"
#include "Commands/Core/SequenceExecution.hpp"
#include "Commands/IO/LoadConfigBuilder.hpp"
#include "Commands/IO/LoadData.hpp"
#include "Commands/register_core_commands.hpp"
#include "CoreGeometry/ImageSize.hpp"
#include "CoreGeometry/lines.hpp"
#include "CoreGeometry/masks.hpp"
#include "CoreGeometry/points.hpp"
#include "DataManager/DataManager.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "IO/core/LoaderRegistration.hpp"
#include "IO/core/LoaderRegistry.hpp"
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Media/Media_Data.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/TimeFrame.hpp"

#ifdef ENABLE_HDF5
#include <H5Cpp.h>
#endif

#include <QApplication>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>
#include <rfl/json.hpp>

#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {

struct QtAppGuard {
    QtAppGuard() {
        if (QApplication::instance() == nullptr) {
            static int argc = 1;
            static std::array<char const *, 1> argv = {"SchemaLoadContract_test"};
            new QApplication(argc, const_cast<char **>(argv.data()));
        }
    }
};

QtAppGuard const s_qt_guard;

std::string dataTypeToCommandString(DM_DataType type) {
    switch (type) {
        case DM_DataType::Points:
            return "PointData";
        case DM_DataType::Line:
            return "LineData";
        case DM_DataType::Mask:
            return "MaskData";
        case DM_DataType::Media:
            return "MediaData";
        case DM_DataType::Analog:
            return "AnalogTimeSeries";
        case DM_DataType::DigitalEvent:
            return "DigitalEventSeries";
        case DM_DataType::DigitalInterval:
            return "DigitalIntervalSeries";
        case DM_DataType::Tensor:
            return "TensorData";
        case DM_DataType::Time:
            return "TimeFrame";
        default:
            return "Unknown";
    }
}

/// Convert integral double values (from rfl::Generic round-trips) back to integers for JSON comparison.
void normalizeJsonNumbers(nlohmann::json & root) {
    std::vector<nlohmann::json *> stack{&root};
    while (!stack.empty()) {
        nlohmann::json * current = stack.back();
        stack.pop_back();

        if (current->is_object() || current->is_array()) {
            for (auto & child: *current) {
                stack.push_back(&child);
            }
        } else if (current->is_number_float()) {
            double const d = current->get<double>();
            if (std::isfinite(d) && std::trunc(d) == d &&
                d >= static_cast<double>(std::numeric_limits<int64_t>::min()) &&
                d <= static_cast<double>(std::numeric_limits<int64_t>::max())) {
                *current = static_cast<int64_t>(d);
            }
        }
    }
}

nlohmann::json parseNormalizedJson(std::string const & json_str) {
    auto parsed = nlohmann::json::parse(json_str, nullptr, false);
    REQUIRE_FALSE(parsed.is_discarded());
    normalizeJsonNumbers(parsed);
    return parsed;
}

struct ModeCase {
    std::string case_name;
    std::string filepath;
    nlohmann::json sparse_config;
    std::size_t expected_key_count = 1;
};

struct LoaderContractFixture {
    std::filesystem::path dir;
    std::vector<std::pair<std::pair<std::string, DM_DataType>, std::vector<ModeCase>>> cases{};

    LoaderContractFixture()
        : dir(std::filesystem::temp_directory_path() / "wt_schema_load_contract_fixtures") {
        registerAllLoaders();
        commands::register_core_commands();

        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
        std::filesystem::create_directories(dir);

        buildAllFixtures();
    }

    ~LoaderContractFixture() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }

    void addCase(std::string const & format,
                 DM_DataType data_type,
                 ModeCase mode_case) {
        auto const key = std::make_pair(format, data_type);
        for (auto & [existing_key, vec]: cases) {
            if (existing_key == key) {
                vec.push_back(std::move(mode_case));
                return;
            }
        }
        cases.emplace_back(key, std::vector<ModeCase>{std::move(mode_case)});
    }

    [[nodiscard]] std::vector<ModeCase> const * findCases(std::string const & format,
                                                          DM_DataType data_type) const {
        auto const key = std::make_pair(format, data_type);
        for (auto const & [existing_key, vec]: cases) {
            if (existing_key == key) {
                return &vec;
            }
        }
        return nullptr;
    }

private:
    void buildAllFixtures() {
        auto & registry = LoaderRegistry::getInstance();

        // 1. ("csv", Analog)
        auto const analog_csv = (dir / "analog.csv").string();
        {
            std::ofstream f(analog_csv);
            f << "1.5\n2.5\n3.5\n";
        }
        addCase("csv", DM_DataType::Analog,
                {.case_name = "single_column_default",
                 .filepath = analog_csv,
                 .sparse_config = nlohmann::json::object(),
                 .expected_key_count = 1});

        // 2. ("csv", DigitalEvent) — single series & multi-identifier batch
        auto const event_single_csv = (dir / "events_single.csv").string();
        {
            std::ofstream f(event_single_csv);
            f << "10\n20\n30\n";
        }
        addCase("csv", DM_DataType::DigitalEvent,
                {.case_name = "single_series",
                 .filepath = event_single_csv,
                 .sparse_config = nlohmann::json::object(),
                 .expected_key_count = 1});

        auto const event_multi_id_csv = (dir / "events_multi_id.csv").string();
        {
            std::ofstream f(event_multi_id_csv);
            f << "time,id\n10,lick_l\n20,lick_r\n30,lick_l\n";
        }
        addCase("csv", DM_DataType::DigitalEvent,
                {.case_name = "multi_identifier",
                 .filepath = event_multi_id_csv,
                 .sparse_config = nlohmann::json{{"has_header", true},
                                                 {"event_column", 0},
                                                 {"identifier_column", 1}},
                 .expected_key_count = 2});

        // 3. ("csv_multi", DigitalEvent) — directory with 2 files (numeric vs append_filename)
        auto const event_multi_dir = dir / "events_dir";
        std::filesystem::create_directories(event_multi_dir);
        {
            std::ofstream f1(event_multi_dir / "lick_left.csv");
            f1 << "5\n15\n";
            std::ofstream f2(event_multi_dir / "lick_right.csv");
            f2 << "25\n";
        }
        addCase("csv_multi", DM_DataType::DigitalEvent,
                {.case_name = "numeric_suffix_default",
                 .filepath = event_multi_dir.string(),
                 .sparse_config = nlohmann::json::object(),
                 .expected_key_count = 2});
        addCase("csv_multi", DM_DataType::DigitalEvent,
                {.case_name = "append_filename_stems",
                 .filepath = event_multi_dir.string(),
                 .sparse_config = nlohmann::json{{"append_filename", true}},
                 .expected_key_count = 2});

        // 4. ("csv", DigitalInterval)
        auto const interval_csv = (dir / "intervals.csv").string();
        {
            std::ofstream f(interval_csv);
            f << "Start,End\n10,20\n30,40\n";
        }
        addCase("csv", DM_DataType::DigitalInterval,
                {.case_name = "default_intervals",
                 .filepath = interval_csv,
                 .sparse_config = nlohmann::json::object(),
                 .expected_key_count = 1});

        // 5. ("csv_binary_state", DigitalInterval) & 6. ("csv_binary_state", Time)
        // ch0 is ON during [1, 2]; ch1 is ON during [0, 1]
        auto const binary_state_tsv = (dir / "binary_state.tsv").string();
        {
            std::ofstream f(binary_state_tsv);
            f << "preamble_line\n";
            f << "Time\tch0\tch1\n";
            f << "0.0\t0.0\t1.0\n";
            f << "1.0\t1.0\t1.0\n";
            f << "2.0\t1.0\t0.0\n";
            f << "3.0\t0.0\t0.0\n";
        }
        addCase("csv_binary_state", DM_DataType::DigitalInterval,
                {.case_name = "single_column_ch1",
                 .filepath = binary_state_tsv,
                 .sparse_config = nlohmann::json{{"header_lines_to_skip", 1},
                                                 {"time_column", 0},
                                                 {"data_column", 2}},
                 .expected_key_count = 1});
        addCase("csv_binary_state", DM_DataType::DigitalInterval,
                {.case_name = "all_columns_batch",
                 .filepath = binary_state_tsv,
                 .sparse_config = nlohmann::json{{"header_lines_to_skip", 1},
                                                 {"time_column", 0},
                                                 {"all_columns", true}},
                 .expected_key_count = 2});
        addCase("csv_binary_state", DM_DataType::Time,
                {.case_name = "timeframe_from_binary_state",
                 .filepath = binary_state_tsv,
                 .sparse_config = nlohmann::json{{"header_lines_to_skip", 1},
                                                 {"time_column", 0},
                                                 {"sampling_rate", 10.0}},
                 .expected_key_count = 1});

        // 7. ("csv", Line) & 8. ("csv_multi", Line) (+ CapnProto Line below)
        std::map<TimeFrameIndex, std::vector<Line2D>> line_input;
        line_input[TimeFrameIndex{0}].push_back(Line2D{{1.0f, 2.0f}, {3.0f, 4.0f}});
        line_input[TimeFrameIndex{2}].push_back(Line2D{{5.0f, 6.0f}, {7.0f, 8.0f}});
        LineData const sample_lines(line_input);

        auto const line_single_csv = (dir / "lines_single.csv").string();
        REQUIRE(registry.trySave("csv", DM_DataType::Line, line_single_csv,
                                 nlohmann::json::object(), &sample_lines)
                        .success);
        addCase("csv", DM_DataType::Line,
                {.case_name = "single_file_line",
                 .filepath = line_single_csv,
                 .sparse_config = nlohmann::json::object(),
                 .expected_key_count = 1});

        auto const line_multi_dir = dir / "lines_multi_dir";
        std::filesystem::create_directories(line_multi_dir);
        REQUIRE(registry.trySave("csv_multi", DM_DataType::Line, line_multi_dir.string(),
                                 nlohmann::json{{"overwrite_existing", true}}, &sample_lines)
                        .success);
        addCase("csv_multi", DM_DataType::Line,
                {.case_name = "multi_file_line_dir",
                 .filepath = line_multi_dir.string(),
                 .sparse_config = nlohmann::json::object(),
                 .expected_key_count = 1});

        // 9. ("csv", Mask) (+ OpenCV image Mask below)
        auto sample_masks_builder = MaskData::builder();
        sample_masks_builder.append(TimeFrameIndex{1},
                                    Mask2D{Point2D<uint32_t>{1, 1}, Point2D<uint32_t>{2, 1}});
        auto sample_masks = std::move(sample_masks_builder).build();
        sample_masks->setImageSize(ImageSize{.width = 16, .height = 16});

        auto const mask_rle_csv = (dir / "masks_rle.csv").string();
        REQUIRE(registry.trySave("csv", DM_DataType::Mask, mask_rle_csv,
                                 nlohmann::json::object(), sample_masks.get())
                        .success);
        addCase("csv", DM_DataType::Mask,
                {.case_name = "rle_mask_csv",
                 .filepath = mask_rle_csv,
                 .sparse_config = nlohmann::json::object(),
                 .expected_key_count = 1});

        // 10. ("csv", Points)
        auto const points_csv = (dir / "points.csv").string();
        {
            std::ofstream f(points_csv);
            f << "0 10.5 20.5\n2 30.5 40.5\n";
        }
        addCase("csv", DM_DataType::Points,
                {.case_name = "space_delimited_points",
                 .filepath = points_csv,
                 .sparse_config = nlohmann::json::object(),
                 .expected_key_count = 1});

        // 11. ("dlc_csv", Points) — 3 bodyparts (nose, ear_l, tail)
        auto const dlc_csv = (dir / "dlc_tracking.csv").string();
        {
            std::ofstream f(dlc_csv);
            f << "scorer,dlc,dlc,dlc,dlc,dlc,dlc,dlc,dlc,dlc\n";
            f << "bodyparts,nose,nose,nose,ear_l,ear_l,ear_l,tail,tail,tail\n";
            f << "coords,x,y,likelihood,x,y,likelihood,x,y,likelihood\n";
            f << "0,10.0,20.0,0.99,30.0,40.0,0.95,50.0,60.0,0.90\n";
            f << "1,11.0,21.0,0.98,31.0,41.0,0.92,51.0,61.0,0.85\n";
        }
        addCase("dlc_csv", DM_DataType::Points,
                {.case_name = "all_bodyparts_default",
                 .filepath = dlc_csv,
                 .sparse_config = nlohmann::json{{"width", 640}, {"height", 480}},
                 .expected_key_count = 3});
        addCase("dlc_csv", DM_DataType::Points,
                {.case_name = "single_specific_bodypart",
                 .filepath = dlc_csv,
                 .sparse_config = nlohmann::json{{"all_bodyparts", false}, {"bodypart", "ear_l"}},
                 .expected_key_count = 1});

        // 12. ("csv", Tensor) & ("numpy", Tensor)
        auto const tensor_csv = (dir / "tensor.csv").string();
        {
            std::ofstream f(tensor_csv);
            f << "row,c0,c1\n0,1.0,2.0\n1,3.0,4.0\n2,5.0,6.0\n";
        }
        addCase("csv", DM_DataType::Tensor,
                {.case_name = "csv_tensor",
                 .filepath = tensor_csv,
                 .sparse_config = nlohmann::json::object(),
                 .expected_key_count = 1});

        auto const tensor_from_csv = registry.tryLoad("csv", DM_DataType::Tensor, tensor_csv,
                                                      nlohmann::json::object());
        REQUIRE(tensor_from_csv.success);
        auto const sample_tensor = std::get<std::shared_ptr<TensorData>>(tensor_from_csv.data);
        REQUIRE(sample_tensor != nullptr);

        auto const tensor_npy = (dir / "tensor.npy").string();
        REQUIRE(registry.trySave("numpy", DM_DataType::Tensor, tensor_npy,
                                 nlohmann::json::object(), sample_tensor.get())
                        .success);
        addCase("numpy", DM_DataType::Tensor,
                {.case_name = "numpy_tensor",
                 .filepath = tensor_npy,
                 .sparse_config = nlohmann::json::object(),
                 .expected_key_count = 1});

        // 13-17. Binary formats: Analog, DigitalEvent, DigitalInterval, Time, uint16_length
        auto const binary_path = (dir / "signals.bin").string();
        {
            // 8 uint16 words: [0, 1, 1, 0, 3, 3, 0, 1]
            // Bit 0 rising edges at indices 1, 4, 7; Bit 1 interval at [4, 5] (or [4, 6])
            std::vector<uint16_t> const words = {0, 1, 1, 0, 3, 3, 0, 1};
            std::ofstream f(binary_path, std::ios::binary);
            f.write(reinterpret_cast<char const *>(words.data()),
                    static_cast<std::streamsize>(words.size() * sizeof(uint16_t)));
        }
        addCase("binary", DM_DataType::Analog,
                {.case_name = "single_channel_analog",
                 .filepath = binary_path,
                 .sparse_config = nlohmann::json::object(),
                 .expected_key_count = 1});
        addCase("binary", DM_DataType::Analog,
                {.case_name = "two_channel_tensor_backed",
                 .filepath = binary_path,
                 .sparse_config = nlohmann::json{{"num_channels", 2}, {"use_tensor_backed", true}},
                 .expected_key_count = 3});
        addCase("binary", DM_DataType::DigitalEvent,
                {.case_name = "ttl_events",
                 .filepath = binary_path,
                 .sparse_config = nlohmann::json{{"channel", 0}},
                 .expected_key_count = 1});
        addCase("binary", DM_DataType::DigitalInterval,
                {.case_name = "ttl_intervals",
                 .filepath = binary_path,
                 .sparse_config = nlohmann::json{{"channel", 1}},
                 .expected_key_count = 1});
        addCase("binary", DM_DataType::Time,
                {.case_name = "ttl_timeframe",
                 .filepath = binary_path,
                 .sparse_config = nlohmann::json{{"channel", 0}},
                 .expected_key_count = 1});
        addCase("uint16_length", DM_DataType::Time,
                {.case_name = "binary_length_timeframe",
                 .filepath = binary_path,
                 .sparse_config = nlohmann::json::object(),
                 .expected_key_count = 1});

        // 18. ("filename", Time)
        auto const filename_tf_dir = dir / "frames_dir";
        std::filesystem::create_directories(filename_tf_dir);
        {
            std::ofstream(filename_tf_dir / "img_0001.png") << "x";
            std::ofstream(filename_tf_dir / "img_0002.png") << "x";
            std::ofstream(filename_tf_dir / "img_0005.png") << "x";
        }
        addCase("filename", DM_DataType::Time,
                {.case_name = "filename_regex_timeframe",
                 .filepath = filename_tf_dir.string(),
                 .sparse_config = nlohmann::json{{"file_extension", ".png"}},
                 .expected_key_count = 1});

#ifdef ENABLE_CAPNPROTO
        auto const capnp_path = (dir / "lines.capnp").string();
        REQUIRE(registry.trySave("capnp", DM_DataType::Line, capnp_path,
                                 nlohmann::json::object(), &sample_lines)
                        .success);
        addCase("capnp", DM_DataType::Line,
                {.case_name = "capnp_line",
                 .filepath = capnp_path,
                 .sparse_config = nlohmann::json::object(),
                 .expected_key_count = 1});
#endif

#ifdef ENABLE_OPENCV
        auto const image_mask_dir = dir / "image_masks";
        std::filesystem::create_directories(image_mask_dir);
        REQUIRE(registry.trySave("image", DM_DataType::Mask, image_mask_dir.string(),
                                 nlohmann::json{{"image_width", 16},
                                                {"image_height", 16},
                                                {"overwrite_existing", true}},
                                 sample_masks.get())
                        .success);
        addCase("image", DM_DataType::Mask,
                {.case_name = "opencv_png_masks",
                 .filepath = image_mask_dir.string(),
                 .sparse_config = nlohmann::json::object(),
                 .expected_key_count = 1});
        addCase("image_sequence", DM_DataType::Media,
                {.case_name = "opencv_image_sequence_media_default",
                 .filepath = image_mask_dir.string(),
                 .sparse_config = nlohmann::json::object(),
                 .expected_key_count = 1});
        addCase("image_sequence", DM_DataType::Media,
                {.case_name = "opencv_image_sequence_media_gray",
                 .filepath = image_mask_dir.string(),
                 .sparse_config = nlohmann::json{{"file_extensions", ".png"},
                                                 {"display_format", "Gray"},
                                                 {"sort_by_name", true}},
                 .expected_key_count = 1});
#endif

#ifdef ENABLE_FFMPEG
        {
            std::filesystem::path const video_fixture =
                    std::filesystem::path(TEST_SOURCE_DIR) /
                    "tests/DataManager/data/Media/test_each_frame_number.mp4";
            REQUIRE(std::filesystem::exists(video_fixture));
            addCase("video", DM_DataType::Media,
                    {.case_name = "ffmpeg_video_media",
                     .filepath = video_fixture.string(),
                     .sparse_config = nlohmann::json::object(),
                     .expected_key_count = 1});
        }
#endif

#ifdef ENABLE_HDF5
        auto const h5_path = (dir / "contract_fixture.h5").string();
        {
            H5::H5File const file(h5_path, H5F_ACC_TRUNC);

            // Bit-packed TTL dataset: [0, 1, 1, 0, 2, 2, 0]
            // ch0 rising edge at 1; ch1 interval [4, 6]
            std::vector<uint8_t> const ttl = {0, 1, 1, 0, 2, 2, 0};
            hsize_t const n_ttl = ttl.size();
            H5::DataSpace const ttl_space(1, &n_ttl);
            file.createDataSet("ttl", H5::PredType::NATIVE_UINT8, ttl_space)
                    .write(ttl.data(), H5::PredType::NATIVE_UINT8);

            // Parallel double arrays for Analog & parallel DigitalEvent
            std::vector<double> const times = {0.0, 0.5, 1.0, 1.5};
            std::vector<double> const values = {10.0, 20.0, 30.0, 40.0};
            std::vector<double> const events = {0.0, 1.0, 0.0, 1.0};
            hsize_t const n_arr = times.size();
            H5::DataSpace const arr_space(1, &n_arr);
            file.createDataSet("times", H5::PredType::NATIVE_DOUBLE, arr_space)
                    .write(times.data(), H5::PredType::NATIVE_DOUBLE);
            file.createDataSet("values", H5::PredType::NATIVE_DOUBLE, arr_space)
                    .write(values.data(), H5::PredType::NATIVE_DOUBLE);
            file.createDataSet("events", H5::PredType::NATIVE_DOUBLE, arr_space)
                    .write(events.data(), H5::PredType::NATIVE_DOUBLE);

            // Ragged datasets for Mask & Line (/frames, /x, /y)
            std::vector<int> const frames = {1, 3};
            hsize_t const n_frames = frames.size();
            H5::DataSpace const frame_space(1, &n_frames);
            file.createDataSet("frames", H5::PredType::NATIVE_INT, frame_space)
                    .write(frames.data(), H5::PredType::NATIVE_INT);

            std::vector<float> const r0_x = {2.0f, 4.0f};
            std::vector<float> const r0_y = {3.0f, 5.0f};
            std::vector<float> const r1_x = {6.0f, 8.0f, 10.0f};
            std::vector<float> const r1_y = {7.0f, 9.0f, 11.0f};
            H5::VarLenType const vlen_float(H5::PredType::NATIVE_FLOAT);
            hvl_t x_vlen[2] = {
                    {r0_x.size(), const_cast<float *>(r0_x.data())},
                    {r1_x.size(), const_cast<float *>(r1_x.data())},
            };
            hvl_t y_vlen[2] = {
                    {r0_y.size(), const_cast<float *>(r0_y.data())},
                    {r1_y.size(), const_cast<float *>(r1_y.data())},
            };
            file.createDataSet("x", vlen_float, frame_space).write(x_vlen, vlen_float);
            file.createDataSet("y", vlen_float, frame_space).write(y_vlen, vlen_float);

            // 3D uint16 image stack for HDF5 MediaData ([2 frames, 4 height, 4 width])
            std::vector<uint16_t> const media_vol(std::size_t{2} * 4U * 4U, 1000U);
            hsize_t const media_dims[3] = {2, 4, 4};
            H5::DataSpace const media_space(3, media_dims);
            file.createDataSet("Data", H5::PredType::NATIVE_UINT16, media_space)
                    .write(media_vol.data(), H5::PredType::NATIVE_UINT16);
        }

        addCase("hdf5", DM_DataType::Mask,
                {.case_name = "hdf5_ragged_mask",
                 .filepath = h5_path,
                 .sparse_config = nlohmann::json{{"frame_key", "frames"},
                                                 {"x_key", "x"},
                                                 {"y_key", "y"}},
                 .expected_key_count = 1});
        addCase("hdf5", DM_DataType::Line,
                {.case_name = "hdf5_ragged_line",
                 .filepath = h5_path,
                 .sparse_config = nlohmann::json{{"frame_key", "frames"},
                                                 {"x_key", "x"},
                                                 {"y_key", "y"}},
                 .expected_key_count = 1});
        addCase("hdf5", DM_DataType::DigitalEvent,
                {.case_name = "hdf5_bitpacked_events",
                 .filepath = h5_path,
                 .sparse_config = nlohmann::json{{"data_key", "ttl"}, {"channel", 0}},
                 .expected_key_count = 1});
        addCase("hdf5", DM_DataType::DigitalEvent,
                {.case_name = "hdf5_parallel_array_events",
                 .filepath = h5_path,
                 .sparse_config = nlohmann::json{{"time_key", "times"},
                                                 {"event_key", "events"},
                                                 {"scale", 10.0}},
                 .expected_key_count = 1});
        addCase("hdf5", DM_DataType::DigitalInterval,
                {.case_name = "hdf5_bitpacked_intervals",
                 .filepath = h5_path,
                 .sparse_config = nlohmann::json{{"data_key", "ttl"}, {"channel", 1}},
                 .expected_key_count = 1});
        addCase("hdf5", DM_DataType::Analog,
                {.case_name = "hdf5_analog",
                 .filepath = h5_path,
                 .sparse_config = nlohmann::json{{"time_key", "times"},
                                                 {"value_key", "values"},
                                                 {"scale", 10.0}},
                 .expected_key_count = 1});
        addCase("hdf5", DM_DataType::Time,
                {.case_name = "hdf5_identity_timeframe",
                 .filepath = h5_path,
                 .sparse_config = nlohmann::json{{"data_key", "ttl"}},
                 .expected_key_count = 1});
        addCase("hdf5", DM_DataType::Media,
                {.case_name = "hdf5_3d_media_volume",
                 .filepath = h5_path,
                 .sparse_config = nlohmann::json{{"data_key", "Data"}},
                 .expected_key_count = 1});
#endif

#ifdef ENABLE_PARQUET
        auto const parquet_analog_path = (dir / "analog_contract.parquet").string();
        {
            AnalogTimeSeries const sample_analog(
                    std::vector<float>{1.5f, 2.5f, 3.5f},
                    std::vector<TimeFrameIndex>{TimeFrameIndex{0}, TimeFrameIndex{2}, TimeFrameIndex{5}});
            REQUIRE(registry.trySave("parquet", DM_DataType::Analog, parquet_analog_path,
                                     nlohmann::json::object(), &sample_analog)
                            .success);
        }
        addCase("parquet", DM_DataType::Analog,
                {.case_name = "parquet_analog_default",
                 .filepath = parquet_analog_path,
                 .sparse_config = nlohmann::json::object(),
                 .expected_key_count = 1});

        auto const parquet_points_path = (dir / "points_contract.parquet").string();
        {
            PointData sample_points;
            sample_points.addEntryAtTime(TimeFrameIndex{0}, Point2D<float>{10.25f, 20.5f}, EntityId{1}, NotifyObservers::No);
            sample_points.addEntryAtTime(TimeFrameIndex{3}, Point2D<float>{30.75f, 40.125f}, EntityId{2}, NotifyObservers::No);
            REQUIRE(registry.trySave("parquet", DM_DataType::Points, parquet_points_path,
                                     nlohmann::json{{"include_entity_id", true}}, &sample_points)
                            .success);
        }
        addCase("parquet", DM_DataType::Points,
                {.case_name = "parquet_points_default",
                 .filepath = parquet_points_path,
                 .sparse_config = nlohmann::json::object(),
                 .expected_key_count = 1});
        addCase("parquet", DM_DataType::Points,
                {.case_name = "parquet_points_with_entity_id",
                 .filepath = parquet_points_path,
                 .sparse_config = nlohmann::json{{"entity_id_column", "EntityID"}},
                 .expected_key_count = 1});

        auto const parquet_tensor_2d_path = (dir / "tensor_2d_contract.parquet").string();
        REQUIRE(registry.trySave("parquet", DM_DataType::Tensor, parquet_tensor_2d_path,
                                 nlohmann::json::object(), sample_tensor.get())
                        .success);
        addCase("parquet", DM_DataType::Tensor,
                {.case_name = "parquet_tensor_default",
                 .filepath = parquet_tensor_2d_path,
                 .sparse_config = nlohmann::json::object(),
                 .expected_key_count = 1});

        auto const parquet_tensor_3d_path = (dir / "tensor_3d_contract.parquet").string();
        {
            std::vector<float> const cube_vals = {
                    1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f,
                    7.0f, 8.0f, 9.0f, 10.0f, 11.0f, 12.0f};
            auto const sample_tensor_3d = TensorData::createND(
                    cube_vals,
                    {{"draw", 2}, {"frame", 3}, {"feature", 2}});
            REQUIRE(registry.trySave("parquet", DM_DataType::Tensor, parquet_tensor_3d_path,
                                     nlohmann::json{{"row_column", "frame"},
                                                    {"slice_column", "draw"}},
                                     &sample_tensor_3d)
                            .success);
        }
        addCase("parquet", DM_DataType::Tensor,
                {.case_name = "parquet_tensor_3d_custom_cols",
                 .filepath = parquet_tensor_3d_path,
                 .sparse_config = nlohmann::json{{"row_column", "frame"},
                                                 {"slice_column", "draw"}},
                 .expected_key_count = 1});
#endif
    }
};

struct LoadCommandRequest {
    std::string data_key;
    DM_DataType data_type;
    std::string format;
    std::string filepath;
    std::string options_json;
};

commands::CommandResult runLoadDataCommand(std::shared_ptr<DataManager> const & dm,
                                           commands::CommandRecorder * recorder,
                                           LoadCommandRequest const & req) {
    commands::LoadDataParams params;
    params.data_key = req.data_key;
    params.data_type = dataTypeToCommandString(req.data_type);
    params.format = req.format;
    params.filepath = req.filepath;

    if (!req.options_json.empty() && req.options_json != "{}") {
        auto parsed_opts = rfl::json::read<rfl::Generic>(req.options_json);
        REQUIRE(parsed_opts);
        params.format_options = std::move(parsed_opts.value());
    }

    commands::CommandContext ctx;
    ctx.data_manager = dm;
    ctx.observer = recorder;

    return commands::executeSingleCommand("LoadData", rfl::json::write(params), ctx);
}

std::string roundTripThroughAutoParamWidget(ParameterSchema const & schema,
                                            nlohmann::json const & sparse_config) {
    AutoParamWidget widget;
    widget.setSchema(schema);
    if (!sparse_config.empty()) {
        REQUIRE(widget.fromJson(sparse_config.dump()));
    }
    auto const ui_json_1 = widget.toJson();

    // Verify AutoParamWidget idempotence (toJson -> fromJson -> toJson)
    AutoParamWidget widget2;
    widget2.setSchema(schema);
    REQUIRE(widget2.fromJson(ui_json_1));
    auto const ui_json_2 = widget2.toJson();

    CHECK(parseNormalizedJson(ui_json_1) == parseNormalizedJson(ui_json_2));
    return ui_json_1;
}

}// namespace

TEST_CASE("Every registered LoaderInfo satisfies AutoParamWidget -> LoadData -> LoadConfigBuilder contract",
          "[IO][SchemaLoadContract][AutoParamWidget][LoadData]") {
    LoaderContractFixture const fixture;
    auto const & registry = LoaderRegistry::getInstance();
    auto const all_loaders = registry.getSupportedLoadFormats();
    REQUIRE_FALSE(all_loaders.empty());

    for (auto const & info: all_loaders) {
        std::string const label = info.format + " (" + dataTypeToCommandString(info.data_type) + ")";
        INFO("Checking registered loader: " << label);

        // 1. Registry Coverage Guard: every registered (format, data_type) must have a contract fixture
        auto const * mode_cases = fixture.findCases(info.format, info.data_type);
        REQUIRE(mode_cases != nullptr);
        REQUIRE_FALSE(mode_cases->empty());

        for (auto const & mc: *mode_cases) {
            INFO("Mode case: " << mc.case_name);

            // 2. Schema-Only Config Keys: zero shadow keys outside info.schema.fields
            REQUIRE(mc.sparse_config.is_object());
            for (auto const & [key, _]: mc.sparse_config.items()) {
                INFO("Verifying config key '" << key << "' exists in ParameterSchema for " << label);
                CHECK(info.schema.field(key) != nullptr);
            }

            // 3. AutoParamWidget JSON idempotence
            std::string const ui_json = roundTripThroughAutoParamWidget(info.schema, mc.sparse_config);

            // 4. Sparse-config vs UI-expanded-config execution equivalence via commands::LoadData
            auto dm_sparse = std::make_shared<DataManager>();
            auto const res_sparse = runLoadDataCommand(
                    dm_sparse, nullptr,
                    {.data_key = "contract_item",
                     .data_type = info.data_type,
                     .format = info.format,
                     .filepath = mc.filepath,
                     .options_json = mc.sparse_config.dump()});
            INFO("Sparse LoadData error: " << res_sparse.error_message);
            REQUIRE(res_sparse.success);

            auto dm_ui = std::make_shared<DataManager>();
            commands::CommandRecorder recorder;
            auto const res_ui = runLoadDataCommand(
                    dm_ui, &recorder,
                    {.data_key = "contract_item",
                     .data_type = info.data_type,
                     .format = info.format,
                     .filepath = mc.filepath,
                     .options_json = ui_json});
            INFO("UI-expanded LoadData error: " << res_ui.error_message << " | ui_json=" << ui_json);
            REQUIRE(res_ui.success);

            CHECK(res_ui.affected_keys.size() == mc.expected_key_count);
            CHECK(res_sparse.affected_keys == res_ui.affected_keys);

            // 5. CommandRecorder -> LoadConfigBuilder round-trip preserves format_options JSON
            auto const items = commands::extractLoadConfigItems(recorder, dm_ui.get());
            REQUIRE(items.size() == 1);
            commands::LoadConfigBuildOptions build_opts;
            build_opts.path_mode = commands::LoadConfigPathMode::Absolute;
            auto const seq = commands::buildLoadConfigSequence(items, build_opts);
            REQUIRE(seq.commands.size() == 1);
            auto const & cmd_params = seq.commands[0].parameters;
            REQUIRE(cmd_params.has_value());
            if (cmd_params.has_value()) {
                auto const exported_params =
                        rfl::json::read<commands::LoadDataParams>(rfl::json::write(*cmd_params));
                REQUIRE(exported_params);
                if (!info.schema.fields.empty()) {
                    REQUIRE(exported_params->format_options.has_value());
                    if (exported_params->format_options.has_value()) {
                        auto const exported_opts_str = rfl::json::write(*exported_params->format_options);
                        CHECK(parseNormalizedJson(exported_opts_str) == parseNormalizedJson(ui_json));
                    }
                }
            }
        }
    }
}

TEST_CASE("SchemaLoadContract semantic regression checks for Bugs 1, 2, 3, and csv_multi append_filename",
          "[IO][SchemaLoadContract][Regression]") {
    LoaderContractFixture const fixture;
    auto const & registry = LoaderRegistry::getInstance();

    auto findSchema = [&](std::string const & format, DM_DataType type) -> ParameterSchema {
        for (auto const & info: registry.getSupportedLoadFormats(type)) {
            if (info.format == format) {
                return info.schema;
            }
        }
        FAIL("Schema not found for format: " << format);
        return {};
    };

#ifdef ENABLE_HDF5
    SECTION("Bug 1: HDF5 DigitalEvent parallel-array and bit-packed modes both work after AutoParamWidget expansion") {
        auto const schema = findSchema("hdf5", DM_DataType::DigitalEvent);
        auto const * cases = fixture.findCases("hdf5", DM_DataType::DigitalEvent);
        REQUIRE(cases != nullptr);
        std::string const h5_path = cases->front().filepath;

        // Parallel-array mode (AutoParamWidget emits "data_key": "" alongside time_key/event_key)
        auto const parallel_ui_json = roundTripThroughAutoParamWidget(
                schema,
                nlohmann::json{{"time_key", "times"}, {"event_key", "events"}, {"scale", 10.0}});
        auto const parsed_parallel = nlohmann::json::parse(parallel_ui_json);
        REQUIRE(parsed_parallel.contains("data_key"));
        CHECK(parsed_parallel["data_key"].get<std::string>().empty());

        auto dm_parallel = std::make_shared<DataManager>();
        auto const res_parallel = runLoadDataCommand(
                dm_parallel, nullptr,
                {.data_key = "h5_ev",
                 .data_type = DM_DataType::DigitalEvent,
                 .format = "hdf5",
                 .filepath = h5_path,
                 .options_json = parallel_ui_json});
        INFO("HDF5 parallel error: " << res_parallel.error_message);
        REQUIRE(res_parallel.success);
        auto const ev_parallel = dm_parallel->getData<DigitalEventSeries>("h5_ev");
        REQUIRE(ev_parallel != nullptr);
        REQUIRE(ev_parallel->size() == 2);
        CHECK(ev_parallel->getStoredEvent(0) == TimeFrameIndex{5});
        CHECK(ev_parallel->getStoredEvent(1) == TimeFrameIndex{15});

        // Setting both data_key and time_key/event_key is rejected with a clear error
        auto dm_ambiguous = std::make_shared<DataManager>();
        auto const ambiguous_json = roundTripThroughAutoParamWidget(
                schema,
                nlohmann::json{{"data_key", "ttl"}, {"time_key", "times"}, {"event_key", "events"}});
        CHECK_FALSE(runLoadDataCommand(dm_ambiguous, nullptr,
                                       {.data_key = "h5_amb",
                                        .data_type = DM_DataType::DigitalEvent,
                                        .format = "hdf5",
                                        .filepath = h5_path,
                                        .options_json = ambiguous_json})
                            .success);
    }
#endif

    SECTION("Bug 2: DLC CSV loads all bodyparts with width/height by default and single bodypart on selection") {
        auto const schema = findSchema("dlc_csv", DM_DataType::Points);
        auto const * cases = fixture.findCases("dlc_csv", DM_DataType::Points);
        REQUIRE(cases != nullptr);
        std::string const dlc_path = cases->front().filepath;

        // Default UI options + width/height -> loads all 3 bodyparts with ImageSize applied to every PointData
        auto const all_ui_json = roundTripThroughAutoParamWidget(
                schema, nlohmann::json{{"width", 640}, {"height", 480}});
        auto dm_all = std::make_shared<DataManager>();
        auto const res_all = runLoadDataCommand(
                dm_all, nullptr,
                {.data_key = "dlc",
                 .data_type = DM_DataType::Points,
                 .format = "dlc_csv",
                 .filepath = dlc_path,
                 .options_json = all_ui_json});
        REQUIRE(res_all.success);
        REQUIRE(res_all.affected_keys.size() == 3);

        for (std::string const & bp: {"nose", "ear_l", "tail"}) {
            auto const pts = dm_all->getData<PointData>("dlc_" + bp);
            REQUIRE(pts != nullptr);
            CHECK(pts->getImageSize().width == 640);
            CHECK(pts->getImageSize().height == 480);
            CHECK(pts->getTimeCount() == 2);
        }

        // Single bodypart selection -> loads only ear_l with ear_l's coordinates (30, 40) at frame 0
        auto const single_ui_json = roundTripThroughAutoParamWidget(
                schema, nlohmann::json{{"all_bodyparts", false}, {"bodypart", "ear_l"}});
        auto dm_single = std::make_shared<DataManager>();
        dm_single->setTime(TimeKey("time"), std::make_shared<TimeFrame>(std::vector<int>{0, 1, 2}), true);
        auto const res_single = runLoadDataCommand(
                dm_single, nullptr,
                {.data_key = "dlc_ear",
                 .data_type = DM_DataType::Points,
                 .format = "dlc_csv",
                 .filepath = dlc_path,
                 .options_json = single_ui_json});
        REQUIRE(res_single.success);
        REQUIRE(res_single.affected_keys == std::vector<std::string>{"dlc_ear"});
        auto const ear_pts = dm_single->getData<PointData>("dlc_ear");
        REQUIRE(ear_pts != nullptr);
        auto const f0 = ear_pts->getAtTime(ClockTicks{0});
        REQUIRE(f0.size() == 1);
        CHECK(f0[0].x == Catch::Approx(30.0f));
        CHECK(f0[0].y == Catch::Approx(40.0f));
    }

    SECTION("Bug 3: csv_binary_state respects data_column when all_columns is false and batches when true") {
        auto const schema = findSchema("csv_binary_state", DM_DataType::DigitalInterval);
        auto const * cases = fixture.findCases("csv_binary_state", DM_DataType::DigitalInterval);
        REQUIRE(cases != nullptr);
        std::string const tsv_path = cases->front().filepath;

        // Single column (data_column = 2 -> ch1, interval [0, 1])
        auto const col2_ui_json = roundTripThroughAutoParamWidget(
                schema,
                nlohmann::json{{"header_lines_to_skip", 1}, {"time_column", 0}, {"data_column", 2}});
        auto dm_col2 = std::make_shared<DataManager>();
        auto const res_col2 = runLoadDataCommand(
                dm_col2, nullptr,
                {.data_key = "iv",
                 .data_type = DM_DataType::DigitalInterval,
                 .format = "csv_binary_state",
                 .filepath = tsv_path,
                 .options_json = col2_ui_json});
        REQUIRE(res_col2.success);
        REQUIRE(res_col2.affected_keys == std::vector<std::string>{"iv"});
        auto const iv_ch1 = dm_col2->getData<DigitalIntervalSeries>("iv");
        REQUIRE(iv_ch1 != nullptr);
        REQUIRE(iv_ch1->size() == 1);
        CHECK(iv_ch1->getStoredInterval(0).start == TimeFrameIndex{0});
        CHECK(iv_ch1->getStoredInterval(0).end == TimeFrameIndex{1});

        // All columns (all_columns = true -> iv_ch0 [1, 2] and iv_ch1 [0, 1])
        auto const all_ui_json = roundTripThroughAutoParamWidget(
                schema,
                nlohmann::json{{"header_lines_to_skip", 1}, {"time_column", 0}, {"all_columns", true}});
        auto dm_all = std::make_shared<DataManager>();
        auto const res_all = runLoadDataCommand(
                dm_all, nullptr,
                {.data_key = "iv",
                 .data_type = DM_DataType::DigitalInterval,
                 .format = "csv_binary_state",
                 .filepath = tsv_path,
                 .options_json = all_ui_json});
        REQUIRE(res_all.success);
        REQUIRE(res_all.affected_keys == std::vector<std::string>{"iv_ch0", "iv_ch1"});
        auto const loaded_ch0 = dm_all->getData<DigitalIntervalSeries>("iv_ch0");
        auto const loaded_ch1 = dm_all->getData<DigitalIntervalSeries>("iv_ch1");
        REQUIRE(loaded_ch0 != nullptr);
        REQUIRE(loaded_ch1 != nullptr);
        CHECK(loaded_ch0->getStoredInterval(0).start == TimeFrameIndex{1});
        CHECK(loaded_ch1->getStoredInterval(0).start == TimeFrameIndex{0});
    }

    SECTION("csv_multi DigitalEvent append_filename names series from file stems via AutoParamWidget") {
        auto const schema = findSchema("csv_multi", DM_DataType::DigitalEvent);
        auto const * cases = fixture.findCases("csv_multi", DM_DataType::DigitalEvent);
        REQUIRE(cases != nullptr);
        std::string const dir_path = cases->front().filepath;

        auto const stems_ui_json = roundTripThroughAutoParamWidget(
                schema, nlohmann::json{{"append_filename", true}});
        auto dm = std::make_shared<DataManager>();
        auto const res = runLoadDataCommand(
                dm, nullptr,
                {.data_key = "ev",
                 .data_type = DM_DataType::DigitalEvent,
                 .format = "csv_multi",
                 .filepath = dir_path,
                 .options_json = stems_ui_json});
        REQUIRE(res.success);
        CHECK(res.affected_keys == std::vector<std::string>{"ev_lick_left", "ev_lick_right"});
        REQUIRE(dm->getData<DigitalEventSeries>("ev_lick_left") != nullptr);
        REQUIRE(dm->getData<DigitalEventSeries>("ev_lick_right") != nullptr);
    }
}
