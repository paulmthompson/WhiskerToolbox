#include <algorithm>
#include <catch2/catch_test_macros.hpp>

#include "AnalogTimeSeries/Analog_Time_Series.hpp"
#include "AnalogTimeSeries/RaggedAnalogTimeSeries.hpp"
#include "DataManager.hpp"
#include "DigitalTimeSeries/Digital_Event_Series.hpp"
#include "DigitalTimeSeries/Digital_Interval_Series.hpp"
#include "Media/Media_Data.hpp"
#ifdef ENABLE_OPENCV
#include "Media/storage/ImageSequenceMediaStorage.hpp"
#include "Media/storage/MediaStorageWrapper.hpp"
#endif
#include "Lines/Line_Data.hpp"
#include "Masks/Mask_Data.hpp"
#include "Points/Point_Data.hpp"
#include "Tensors/DimensionDescriptor.hpp"
#include "Tensors/TensorData.hpp"
#include "TimeFrame/TimeIndexStorage.hpp"

TEST_CASE("DataManager - Create", "[DataManager]") {

    auto dm = DataManager();

    REQUIRE(dm.getKeys<PointData>().empty());
}

TEST_CASE("DataManager::setTime successfully registers TimeFrame objects", "[DataManager][TimeFrame]") {
    DataManager dm;

    SECTION("Register a new TimeFrame with a unique key") {
        auto timeframe = std::make_shared<TimeFrame>();
        bool result = dm.setTime(TimeKey("test_time"), timeframe);

        REQUIRE(result == true);
        REQUIRE(dm.getTime(TimeKey("test_time")) == timeframe);
        REQUIRE(dm.getTimeFrameKeys().size() == 2);// "time" exists by default + our new one
    }

    SECTION("Register multiple TimeFrames with different keys") {
        auto timeframe1 = std::make_shared<TimeFrame>();
        auto timeframe2 = std::make_shared<TimeFrame>();

        bool result1 = dm.setTime(TimeKey("time1"), timeframe1);
        bool result2 = dm.setTime(TimeKey("time2"), timeframe2);

        REQUIRE(result1 == true);
        REQUIRE(result2 == true);
        REQUIRE(dm.getTime(TimeKey("time1")) == timeframe1);
        REQUIRE(dm.getTime(TimeKey("time2")) == timeframe2);
        REQUIRE(dm.getTimeFrameKeys().size() == 3);// "time" exists by default + our 2 new ones
    }
}

TEST_CASE("DataManager::setTime handles error conditions", "[DataManager][TimeFrame][Error]") {
    DataManager dm;

    SECTION("Reject nullptr TimeFrame") {
        std::shared_ptr<TimeFrame> null_timeframe = nullptr;
        bool result = dm.setTime(TimeKey("null_time"), null_timeframe);

        REQUIRE(result == false);
        REQUIRE(dm.getTime(TimeKey("null_time")) == nullptr);
        REQUIRE(dm.getTimeFrameKeys().size() == 1);// Only "time" exists by default
    }

    SECTION("Reject duplicate key") {
        auto timeframe1 = std::make_shared<TimeFrame>();
        auto timeframe2 = std::make_shared<TimeFrame>();

        bool result1 = dm.setTime(TimeKey("duplicate"), timeframe1);
        bool result2 = dm.setTime(TimeKey("duplicate"), timeframe2);

        REQUIRE(result1 == true);
        REQUIRE(result2 == false);
        REQUIRE(dm.getTime(TimeKey("duplicate")) == timeframe1);// First one should remain
        REQUIRE(dm.getTimeFrameKeys().size() == 2);             // Only "time" and "duplicate" exist
    }
}

TEST_CASE("DataManager::getTime retrieves TimeFrame objects correctly", "[DataManager][TimeFrame]") {
    DataManager dm;

    SECTION("Get default TimeFrame") {
        // Default TimeFrame should exist and be valid
        auto default_time = dm.getTime();
        REQUIRE(default_time != nullptr);
    }

    SECTION("Get TimeFrame by key") {
        // Register a new TimeFrame
        auto custom_timeframe = std::make_shared<TimeFrame>();
        dm.setTime(TimeKey("custom_time"), custom_timeframe);

        // Retrieve it by key
        auto retrieved_timeframe = dm.getTime(TimeKey("custom_time"));
        REQUIRE(retrieved_timeframe == custom_timeframe);
    }

    SECTION("Getting non-existent TimeFrame returns nullptr") {
        auto non_existent = dm.getTime(TimeKey("non_existent_key"));
        REQUIRE(non_existent == nullptr);
    }
}

TEST_CASE("DataManager::setTimeFrame assigns TimeFrames to data objects", "[DataManager][TimeFrame]") {
    DataManager dm;
    // Add some test data
    auto custom_timeframe = std::make_shared<TimeFrame>();
    dm.setTime(TimeKey("custom_time"), custom_timeframe);
    dm.setData<PointData>("test_points", TimeKey("custom_time"));


    SECTION("Associate data with a valid time frame") {
        bool result = dm.setTimeKey("test_points", TimeKey("custom_time"));

        REQUIRE(result == true);
        REQUIRE(dm.getTimeKey("test_points") == TimeKey("custom_time"));
    }

    SECTION("Associate data with default time frame") {
        bool result = dm.setTimeKey("test_points", TimeKey("time"));

        REQUIRE(result == true);
        REQUIRE(dm.getTimeKey("test_points") == TimeKey("time"));
    }
}

