/**
 * @file MediaStorageWrapper.test.cpp
 * @brief Unit tests for `MediaStorageBase`, `EmptyMediaStorage`, `InMemoryMediaStorage`, and `MediaStorageWrapper`.
 */

#include <catch2/catch_test_macros.hpp>

#include "Media/storage/EmptyMediaStorage.hpp"
#include "Media/storage/InMemoryMediaStorage.hpp"
#include "Media/storage/MediaStorageBase.hpp"
#include "Media/storage/MediaStorageWrapper.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

/// Move-only backend without a custom clone hook (cloneForWorker must return std::nullopt).
class MoveOnlyUnclonableStorage : public MediaStorageBase<MoveOnlyUnclonableStorage> {
public:
    MoveOnlyUnclonableStorage() = default;
    MoveOnlyUnclonableStorage(MoveOnlyUnclonableStorage const &) = delete;
    MoveOnlyUnclonableStorage & operator=(MoveOnlyUnclonableStorage const &) = delete;
    MoveOnlyUnclonableStorage(MoveOnlyUnclonableStorage &&) noexcept = default;
    MoveOnlyUnclonableStorage & operator=(MoveOnlyUnclonableStorage &&) noexcept = default;

    [[nodiscard]] static MediaStorageType getStorageTypeImpl() noexcept {
        return MediaStorageType::Video;
    }

    [[nodiscard]] int getTotalFrameCountImpl() const noexcept {
        return _frame_count;
    }

    [[nodiscard]] std::optional<MediaLoadMetadata> loadMediaImpl(
            std::string const & path,
            MediaDisplayFormat format) {
        _last_path = path;
        _last_format = format;
        _frame_count = 50;
        return MediaLoadMetadata{
                .total_frame_count = _frame_count,
                .image_size = ImageSize{.width = 320, .height = 240},
                .bit_depth = MediaStorage::BitDepth::Bit8,
                .has_dimensions = true};
    }

    [[nodiscard]] std::optional<DecodedMediaFrame> loadFrameImpl(
            int frame_id,
            MediaDisplayFormat /*format*/) const {
        if (frame_id < 0 || frame_id >= _frame_count) {
            return std::nullopt;
        }
        return DecodedMediaFrame{
                .pixels = MediaStorage::ImageData8{static_cast<std::uint8_t>(frame_id)},
                .image_size = ImageSize{.width = 1, .height = 1},
                .bit_depth = MediaStorage::BitDepth::Bit8};
    }

    void onDisplayFormatChangedImpl(MediaDisplayFormat format) {
        _last_format = format;
        ++_format_change_count;
    }

    [[nodiscard]] static int findNearestSnapFrameImpl(int frame_id) {
        return (frame_id / 10) * 10;
    }

    [[nodiscard]] MediaDisplayFormat lastFormat() const noexcept { return _last_format; }
    [[nodiscard]] int formatChangeCount() const noexcept { return _format_change_count; }
    [[nodiscard]] std::string const & lastPath() const noexcept { return _last_path; }

private:
    std::unique_ptr<int> _token = std::make_unique<int>(7);
    int _frame_count{0};
    MediaDisplayFormat _last_format{MediaDisplayFormat::Gray};
    int _format_change_count{0};
    std::string _last_path;
};

/// Move-only backend providing a custom cloneForWorkerImpl hook.
class MoveOnlyClonableStorage : public MediaStorageBase<MoveOnlyClonableStorage> {
public:
    explicit MoveOnlyClonableStorage(int tag = 0)
        : _tag(std::make_unique<int>(tag)) {}
    MoveOnlyClonableStorage(MoveOnlyClonableStorage const &) = delete;
    MoveOnlyClonableStorage & operator=(MoveOnlyClonableStorage const &) = delete;
    MoveOnlyClonableStorage(MoveOnlyClonableStorage &&) noexcept = default;
    MoveOnlyClonableStorage & operator=(MoveOnlyClonableStorage &&) noexcept = default;

    [[nodiscard]] static MediaStorageType getStorageTypeImpl() noexcept {
        return MediaStorageType::Video;
    }

    [[nodiscard]] static int getTotalFrameCountImpl() noexcept { return 12; }

    [[nodiscard]] static std::optional<MediaLoadMetadata> loadMediaImpl(
            std::string const & /*path*/,
            MediaDisplayFormat /*format*/) {
        return std::nullopt;
    }

    [[nodiscard]] static std::optional<DecodedMediaFrame> loadFrameImpl(
            int /*frame_id*/,
            MediaDisplayFormat /*format*/) {
        return std::nullopt;
    }

