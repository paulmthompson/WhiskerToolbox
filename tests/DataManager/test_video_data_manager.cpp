#include <catch2/catch_test_macros.hpp>

#include "DataManager.hpp"
#include "Media/Media_Data.hpp"
#include "Media/storage/MediaStorageWrapper.hpp"
#include "Media/storage/VideoMediaStorage.hpp"
#ifdef ENABLE_OPENCV
#include "Media/storage/ImageSequenceMediaStorage.hpp"
#else
#include "Media/storage/InMemoryMediaStorage.hpp"
#endif
#include "Points/Point_Data.hpp"

#include <algorithm>
#include <memory>

namespace {

std::shared_ptr<MediaData> makeVideoMedia() {
    return std::make_shared<MediaData>(MediaStorageWrapper{VideoMediaStorage{}});
}

std::shared_ptr<MediaData> makeImageMedia() {
#ifdef ENABLE_OPENCV
    return std::make_shared<MediaData>(MediaStorageWrapper{ImageSequenceMediaStorage{}});
#else
    return std::make_shared<MediaData>(MediaStorageWrapper{InMemoryMediaStorage{}});
#endif
}

}// namespace

TEST_CASE("DataManager - Load Video MediaData", "[DataManager][Video]") {
    auto dm = DataManager();

    SECTION("Store video MediaData") {
        dm.setData<MediaData>("my_video", makeVideoMedia(), TimeKey("time"));
        REQUIRE(dm.getKeys<MediaData>().size() == 2);
        // Check that both the default "media" key and the new "my_video" key exist
        auto media_keys = dm.getKeys<MediaData>();
        REQUIRE(std::ranges::find(media_keys, "media") != media_keys.end());
        REQUIRE(std::ranges::find(media_keys, "my_video") != media_keys.end());
    }
}

TEST_CASE("DataManager::getType video MediaData tests", "[DataManager][Video]") {
    DataManager dm;

    SECTION("Video storage type identification") {
        auto video_data = makeVideoMedia();
        dm.setData<MediaData>("test_video", video_data, TimeKey("time"));

        // Container-level DM_DataType is Media
        REQUIRE(dm.getType("test_video") == DM_DataType::Media);

        // Should not be identified as non-media types
        REQUIRE(dm.getType("test_video") != DM_DataType::Points);
        REQUIRE(dm.getType("test_video") != DM_DataType::Line);
        REQUIRE(dm.getType("test_video") != DM_DataType::Mask);
        REQUIRE(dm.getType("test_video") != DM_DataType::Unknown);

        // Storage backend identifies it as Video
        auto fetched = dm.getData<MediaData>("test_video");
        REQUIRE(fetched != nullptr);
        REQUIRE(fetched->getMediaType() == MediaData::MediaType::Video);
        REQUIRE(fetched->getStorageType() == MediaStorageType::Video);
    }

    SECTION("Multiple media storage types coexisting") {
        // Test both video-backed and image-backed MediaData in the same DataManager
        auto video_data = makeVideoMedia();
        auto image_data = makeImageMedia();

        dm.setData<MediaData>("my_video", video_data, TimeKey("time"));
        dm.setData<MediaData>("my_images", image_data, TimeKey("time"));

        // Both report DM_DataType::Media while preserving distinct storage MediaTypes
        REQUIRE(dm.getType("my_video") == DM_DataType::Media);
        REQUIRE(dm.getType("my_images") == DM_DataType::Media);
        REQUIRE(dm.getData<MediaData>("my_video")->getMediaType() == MediaData::MediaType::Video);
        REQUIRE(dm.getData<MediaData>("my_images")->getMediaType() == MediaData::MediaType::Images);
    }

    SECTION("Storage-backed MediaData type discrimination") {
        auto video_data = makeVideoMedia();
        auto image_data = makeImageMedia();

        dm.setData<MediaData>("poly_video", video_data, TimeKey("time"));
        dm.setData<MediaData>("poly_images", image_data, TimeKey("time"));

        REQUIRE(dm.getType("poly_video") == DM_DataType::Media);
        REQUIRE(dm.getType("poly_images") == DM_DataType::Media);
        REQUIRE(dm.getData<MediaData>("poly_video")->getMediaType() == MediaData::MediaType::Video);
        REQUIRE(dm.getData<MediaData>("poly_images")->getMediaType() == MediaData::MediaType::Images);
    }

    SECTION("Replacing data updates type correctly") {
        // Start with video-backed MediaData
        auto video_data = makeVideoMedia();
        dm.setData<MediaData>("replaceable", video_data, TimeKey("time"));
        REQUIRE(dm.getType("replaceable") == DM_DataType::Media);
        REQUIRE(dm.getData<MediaData>("replaceable")->getMediaType() == MediaData::MediaType::Video);

        // Replace with image-backed MediaData
        auto image_data = makeImageMedia();
        dm.setData<MediaData>("replaceable", image_data, TimeKey("time"));
        REQUIRE(dm.getType("replaceable") == DM_DataType::Media);
        REQUIRE(dm.getData<MediaData>("replaceable")->getMediaType() == MediaData::MediaType::Images);

        // Replace with completely different type
        dm.setData<PointData>("replaceable", TimeKey("time"));
        REQUIRE(dm.getType("replaceable") == DM_DataType::Points);
    }
}