TEST_CASE("DataManager::setTimeKey handles error conditions", "[DataManager][TimeFrame][Error]") {
    DataManager dm;
    dm.setData<PointData>("test_points", TimeKey("time"));

    SECTION("Invalid data key") {
        bool result = dm.setTimeKey("nonexistent_data", TimeKey("time"));

        REQUIRE(result == false);
    }

    SECTION("Invalid time key") {
        bool result = dm.setTimeKey("test_points", TimeKey("nonexistent_time"));

        REQUIRE(result == false);
        // Should keep the default time frame association
        REQUIRE(dm.getTimeKey("test_points") == TimeKey("time"));
    }
}

TEST_CASE("DataManager::getTimeKey retrieves TimeFrame associations correctly", "[DataManager][TimeFrame]") {
    DataManager dm;

    // Setup - create some data and time frames
    auto custom_timeframe = std::make_shared<TimeFrame>();
    dm.setTime(TimeKey("custom_time"), custom_timeframe);
    dm.setTimeKey("test_points", TimeKey("custom_time"));
    dm.setData<PointData>("test_points", TimeKey("custom_time"));


    SECTION("Get existing TimeFrame association") {
        TimeKey time_key = dm.getTimeKey("test_points");
        REQUIRE(time_key == TimeKey("custom_time"));
    }

    SECTION("Default TimeFrame association") {
        // Add new data without explicit TimeFrame
        dm.setData<PointData>("default_points", TimeKey("time"));

        // Should be associated with default "time"
        TimeKey time_key = dm.getTimeKey("default_points");
        REQUIRE(time_key == TimeKey("time"));
    }
}

TEST_CASE("DataManager::getTimeKey handles error conditions", "[DataManager][TimeFrame][Error]") {
    DataManager dm;

    SECTION("Non-existent data key") {
        TimeKey time_key = dm.getTimeKey("nonexistent_data");
        REQUIRE(time_key == TimeKey(""));
    }
}

TEST_CASE("DataManager::getTimeFrameKeys returns all TimeFrame keys", "[DataManager][TimeFrame]") {
    DataManager dm;

    SECTION("Default state contains only 'time' key") {
        auto keys = dm.getTimeFrameKeys();
        REQUIRE(keys.size() == 1);
        REQUIRE(keys[0] == TimeKey("time"));
    }

    SECTION("Adding TimeFrames updates the key list") {
        // Add two additional TimeFrames
        auto timeframe1 = std::make_shared<TimeFrame>();
        auto timeframe2 = std::make_shared<TimeFrame>();

        dm.setTime(TimeKey("custom_time1"), timeframe1);
        dm.setTime(TimeKey("custom_time2"), timeframe2);

        // Get the keys
        auto keys = dm.getTimeFrameKeys();

        // Check the size and contents
        REQUIRE(keys.size() == 3);

        // Check that all expected keys are present (order not guaranteed)
        auto has_key = [&keys](TimeKey const & key) {
            return std::ranges::find(keys, key) != keys.end();
        };

        REQUIRE(has_key(TimeKey("time")));
        REQUIRE(has_key(TimeKey("custom_time1")));
        REQUIRE(has_key(TimeKey("custom_time2")));
    }

    SECTION("Keys remain stable after modifications") {
        // Add a TimeFrame
        auto timeframe = std::make_shared<TimeFrame>();
        dm.setTime(TimeKey("custom_time"), timeframe);

        // Verify it's added
        {
            auto keys = dm.getTimeFrameKeys();
            REQUIRE(keys.size() == 2);
            REQUIRE(std::ranges::find(keys, TimeKey("custom_time")) != keys.end());
        }

        // Try to add a duplicate (which should fail)
        auto duplicate = std::make_shared<TimeFrame>();
        dm.setTime(TimeKey("custom_time"), duplicate);

        // Verify keys haven't changed
        {
            auto keys = dm.getTimeFrameKeys();
            REQUIRE(keys.size() == 2);// Still just 2 keys
            REQUIRE(std::ranges::find(keys, TimeKey("custom_time")) != keys.end());
        }
    }
}

TEST_CASE("DataManager::addCallbackToData registers callbacks with data objects", "[DataManager][Observer]") {
    DataManager dm;

    // Setup - create some test data
    dm.setData<PointData>("test_points", TimeKey("time"));

    SECTION("Successfully register callback to valid data") {
        bool callback_executed = false;
        auto callback = [&callback_executed]() { callback_executed = true; };

        int id = dm.addCallbackToData("test_points", callback);

        REQUIRE(id >= 0);// Valid ID is returned

        // Trigger the callback by modifying the data
        auto points = dm.getData<PointData>("test_points");
        points->notifyObservers();

        REQUIRE(callback_executed == true);
    }

    SECTION("Multiple callbacks can be registered") {
        int callback1_count = 0;
        int callback2_count = 0;

        auto callback1 = [&callback1_count]() { callback1_count++; };
        auto callback2 = [&callback2_count]() { callback2_count++; };

        int id1 = dm.addCallbackToData("test_points", callback1);
        int id2 = dm.addCallbackToData("test_points", callback2);

        REQUIRE(id1 >= 0);
        REQUIRE(id2 >= 0);
        REQUIRE(id1 != id2);// IDs should be unique

        // Trigger the callbacks
        auto points = dm.getData<PointData>("test_points");
        points->notifyObservers();

        REQUIRE(callback1_count == 1);
        REQUIRE(callback2_count == 1);
    }
}