    [[nodiscard]] std::optional<MediaStorageWrapper> cloneForWorkerImpl(
            std::string const & source_filename,
            MediaDisplayFormat format) const {
        if (source_filename.empty()) {
            return std::nullopt;
        }
        MoveOnlyClonableStorage fresh(*_tag + 100);
        fresh._cloned_from = source_filename;
        fresh._cloned_format = format;
        return MediaStorageWrapper{std::move(fresh)};
    }

    [[nodiscard]] int tag() const noexcept { return _tag ? *_tag : -1; }
    [[nodiscard]] std::string const & clonedFrom() const noexcept { return _cloned_from; }
    [[nodiscard]] MediaDisplayFormat clonedFormat() const noexcept { return _cloned_format; }

private:
    std::unique_ptr<int> _tag;
    std::string _cloned_from;
    MediaDisplayFormat _cloned_format{MediaDisplayFormat::Gray};
};

}// namespace

TEST_CASE("MediaStorageWrapper - Default EmptyMediaStorage behavior",
          "[MediaData][MediaStorageWrapper]") {
    MediaStorageWrapper wrapper;

    REQUIRE(wrapper.isValid());
    REQUIRE_FALSE(wrapper.isShared());
    REQUIRE(wrapper.getStorageType() == MediaStorageType::Empty);
    REQUIRE(wrapper.getTotalFrameCount() == 0);
    REQUIRE_FALSE(wrapper.loadMedia("nonexistent.mp4", MediaDisplayFormat::Gray).has_value());
    REQUIRE_FALSE(wrapper.loadFrame(0, MediaDisplayFormat::Gray).has_value());
    REQUIRE(wrapper.getFrameID(0).empty());
    REQUIRE(wrapper.getFrameIndexFromNumber(5) == 0);
    REQUIRE(wrapper.findNearestSnapFrame(42) == 42);

    REQUIRE(wrapper.tryGetAs<EmptyMediaStorage>() != nullptr);
    REQUIRE(wrapper.tryGetAs<InMemoryMediaStorage>() == nullptr);
    REQUIRE(wrapper.getAsChecked<EmptyMediaStorage>(MediaStorageType::Empty) != nullptr);
    REQUIRE(wrapper.getAsChecked<InMemoryMediaStorage>(MediaStorageType::InMemory) == nullptr);

    auto cloned = wrapper.cloneForWorker("", MediaDisplayFormat::Gray);
    REQUIRE(cloned.has_value());
    if (cloned.has_value()) {
        REQUIRE(cloned->getStorageType() == MediaStorageType::Empty);
        REQUIRE(cloned->sharedStorage() != wrapper.sharedStorage());
    }
}