TEST_CASE("DataManager::addCallbackToData handles error conditions", "[DataManager][Observer][Error]") {
    DataManager dm;

    SECTION("Returns -1 for non-existent data key") {
        bool callback_executed = false;
        auto callback = [&callback_executed]() { callback_executed = true; };

        int id = dm.addCallbackToData("nonexistent_data", callback);

        REQUIRE(id == -1);                  // Invalid ID indicates failure
        REQUIRE(callback_executed == false);// Callback should not have executed
    }
}

TEST_CASE("DataManager::removeCallbackFromData removes registered callbacks", "[DataManager][Observer]") {
    DataManager dm;

    // Setup - create some test data
    dm.setData<PointData>("test_points", TimeKey("time"));

    SECTION("Successfully remove registered callback") {
        // Setup - register a callback
        int callback_count = 0;
        auto callback = [&callback_count]() { callback_count++; };

        int id = dm.addCallbackToData("test_points", callback);
        REQUIRE(id >= 0);

        // Verify callback works before removal
        auto points = dm.getData<PointData>("test_points");
        points->notifyObservers();
        REQUIRE(callback_count == 1);

        // Remove the callback
        bool result = dm.removeCallbackFromData("test_points", id);
        REQUIRE(result == true);

        // Verify callback no longer works
        points->notifyObservers();
        REQUIRE(callback_count == 1);// Count should remain unchanged
    }

    SECTION("Removing one callback doesn't affect others") {
        // Setup - register two callbacks
        int callback1_count = 0;
        int callback2_count = 0;
        auto callback1 = [&callback1_count]() { callback1_count++; };
        auto callback2 = [&callback2_count]() { callback2_count++; };

        int id1 = dm.addCallbackToData("test_points", callback1);
        int id2 = dm.addCallbackToData("test_points", callback2);

        // Remove the first callback
        bool result = dm.removeCallbackFromData("test_points", id1);
        REQUIRE(result == true);

        // Verify only the second callback works
        auto points = dm.getData<PointData>("test_points");
        points->notifyObservers();

        REQUIRE(callback1_count == 0);// First callback removed
        REQUIRE(callback2_count == 1);// Second callback still active
    }
}

TEST_CASE("DataManager::removeCallbackFromData handles error conditions", "[DataManager][Observer][Error]") {
    DataManager dm;

    SECTION("Returns false for non-existent data key") {
        bool result = dm.removeCallbackFromData("nonexistent_data", 1);
        REQUIRE(result == false);
    }

    SECTION("Handles invalid callback ID gracefully") {
        // Setup - create test data
        dm.setData<PointData>("test_points", TimeKey("time"));

        // Try to remove a callback that doesn't exist
        bool result = dm.removeCallbackFromData("test_points", 9999);

        // The operation should still "succeed" in the sense that we found the data
        // even though the specific callback ID might not exist
        REQUIRE(result == true);

        // The exact behavior with invalid callback IDs depends on the removeObserver implementation
        // but at minimum we should verify it doesn't crash
    }
}

TEST_CASE("DataManager::addObserver registers callbacks for state changes", "[DataManager][Observer]") {
    DataManager dm;

    SECTION("Observer is called when data is added") {
        int callback_count = 0;
        auto callback = [&callback_count]() { callback_count++; };

        // Register the callback
        dm.addObserver(callback);

        // Add data which should trigger the callback
        dm.setData<PointData>("test_points", TimeKey("time"));

        REQUIRE(callback_count == 1);

        // Add another data object, should trigger again
        dm.setData<PointData>("more_points", TimeKey("time"));

        REQUIRE(callback_count == 2);
    }

    SECTION("Multiple observers are all called") {
        int callback1_count = 0;
        int callback2_count = 0;

        auto callback1 = [&callback1_count]() { callback1_count++; };
        auto callback2 = [&callback2_count]() { callback2_count++; };

        // Register both callbacks
        dm.addObserver(callback1);
        dm.addObserver(callback2);

        // Trigger notification
        dm.setData<PointData>("test_points", TimeKey("time"));

        // Both callbacks should be called
        REQUIRE(callback1_count == 1);
        REQUIRE(callback2_count == 1);
    }

    SECTION("Callbacks are called for various state changes") {
        int notification_count = 0;
        auto callback = [&notification_count]() { notification_count++; };

        dm.addObserver(callback);

        // Different operations that should trigger notifications
        dm.setData<PointData>("points", TimeKey("time"));
        REQUIRE(notification_count == 1);

        // Adding with custom TimeFrame - setTime now also notifies observers
        auto custom_time = std::make_shared<TimeFrame>();
        dm.setTime(TimeKey("custom_time"), custom_time);
        REQUIRE(notification_count == 2);// setTime triggers notification

        dm.setData<PointData>("points2", std::make_shared<PointData>(), TimeKey("custom_time"));
        REQUIRE(notification_count == 3);// setData triggers notification

        // Using variant form
        DataTypeVariant variant = std::make_shared<PointData>();
        dm.setData("variant_points", variant, TimeKey("custom_time"));
        REQUIRE(notification_count == 4);
    }

    SECTION("Observer captures state correctly") {
        std::vector<std::string> observed_keys;

        auto callback = [&dm, &observed_keys]() {
            // Capture the current set of keys when notified
            auto keys = dm.getAllKeys();
            observed_keys = keys;
        };

        dm.addObserver(callback);

        // Add data to trigger the callback
        dm.setData<PointData>("test_points", TimeKey("time"));

        // The observer should have captured the keys including our new one
        // (plus "media" which exists by default)
        REQUIRE(observed_keys.size() == 2);
        REQUIRE(std::ranges::find(observed_keys, "test_points") != observed_keys.end());
    }
}

TEST_CASE("DataManager::getAllKeys returns all data keys", "[DataManager]") {
    DataManager dm;

    SECTION("Default state contains only 'media' key") {
        auto keys = dm.getAllKeys();
        REQUIRE(keys.size() == 1);
        REQUIRE(keys[0] == "media");
    }

    SECTION("Adding data objects updates the key list") {
        // Add various data objects
        dm.setData<PointData>("points1", TimeKey("time"));
        dm.setData<PointData>("points2", TimeKey("time"));
        dm.setData<LineData>("line1", TimeKey("time"));

        // Get the keys
        auto keys = dm.getAllKeys();

        // Check the size and contents
        REQUIRE(keys.size() == 4);// 3 new keys + "media"

        // Check that all expected keys are present (order not guaranteed)
        auto has_key = [&keys](std::string const & key) {
            return std::ranges::find(keys, key) != keys.end();
        };

        REQUIRE(has_key("media"));
        REQUIRE(has_key("points1"));
        REQUIRE(has_key("points2"));
        REQUIRE(has_key("line1"));
    }

    SECTION("Keys reflect changes to data collection") {
        // Add and then remove a data object
        dm.setData<PointData>("temporary", TimeKey("time"));

        // First check that the key exists
        {
            auto keys = dm.getAllKeys();
            REQUIRE(keys.size() == 2);// "media" + "temporary"
            REQUIRE(std::ranges::find(keys, "temporary") != keys.end());
        }

        // Then remove it (assuming there's a removeData method, if not, this section would need to be adjusted)
        // dm.removeData("temporary");

        // For now, we'll just test addition of data
        dm.setData<LineData>("permanent", TimeKey("time"));

        // Check the updated keys
        auto keys = dm.getAllKeys();
        REQUIRE(std::ranges::find(keys, "permanent") != keys.end());
    }
}

TEST_CASE("DataManager::getKeys returns keys of the specified data type", "[DataManager]") {
    DataManager dm;

    SECTION("Empty DataManager returns empty vector for any type") {
        REQUIRE(dm.getKeys<PointData>().empty());
        REQUIRE(dm.getKeys<LineData>().empty());
    }

    SECTION("Returns only keys matching the requested type") {
        // Add various data objects
        dm.setData<PointData>("points1", TimeKey("time"));
        dm.setData<PointData>("points2", TimeKey("time"));
        dm.setData<LineData>("line1", TimeKey("time"));
        dm.setData<MaskData>("mask1", TimeKey("time"));

        // Get point keys
        auto point_keys = dm.getKeys<PointData>();
        REQUIRE(point_keys.size() == 2);
        REQUIRE(std::ranges::find(point_keys, "points1") != point_keys.end());
        REQUIRE(std::ranges::find(point_keys, "points2") != point_keys.end());
        REQUIRE(std::ranges::find(point_keys, "line1") == point_keys.end());

        // Get line keys
        auto line_keys = dm.getKeys<LineData>();
        REQUIRE(line_keys.size() == 1);
        REQUIRE(std::ranges::find(line_keys, "line1") != line_keys.end());

        // Get mask keys
        auto mask_keys = dm.getKeys<MaskData>();
        REQUIRE(mask_keys.size() == 1);
        REQUIRE(std::ranges::find(mask_keys, "mask1") != mask_keys.end());
    }

    SECTION("Returns correct default keys") {
        // By default, the DataManager has a MediaData object with key "media"
        auto media_keys = dm.getKeys<MediaData>();
        REQUIRE(media_keys.size() == 1);
        REQUIRE(media_keys[0] == "media");

        // But no default PointData
        auto point_keys = dm.getKeys<PointData>();
        REQUIRE(point_keys.empty());
    }

    SECTION("Updates after adding new data") {
        // Start with no point data
        REQUIRE(dm.getKeys<PointData>().empty());

        // Add a point data object
        dm.setData<PointData>("dynamic_points", TimeKey("time"));

        // Check that it appears in the keys
        auto point_keys = dm.getKeys<PointData>();
        REQUIRE(point_keys.size() == 1);
        REQUIRE(point_keys[0] == "dynamic_points");
    }

    SECTION("Handles different template types") {
        // Add data of various types
        dm.setData<PointData>("test_points", TimeKey("time"));
        dm.setData<LineData>("test_line", TimeKey("time"));

        // Test with non-standard data types (that may be added later)
        // For now, we'll use the existing types
        REQUIRE(dm.getKeys<PointData>().size() == 1);
        REQUIRE(dm.getKeys<LineData>().size() == 1);

        // No data of these types should exist yet
        REQUIRE(dm.getKeys<DigitalEventSeries>().empty());
        REQUIRE(dm.getKeys<TensorData>().empty());
    }
}