TEST_CASE("InMemoryMediaStorage - 8-bit and 32-bit frames and bounds checks",
          "[MediaData][MediaStorageWrapper][InMemoryMediaStorage]") {
    SECTION("8-bit multi-frame storage") {
        InMemoryMediaStorage storage(MediaStorage::BitDepth::Bit8);
        REQUIRE(storage.empty());
        REQUIRE(storage.getStorageType() == MediaStorageType::InMemory);
        REQUIRE(storage.bitDepth() == MediaStorage::BitDepth::Bit8);

        ImageSize const sz{.width = 2, .height = 2};
        storage.addImage8({10, 20, 30, 40}, sz);
        storage.addImage8({50, 60, 70, 80}, sz);

        REQUIRE_FALSE(storage.empty());
        REQUIRE(storage.getTotalFrameCount() == 2);
        REQUIRE(storage.imageSize() == sz);
        REQUIRE(storage.getFrameID(0) == "0");
        REQUIRE(storage.getFrameID(1) == "1");
        REQUIRE(storage.getFrameID(2).empty());
        REQUIRE(storage.getFrameID(-1).empty());
        REQUIRE(storage.getFrameIndexFromNumber(1) == 1);
        REQUIRE(storage.getFrameIndexFromNumber(99) == 0);

        auto frame0 = storage.loadFrame(0, MediaDisplayFormat::Gray);
        REQUIRE(frame0.has_value());
        if (frame0.has_value()) {
            REQUIRE(frame0->bit_depth == MediaStorage::BitDepth::Bit8);
            REQUIRE(frame0->image_size == sz);
            REQUIRE(MediaStorage::is8Bit(frame0->pixels));
            REQUIRE(std::get<MediaStorage::ImageData8>(frame0->pixels) ==
                    MediaStorage::ImageData8{10, 20, 30, 40});
        }

        auto frame1 = storage.loadFrame(1, MediaDisplayFormat::Gray);
        REQUIRE(frame1.has_value());
        if (frame1.has_value()) {
            REQUIRE(std::get<MediaStorage::ImageData8>(frame1->pixels) ==
                    MediaStorage::ImageData8{50, 60, 70, 80});
        }

        REQUIRE_FALSE(storage.loadFrame(-1, MediaDisplayFormat::Gray).has_value());
        REQUIRE_FALSE(storage.loadFrame(2, MediaDisplayFormat::Gray).has_value());
    }

    SECTION("32-bit storage and bit-depth switching") {
        InMemoryMediaStorage storage;
        ImageSize const sz8{.width = 2, .height = 1};
        storage.addImage<std::uint8_t>({1, 2}, sz8);
        REQUIRE(storage.getTotalFrameCount() == 1);

        ImageSize const sz32{.width = 3, .height = 1};
        storage.addImage<float>({1.5f, 2.5f, 3.5f}, sz32);
        REQUIRE(storage.bitDepth() == MediaStorage::BitDepth::Bit32);
        REQUIRE(storage.getTotalFrameCount() == 1);
        REQUIRE(storage.imageSize() == sz32);

        auto frame = storage.loadFrame(0, MediaDisplayFormat::Gray);
        REQUIRE(frame.has_value());
        if (frame.has_value()) {
            REQUIRE(frame->bit_depth == MediaStorage::BitDepth::Bit32);
            REQUIRE(MediaStorage::is32Bit(frame->pixels));
            REQUIRE(std::get<MediaStorage::ImageData32>(frame->pixels) ==
                    MediaStorage::ImageData32{1.5f, 2.5f, 3.5f});
        }

        storage.clear();
        REQUIRE(storage.empty());
        REQUIRE(storage.getTotalFrameCount() == 0);
        REQUIRE_FALSE(storage.loadFrame(0, MediaDisplayFormat::Gray).has_value());
    }
}

TEST_CASE("MediaStorageWrapper - Wrapping InMemoryMediaStorage, sharing, and worker cloning",
          "[MediaData][MediaStorageWrapper][InMemoryMediaStorage]") {
    InMemoryMediaStorage storage;
    ImageSize const sz{.width = 2, .height = 2};
    storage.addImage8({1, 2, 3, 4}, sz);
    storage.addImage8({5, 6, 7, 8}, sz);

    MediaStorageWrapper wrapper(std::move(storage));
    REQUIRE(wrapper.isValid());
    REQUIRE_FALSE(wrapper.isShared());
    REQUIRE(wrapper.getStorageType() == MediaStorageType::InMemory);
    REQUIRE(wrapper.getTotalFrameCount() == 2);

    // Typed recovery (const, mutable, enum-checked)
    REQUIRE(wrapper.tryGetAs<InMemoryMediaStorage>() != nullptr);
    REQUIRE(wrapper.tryGetMutableAs<InMemoryMediaStorage>() != nullptr);
    REQUIRE(wrapper.tryGetAs<EmptyMediaStorage>() == nullptr);
    REQUIRE(wrapper.getAsChecked<InMemoryMediaStorage>(MediaStorageType::InMemory) != nullptr);
    REQUIRE(wrapper.getMutableAsChecked<InMemoryMediaStorage>(MediaStorageType::InMemory) != nullptr);
    REQUIRE(wrapper.getAsChecked<InMemoryMediaStorage>(MediaStorageType::Video) == nullptr);

    // Copy shares underlying StorageConcept
    {
        MediaStorageWrapper const copy(wrapper);// NOLINT(performance-unnecessary-copy-initialization)
        REQUIRE(wrapper.isShared());
        REQUIRE(copy.isShared());
        REQUIRE(wrapper.sharedStorage() == copy.sharedStorage());
    }
    REQUIRE_FALSE(wrapper.isShared());

    // cloneForWorker creates an independent copy
    auto cloned_opt = wrapper.cloneForWorker("", MediaDisplayFormat::Gray);
    REQUIRE(cloned_opt.has_value());
    if (cloned_opt.has_value()) {
        REQUIRE(cloned_opt->sharedStorage() != wrapper.sharedStorage());
        REQUIRE(cloned_opt->getTotalFrameCount() == 2);

        auto * cloned_mem = cloned_opt->tryGetMutableAs<InMemoryMediaStorage>();
        REQUIRE(cloned_mem != nullptr);
        cloned_mem->addImage8({9, 10, 11, 12}, sz);
        REQUIRE(cloned_opt->getTotalFrameCount() == 3);
        REQUIRE(wrapper.getTotalFrameCount() == 2);
    }
}