TEST_CASE("DataManager::getType returns correct data types", "[DataManager][getType]") {
    DataManager dm;

    SECTION("Default media type") {
        // By default, DataManager has an empty MediaData with key "media"
        REQUIRE(dm.getType("media") == DM_DataType::Media);
    }

#ifdef ENABLE_OPENCV
    SECTION("Image-sequence MediaData type detection") {
        // Create image-sequence MediaData object without loading from folder
        auto image_data = std::make_shared<MediaData>(
                MediaStorageWrapper{ImageSequenceMediaStorage{}});
        dm.setData<MediaData>("test_images", image_data, TimeKey("time"));

        // getType identifies all MediaData backends uniformly as DM_DataType::Media
        REQUIRE(dm.getType("test_images") == DM_DataType::Media);
        REQUIRE(dm.getType("test_images") != DM_DataType::Unknown);

        // Storage backend category distinguishes image sequences from video/empty
        auto fetched = dm.getData<MediaData>("test_images");
        REQUIRE(fetched != nullptr);
        REQUIRE(fetched->getMediaType() == MediaData::MediaType::Images);
        REQUIRE(fetched->getStorageType() == MediaStorageType::Images);
    }
#endif

    SECTION("All supported data types") {
        // Test all data types that getType should recognize

        // Points
        dm.setData<PointData>("test_points", TimeKey("time"));
        REQUIRE(dm.getType("test_points") == DM_DataType::Points);

        // Lines
        dm.setData<LineData>("test_lines", TimeKey("time"));
        REQUIRE(dm.getType("test_lines") == DM_DataType::Line);

        // Masks
        dm.setData<MaskData>("test_mask", TimeKey("time"));
        REQUIRE(dm.getType("test_mask") == DM_DataType::Mask);
    }

    SECTION("Non-existent key returns Unknown") {
        // Test behavior for keys that don't exist
        REQUIRE(dm.getType("nonexistent_key") == DM_DataType::Unknown);
        REQUIRE(dm.getType("") == DM_DataType::Unknown);
        REQUIRE(dm.getType("another_missing_key") == DM_DataType::Unknown);
    }
}

TEST_CASE("setData overwrite notifies deletion before addition", "[DataManager][overwrite]") {
    DataManager dm;

    SECTION("Template setData<T>(key, shared_ptr) overwrites with two notifications") {
        auto pts1 = std::make_shared<PointData>();
        dm.setData<PointData>("t", pts1, TimeKey("time"));

        int notify_count = 0;
        bool saw_key_absent = false;
        auto obs_id = dm.addObserver([&]() {
            notify_count++;
            if (!dm.getDataVariant("t").has_value()) {
                saw_key_absent = true;
            }
        });

        // Overwrite with a different shared_ptr
        auto pts2 = std::make_shared<PointData>();
        dm.setData<PointData>("t", pts2, TimeKey("time"));

        // Should have been notified twice: once for removal, once for addition
        REQUIRE(notify_count == 2);
        // During the first notification the key was absent
        REQUIRE(saw_key_absent);
        // After setData completes, the key holds the new object
        REQUIRE(dm.getDataVariant("t").has_value());

        dm.removeObserver(obs_id);
    }

    SECTION("Variant setData overwrites with two notifications") {
        auto pts1 = std::make_shared<PointData>();
        dm.setData("t", DataTypeVariant{pts1}, TimeKey("time"));

        int notify_count = 0;
        bool saw_key_absent = false;
        auto obs_id = dm.addObserver([&]() {
            notify_count++;
            if (!dm.getDataVariant("t").has_value()) {
                saw_key_absent = true;
            }
        });

        auto pts2 = std::make_shared<PointData>();
        dm.setData("t", DataTypeVariant{pts2}, TimeKey("time"));

        REQUIRE(notify_count == 2);
        REQUIRE(saw_key_absent);

        dm.removeObserver(obs_id);
    }

    SECTION("Template setData<T>(key, time_key) overwrites with two notifications") {
        dm.setData<PointData>("t", TimeKey("time"));

        int notify_count = 0;
        bool saw_key_absent = false;
        auto obs_id = dm.addObserver([&]() {
            notify_count++;
            if (!dm.getDataVariant("t").has_value()) {
                saw_key_absent = true;
            }
        });

        dm.setData<PointData>("t", TimeKey("time"));

        REQUIRE(notify_count == 2);
        REQUIRE(saw_key_absent);

        dm.removeObserver(obs_id);
    }

    SECTION("First setData on new key notifies only once") {
        int notify_count = 0;
        auto obs_id = dm.addObserver([&]() { notify_count++; });

        auto pts = std::make_shared<PointData>();
        dm.setData<PointData>("fresh", pts, TimeKey("time"));

        REQUIRE(notify_count == 1);

        dm.removeObserver(obs_id);
    }

    SECTION("Per-object callback on old data is orphaned after overwrite") {
        auto pts1 = std::make_shared<PointData>();
        dm.setData<PointData>("t", pts1, TimeKey("time"));

        // Register a per-object callback on pts1 through DataManager
        int per_obj_count = 0;
        (void) dm.addCallbackToData("t", [&]() { per_obj_count++; });

        // Overwrite — the old shared_ptr (and its ObserverData) is destroyed
        auto pts2 = std::make_shared<PointData>();
        dm.setData<PointData>("t", pts2, TimeKey("time"));

        // Notify through the new object — old callback should NOT fire
        dm.getData<PointData>("t")->notifyObservers();
        REQUIRE(per_obj_count == 0);
    }
}

TEST_CASE("DataManager::removeTime notifies manager observers on removal", "[DataManager][TimeFrame][Observer]") {
    DataManager dm;
    REQUIRE(dm.setTime(TimeKey("aux_clock"), std::make_shared<TimeFrame>(std::vector<int>{0, 10, 20})));

    int notify_count = 0;
    int const obs_id = dm.addObserver([&]() { ++notify_count; });

    CHECK(dm.removeTime(TimeKey("aux_clock")));
    CHECK(notify_count == 1);

    // Removing a missing clock must not fire spurious notifications
    CHECK_FALSE(dm.removeTime(TimeKey("aux_clock")));
    CHECK(notify_count == 1);

    dm.removeObserver(obs_id);
}

TEST_CASE("DataManager::getStorageTimeBounds queries storage TimeFrameIndex bounds across all container families",
          "[DataManager][TimeFrame][StorageTimeBounds]") {
    DataManager dm;
    auto const stub_clock = std::make_shared<TimeFrame>();
    REQUIRE(dm.setTime(TimeKey("stub_clk"), stub_clock));

    CHECK_FALSE(dm.getStorageTimeBounds(EntityId{0}).has_value());
    CHECK_FALSE(dm.getStorageTimeBounds("nonexistent_key").has_value());
    // Default "media" has 0 frames -> std::nullopt
    CHECK_FALSE(dm.getStorageTimeBounds("media").has_value());

    SECTION("RaggedTimeSeries families (PointData, LineData, MaskData, RaggedAnalogTimeSeries)") {
        dm.setData<PointData>("empty_pts", TimeKey("stub_clk"));
        CHECK_FALSE(dm.getStorageTimeBounds("empty_pts").has_value());

        auto pt_builder = PointData::builder();
        pt_builder.append(TimeFrameIndex{12}, Point2D<float>{1.0f, 2.0f});
        pt_builder.append(TimeFrameIndex{5}, Point2D<float>{3.0f, 4.0f});
        pt_builder.append(TimeFrameIndex{44}, Point2D<float>{5.0f, 6.0f});
        dm.setData<PointData>("pts", std::move(pt_builder).build(), TimeKey("stub_clk"));

        auto const pt_bounds = dm.getStorageTimeBounds("pts");
        REQUIRE(pt_bounds.has_value());
        if (pt_bounds.has_value()) {
            CHECK(pt_bounds->index_bounds == TimeFrameInterval{TimeFrameIndex{5}, TimeFrameIndex{44}});
            CHECK(pt_bounds->time_frame == stub_clock);
        }

        auto line_builder = LineData::builder();
        line_builder.append(TimeFrameIndex{3}, Line2D(std::vector<float>{0.0f, 1.0f}, std::vector<float>{0.0f, 1.0f}));
        line_builder.append(TimeFrameIndex{19}, Line2D(std::vector<float>{1.0f, 2.0f}, std::vector<float>{1.0f, 2.0f}));
        dm.setData<LineData>("lines", std::move(line_builder).build(), TimeKey("stub_clk"));
        auto const line_bounds = dm.getStorageTimeBounds("lines");
        REQUIRE(line_bounds.has_value());
        if (line_bounds.has_value()) {
            CHECK(line_bounds->index_bounds == TimeFrameInterval{TimeFrameIndex{3}, TimeFrameIndex{19}});
        }

        auto mask_builder = MaskData::builder();
        mask_builder.append(TimeFrameIndex{8}, Mask2D(std::vector<uint32_t>{1U}, std::vector<uint32_t>{2U}));
        dm.setData<MaskData>("masks", std::move(mask_builder).build(), TimeKey("stub_clk"));
        auto const mask_bounds = dm.getStorageTimeBounds("masks");
        REQUIRE(mask_bounds.has_value());
        if (mask_bounds.has_value()) {
            CHECK(mask_bounds->index_bounds == TimeFrameInterval{TimeFrameIndex{8}, TimeFrameIndex{8}});
        }

        auto ragged_analog_builder = RaggedAnalogTimeSeries::builder();
        ragged_analog_builder.append(TimeFrameIndex{7}, 1.5f);
        ragged_analog_builder.append(TimeFrameIndex{21}, 2.5f);
        dm.setData<RaggedAnalogTimeSeries>(
                "ragged_analog", std::move(ragged_analog_builder).build(), TimeKey("stub_clk"));
        auto const ra_bounds = dm.getStorageTimeBounds("ragged_analog");
        REQUIRE(ra_bounds.has_value());
        if (ra_bounds.has_value()) {
            CHECK(ra_bounds->index_bounds == TimeFrameInterval{TimeFrameIndex{7}, TimeFrameIndex{21}});
        }
    }

    SECTION("AnalogTimeSeries (empty, dense, and sparse)") {
        dm.setData<AnalogTimeSeries>("empty_analog", TimeKey("stub_clk"));
        CHECK_FALSE(dm.getStorageTimeBounds("empty_analog").has_value());

        auto sparse_analog = std::make_shared<AnalogTimeSeries>(
                std::vector<float>{1.0f, 2.0f, 3.0f},
                std::vector<TimeFrameIndex>{TimeFrameIndex{10}, TimeFrameIndex{25}, TimeFrameIndex{100}});
        dm.setData<AnalogTimeSeries>("sparse_analog", sparse_analog, TimeKey("stub_clk"));

        auto const bounds = dm.getStorageTimeBounds("sparse_analog");
        REQUIRE(bounds.has_value());
        if (bounds.has_value()) {
            CHECK(bounds->index_bounds == TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{100}});
            CHECK(bounds->time_frame == stub_clock);
        }
    }

    SECTION("DigitalEventSeries (absolute vs trial-relative) and DigitalIntervalSeries (Disjoint vs Overlapping)") {
        dm.setData<DigitalEventSeries>("empty_ev", TimeKey("stub_clk"));
        CHECK_FALSE(dm.getStorageTimeBounds("empty_ev").has_value());

        auto events = std::make_shared<DigitalEventSeries>(
                std::vector<TimeFrameIndex>{TimeFrameIndex{4}, TimeFrameIndex{17}, TimeFrameIndex{63}});
        dm.setData<DigitalEventSeries>("ev", events, TimeKey("stub_clk"));
        auto const ev_bounds = dm.getStorageTimeBounds("ev");
        REQUIRE(ev_bounds.has_value());
        if (ev_bounds.has_value()) {
            CHECK(ev_bounds->index_bounds == TimeFrameInterval{TimeFrameIndex{4}, TimeFrameIndex{63}});
        }

        auto rel_events = DigitalEventSeries::createFromRelativeClockTicks(
                std::vector<ClockTicks>{ClockTicks{-10}, ClockTicks{5}});
        CHECK_FALSE(rel_events->storageTimeBounds().has_value());
        dm.setData<DigitalEventSeries>("rel_ev", rel_events, TimeKey("stub_clk"));
        CHECK_FALSE(dm.getStorageTimeBounds("rel_ev").has_value());

        auto disjoint_iv = std::make_shared<DigitalIntervalSeries>(
                std::vector<TimeFrameInterval>{
                        TimeFrameInterval{TimeFrameIndex{5}, TimeFrameIndex{12}},
                        TimeFrameInterval{TimeFrameIndex{20}, TimeFrameIndex{35}}});
        dm.setData<DigitalIntervalSeries>("disjoint_iv", disjoint_iv, TimeKey("stub_clk"));
        auto const disjoint_bounds = dm.getStorageTimeBounds("disjoint_iv");
        REQUIRE(disjoint_bounds.has_value());
        if (disjoint_bounds.has_value()) {
            CHECK(disjoint_bounds->index_bounds == TimeFrameInterval{TimeFrameIndex{5}, TimeFrameIndex{35}});
        }

        // Overlapping layout where the FIRST interval [2, 500] dominates the max end while the
        // last sorted interval [30, 40] ends much earlier.
        auto overlapping_iv = DigitalIntervalSeries::createOverlapping(
                std::vector<TimeFrameInterval>{
                        TimeFrameInterval{TimeFrameIndex{2}, TimeFrameIndex{500}},
                        TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}},
                        TimeFrameInterval{TimeFrameIndex{30}, TimeFrameIndex{40}}},
                nullptr);
        dm.setData<DigitalIntervalSeries>("overlapping_iv", overlapping_iv, TimeKey("stub_clk"));
        auto const overlap_bounds = dm.getStorageTimeBounds("overlapping_iv");
        REQUIRE(overlap_bounds.has_value());
        if (overlap_bounds.has_value()) {
            CHECK(overlap_bounds->index_bounds == TimeFrameInterval{TimeFrameIndex{2}, TimeFrameIndex{500}});
        }
    }

    SECTION("MediaData and TensorData across all four RowTypes") {
        auto media = dm.getData<MediaData>("media");
        REQUIRE(media != nullptr);
        media->setTotalFrameCount(120);
        auto const media_bounds = dm.getStorageTimeBounds("media");
        REQUIRE(media_bounds.has_value());
        if (media_bounds.has_value()) {
            CHECK(media_bounds->index_bounds == TimeFrameInterval{TimeFrameIndex{0}, TimeFrameIndex{119}});
        }

        // RowType::TimeFrameIndex -> bounds from TimeIndexStorage
        auto ts = TimeIndexStorageFactory::createFromTimeIndices(
                std::vector<TimeFrameIndex>{TimeFrameIndex{3}, TimeFrameIndex{9}, TimeFrameIndex{27}});
        auto time_tensor = std::make_shared<TensorData>(TensorData::createTimeSeries2D(
                std::vector<float>{1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f}, 3U, 2U, std::move(ts), nullptr));
        dm.setData<TensorData>("time_tensor", time_tensor, TimeKey("stub_clk"));
        auto const tt_bounds = dm.getStorageTimeBounds("time_tensor");
        REQUIRE(tt_bounds.has_value());
        if (tt_bounds.has_value()) {
            CHECK(tt_bounds->index_bounds == TimeFrameInterval{TimeFrameIndex{3}, TimeFrameIndex{27}});
        }

        // RowType::Interval -> [min start, max end] even when intervals are unsorted/overlapping
        auto iv_tensor = std::make_shared<TensorData>(TensorData::createFromIntervals(
                std::vector<float>{1.0f, 2.0f, 3.0f},
                3U,
                1U,
                std::vector<TimeFrameInterval>{
                        TimeFrameInterval{TimeFrameIndex{10}, TimeFrameIndex{20}},
                        TimeFrameInterval{TimeFrameIndex{4}, TimeFrameIndex{80}},
                        TimeFrameInterval{TimeFrameIndex{15}, TimeFrameIndex{30}}},
                nullptr));
        dm.setData<TensorData>("iv_tensor", iv_tensor, TimeKey("stub_clk"));
        auto const ivt_bounds = dm.getStorageTimeBounds("iv_tensor");
        REQUIRE(ivt_bounds.has_value());
        if (ivt_bounds.has_value()) {
            CHECK(ivt_bounds->index_bounds == TimeFrameInterval{TimeFrameIndex{4}, TimeFrameIndex{80}});
        }

        // RowType::Ordinal (2D and 3D) -> std::nullopt
        auto ord_tensor = std::make_shared<TensorData>(
                TensorData::createOrdinal2D(std::vector<float>{1.0f, 2.0f, 3.0f, 4.0f}, 2U, 2U));
        dm.setData<TensorData>("ord_tensor", ord_tensor, TimeKey("stub_clk"));
        CHECK_FALSE(dm.getStorageTimeBounds("ord_tensor").has_value());

        auto nd_tensor = std::make_shared<TensorData>(TensorData::createND(
                std::vector<float>(12U, 0.0f),
                std::vector<AxisDescriptor>{{"slice", 3U}, {"row", 2U}, {"col", 2U}}));
        dm.setData<TensorData>("nd_tensor", nd_tensor, TimeKey("stub_clk"));
        CHECK_FALSE(dm.getStorageTimeBounds("nd_tensor").has_value());

        // RowType::EntityId -> std::nullopt
        auto eid_tensor = std::make_shared<TensorData>(TensorData::createFromEntityIds(
                std::vector<float>{1.0f, 2.0f},
                2U,
                1U,
                std::vector<EntityId>{EntityId{101}, EntityId{102}},
                nullptr));
        dm.setData<TensorData>("eid_tensor", eid_tensor, TimeKey("stub_clk"));
        CHECK_FALSE(dm.getStorageTimeBounds("eid_tensor").has_value());
    }
}