TEST_CASE("MediaStorageWrapper - Custom move-only backends and clone hooks",
          "[MediaData][MediaStorageWrapper]") {
    SECTION("Move-only backend without cloneForWorkerImpl") {
        MediaStorageWrapper wrapper(MoveOnlyUnclonableStorage{});
        REQUIRE(wrapper.getStorageType() == MediaStorageType::Video);
        REQUIRE(wrapper.findNearestSnapFrame(27) == 20);

        auto meta = wrapper.loadMedia("clip.mp4", MediaDisplayFormat::Color);
        REQUIRE(meta.has_value());
        if (meta.has_value()) {
            REQUIRE(meta->total_frame_count == 50);
            REQUIRE(meta->has_dimensions);
            REQUIRE(meta->image_size == ImageSize{.width = 320, .height = 240});
        }
        REQUIRE(wrapper.getTotalFrameCount() == 50);

        wrapper.onDisplayFormatChanged(MediaDisplayFormat::Gray);
        auto const * raw = wrapper.tryGetAs<MoveOnlyUnclonableStorage>();
        REQUIRE(raw != nullptr);
        REQUIRE(raw->lastPath() == "clip.mp4");
        REQUIRE(raw->lastFormat() == MediaDisplayFormat::Gray);
        REQUIRE(raw->formatChangeCount() == 1);

        auto frame = wrapper.loadFrame(7, MediaDisplayFormat::Gray);
        REQUIRE(frame.has_value());
        if (frame.has_value()) {
            REQUIRE(std::get<MediaStorage::ImageData8>(frame->pixels) ==
                    MediaStorage::ImageData8{7});
        }

        // No cloneForWorkerImpl and non-copyable -> std::nullopt
        REQUIRE_FALSE(wrapper.cloneForWorker("clip.mp4", MediaDisplayFormat::Gray).has_value());
    }

    SECTION("Move-only backend with custom cloneForWorkerImpl") {
        MediaStorageWrapper wrapper(MoveOnlyClonableStorage{42});
        REQUIRE_FALSE(wrapper.cloneForWorker("", MediaDisplayFormat::Color).has_value());

        auto cloned = wrapper.cloneForWorker("movie.mp4", MediaDisplayFormat::Color);
        REQUIRE(cloned.has_value());
        if (cloned.has_value()) {
            auto const * cloned_raw = cloned->tryGetAs<MoveOnlyClonableStorage>();
            REQUIRE(cloned_raw != nullptr);
            REQUIRE(cloned_raw->tag() == 142);
            REQUIRE(cloned_raw->clonedFrom() == "movie.mp4");
            REQUIRE(cloned_raw->clonedFormat() == MediaDisplayFormat::Color);
        }
    }
}

TEST_CASE("MediaStorageWrapper - Moved-from wrapper degrades safely without throwing",
          "[MediaData][MediaStorageWrapper]") {
    MediaStorageWrapper source;
    MediaStorageWrapper moved_to = std::move(source);
    REQUIRE(moved_to.isValid());

    REQUIRE_FALSE(source.isValid());// NOLINT(bugprone-use-after-move)
    REQUIRE_FALSE(source.isShared());
    REQUIRE(source.sharedStorage() == nullptr);
    REQUIRE(source.getStorageType() == MediaStorageType::Empty);
    REQUIRE(source.getTotalFrameCount() == 0);
    REQUIRE_FALSE(source.loadMedia("any.mp4", MediaDisplayFormat::Gray).has_value());
    REQUIRE_FALSE(source.loadFrame(0, MediaDisplayFormat::Gray).has_value());
    source.onDisplayFormatChanged(MediaDisplayFormat::Color);
    REQUIRE(source.getFrameID(0).empty());
    REQUIRE(source.getFrameIndexFromNumber(3) == 0);
    REQUIRE(source.findNearestSnapFrame(15) == 15);
    REQUIRE_FALSE(source.cloneForWorker("any.mp4", MediaDisplayFormat::Gray).has_value());
    REQUIRE(source.tryGetAs<EmptyMediaStorage>() == nullptr);
    REQUIRE(source.tryGetMutableAs<EmptyMediaStorage>() == nullptr);
    REQUIRE(source.getAsChecked<EmptyMediaStorage>(MediaStorageType::Empty) == nullptr);
    REQUIRE(source.getMutableAsChecked<EmptyMediaStorage>(MediaStorageType::Empty) == nullptr);
}