TEST_CASE("DataManager::setTime overwrite repoints TensorData RowDescriptor TimeFrame and invalidates lazy caches",
          "[DataManager][TimeFrame][TensorData]") {
    DataManager dm;
    auto old_tf = std::make_shared<TimeFrame>(std::vector<int>{0, 10, 20, 30});
    auto fast_tf = std::make_shared<TimeFrame>(std::vector<int>{0, 1, 2, 3, 4, 5});
    REQUIRE(dm.setTime(TimeKey("time"), old_tf, /*overwrite=*/true));
    REQUIRE(dm.setTime(TimeKey("fast_clk"), fast_tf, /*overwrite=*/true));

    // Tensor registered on "time" with row clock == old_tf (lazy column to check cache invalidation)
    int lazy_evals = 0;
    std::vector<ColumnSource> cols;
    cols.push_back(ColumnSource{
            .name = "val",
            .provider = [&lazy_evals]() -> std::vector<float> {
                ++lazy_evals;
                return std::vector<float>(4U, static_cast<float>(lazy_evals));
            },
            .cache = {}});
    auto same_clk_td = std::make_shared<TensorData>(TensorData::createFromLazyColumns(
            4U,
            std::move(cols),
            RowDescriptor::fromTimeIndices(
                    TimeIndexStorageFactory::createDenseFromZero(4U), old_tf)));
    dm.setData<TensorData>("same_clk_td", same_clk_td, TimeKey("time"));
    REQUIRE(same_clk_td->getColumn("val")[0] == 1.0f);
    REQUIRE(lazy_evals == 1);

    // Cross-clock tensor registered under "fast_clk" whose row descriptor still references old_tf
    auto cross_clk_td = std::make_shared<TensorData>(TensorData::createTimeSeries2D(
            std::vector<float>{1.0f, 2.0f, 3.0f, 4.0f},
            4U,
            1U,
            TimeIndexStorageFactory::createDenseFromZero(4U),
            old_tf));
    dm.setData<TensorData>("cross_clk_td", cross_clk_td, TimeKey("fast_clk"));
    REQUIRE(cross_clk_td->getTimeFrame() == fast_tf);
    REQUIRE(cross_clk_td->rows().timeFrame() == old_tf);

    int same_obs_hits = 0;
    int cross_obs_hits = 0;
    int const same_cb = same_clk_td->addObserver([&same_obs_hits]() { ++same_obs_hits; });
    int const cross_cb = cross_clk_td->addObserver([&cross_obs_hits]() { ++cross_obs_hits; });

    // Overwrite "time" with unit-stride TimeFrame
    auto new_tf = std::make_shared<TimeFrame>(std::vector<int>{0, 1, 2, 3});
    REQUIRE(dm.setTime(TimeKey("time"), new_tf, /*overwrite=*/true));

    CHECK(same_clk_td->getTimeFrame() == new_tf);
    CHECK(same_clk_td->rows().timeFrame() == new_tf);
    CHECK(same_obs_hits == 1);
    CHECK(same_clk_td->getColumn("val")[0] == 2.0f);
    CHECK(lazy_evals == 2);

    // Cross-clock tensor keeps container clock == fast_tf but repoints its row clock from old_tf -> new_tf
    CHECK(cross_clk_td->getTimeFrame() == fast_tf);
    CHECK(cross_clk_td->rows().timeFrame() == new_tf);
    CHECK(cross_obs_hits == 1);

    // setTimeKey on same_clk_td updates both container and row clocks; cross_clk_td keeps its distinct row clock
    REQUIRE(dm.setTimeKey("same_clk_td", TimeKey("fast_clk")));
    CHECK(same_clk_td->getTimeFrame() == fast_tf);
    CHECK(same_clk_td->rows().timeFrame() == fast_tf);

    auto third_tf = std::make_shared<TimeFrame>(std::vector<int>{100, 200, 300, 400});
    REQUIRE(dm.setTime(TimeKey("third_clk"), third_tf, /*overwrite=*/true));
    REQUIRE(dm.setTimeKey("cross_clk_td", TimeKey("third_clk")));
    CHECK(cross_clk_td->getTimeFrame() == third_tf);
    CHECK(cross_clk_td->rows().timeFrame() == new_tf);

    same_clk_td->removeObserver(same_cb);
    cross_clk_td->removeObserver(cross_cb);
}
