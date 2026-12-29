/**
 * @file MediaStorageWrapper.test.cpp
 * @brief Unit tests for `MediaStorageBase`, `EmptyMediaStorage`, `InMemoryMediaStorage`, and `MediaStorageWrapper`.
 */

#include <catch2/catch_test_macros.hpp>

#include "Media/Media_Data.hpp"
#include "Media/storage/EmptyMediaStorage.hpp"
#include "Media/storage/InMemoryMediaStorage.hpp"
#include "Media/storage/MediaStorageBase.hpp"
#include "Media/storage/MediaStorageWrapper.hpp"
#ifdef ENABLE_OPENCV
#include "Media/storage/ImageSequenceMediaStorage.hpp"
#endif
#ifdef ENABLE_FFMPEG
#include "Media/storage/VideoMediaStorage.hpp"
#endif
#ifdef ENABLE_HDF5
#include "Media/storage/HDF5MediaStorage.hpp"
#endif

#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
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

TEST_CASE("MediaData - Storage-backed construction, version contract, and worker cloning",
          "[MediaData][MediaStorageWrapper]") {
    SECTION("Default-constructed MediaData is concrete EmptyMediaStorage") {
        STATIC_CHECK(Neuralyzer::TypeTraits::HasDataTraits<MediaData>);
        STATIC_CHECK(MediaData::DataTraits::dm_data_type == DM_DataType::Media);
        STATIC_CHECK(Neuralyzer::TypeTraits::containerToDmDataType<MediaData>() == DM_DataType::Media);
        STATIC_CHECK(Neuralyzer::TypeTraits::containerToString<MediaData>() == "MediaData");

        MediaData media;
        REQUIRE(media.getStorageType() == MediaStorageType::Empty);
        REQUIRE(media.getMediaType() == MediaData::MediaType::Video);
        REQUIRE(Neuralyzer::TypeTraits::containerToDmDataType<MediaData>() == DM_DataType::Media);
        REQUIRE(media.getTotalFrameCount() == 0);
        REQUIRE(media.version() == 1U);
        REQUIRE(media.findNearestSnapFrame(17) == 17);
    }

    SECTION("InMemoryMediaStorage synced metadata and lazy LoadFrame preserves version()") {
        InMemoryMediaStorage storage(MediaStorage::BitDepth::Bit8);
        ImageSize const sz{.width = 4, .height = 2};
        storage.addImage8({1, 2, 3, 4, 5, 6, 7, 8}, sz);
        storage.addImage8({11, 12, 13, 14, 15, 16, 17, 18}, sz);

        MediaData media(MediaStorageWrapper{std::move(storage)});
        REQUIRE(media.getStorageType() == MediaStorageType::InMemory);
        REQUIRE(media.getMediaType() == MediaData::MediaType::Images);
        REQUIRE(Neuralyzer::TypeTraits::containerToDmDataType<MediaData>() == DM_DataType::Media);
        REQUIRE(media.getWidth() == 4);
        REQUIRE(media.getHeight() == 2);
        REQUIRE(media.getTotalFrameCount() == 2);
        REQUIRE(media.version() == 1U);
        REQUIRE(media.GetFrameID(0) == "0");
        REQUIRE(media.GetFrameID(1) == "1");

        // Lazy decoding must NOT advance version()
        auto const & raw0 = media.getRawData8(0);
        REQUIRE(raw0 == MediaStorage::ImageData8{1, 2, 3, 4, 5, 6, 7, 8});
        REQUIRE(media.version() == 1U);

        auto const & raw1 = media.getRawData8(1);
        REQUIRE(raw1 == MediaStorage::ImageData8{11, 12, 13, 14, 15, 16, 17, 18});
        REQUIRE(media.version() == 1U);

        auto const & raw0_f = media.getRawData32(0);
        REQUIRE(raw0_f.size() == 8U);
        REQUIRE(raw0_f[0] == 1.0f);
        REQUIRE(media.version() == 1U);

        auto const proc1 = media.getProcessedData8(1);
        REQUIRE(proc1 == MediaStorage::ImageData8{11, 12, 13, 14, 15, 16, 17, 18});
        REQUIRE(media.version() == 1U);

        // Explicit mutations MUST advance version()
        media.setFormat(MediaData::DisplayFormat::Color);
        REQUIRE(media.version() == 2U);
        media.setFormat(MediaData::DisplayFormat::Color);// no-op
        REQUIRE(media.version() == 2U);
        media.setRawData(MediaStorage::ImageData8(32, 9));
        REQUIRE(media.version() == 3U);

        // Worker clone produces an independent MediaData starting at version 1
        auto tf = std::make_shared<TimeFrame>(std::vector<int>{0, 10});
        media.setTimeFrame(tf);
        auto clone = media.cloneForWorker();
        REQUIRE(clone != nullptr);
        REQUIRE(clone->version() == 1U);
        REQUIRE(clone->getStorageType() == MediaStorageType::InMemory);
        REQUIRE(clone->getTotalFrameCount() == 2);
        REQUIRE(clone->getWidth() == 4);
        REQUIRE(clone->getHeight() == 2);
        REQUIRE(clone->getFormat() == MediaData::DisplayFormat::Color);
        REQUIRE(clone->getTimeFrame() == tf);
        REQUIRE(clone->storage().sharedStorage() != media.storage().sharedStorage());
        REQUIRE(clone->getRawData8(0) == MediaStorage::ImageData8{1, 2, 3, 4, 5, 6, 7, 8});
        REQUIRE(clone->version() == 1U);
    }
}

#ifdef ENABLE_OPENCV
namespace {

[[nodiscard]] std::uint32_t pngCrc32(std::uint8_t const * data, std::size_t len) noexcept {
    std::uint32_t crc = 0xFFFFFFFFU;
    for (std::size_t i = 0; i < len; ++i) {
        crc ^= static_cast<std::uint32_t>(data[i]);
        for (int b = 0; b < 8; ++b) {
            crc = (crc & 1U) != 0U ? (crc >> 1U) ^ 0xEDB88320U : (crc >> 1U);
        }
    }
    return crc ^ 0xFFFFFFFFU;
}

[[nodiscard]] std::uint32_t pngAdler32(std::uint8_t const * data, std::size_t len) noexcept {
    std::uint32_t s1 = 1U;
    std::uint32_t s2 = 0U;
    for (std::size_t i = 0; i < len; ++i) {
        s1 = (s1 + data[i]) % 65521U;
        s2 = (s2 + s1) % 65521U;
    }
    return (s2 << 16U) | s1;
}

void appendBigEndian32(std::vector<std::uint8_t> & out, std::uint32_t v) {
    out.push_back(static_cast<std::uint8_t>((v >> 24U) & 0xFFU));
    out.push_back(static_cast<std::uint8_t>((v >> 16U) & 0xFFU));
    out.push_back(static_cast<std::uint8_t>((v >> 8U) & 0xFFU));
    out.push_back(static_cast<std::uint8_t>(v & 0xFFU));
}

void appendPngChunk(
        std::vector<std::uint8_t> & out,
        std::array<char, 4> const & type,
        std::vector<std::uint8_t> const & payload) {
    appendBigEndian32(out, static_cast<std::uint32_t>(payload.size()));
    std::size_t const type_start = out.size();
    for (char const c: type) {
        out.push_back(static_cast<std::uint8_t>(c));
    }
    out.insert(out.end(), payload.begin(), payload.end());
    std::uint32_t const crc = pngCrc32(out.data() + type_start, out.size() - type_start);
    appendBigEndian32(out, crc);
}

[[nodiscard]] bool writeUniformGray8Png(
        std::filesystem::path const & path,
        ImageSize size,
        std::uint8_t pixel_value) {
    auto const width = static_cast<std::uint32_t>(size.width);
    auto const height = static_cast<std::uint32_t>(size.height);
    std::vector<std::uint8_t> png = {0x89U, 0x50U, 0x4EU, 0x47U, 0x0DU, 0x0AU, 0x1AU, 0x0AU};

    std::vector<std::uint8_t> ihdr;
    appendBigEndian32(ihdr, width);
    appendBigEndian32(ihdr, height);
    ihdr.push_back(8U);// bit depth
    ihdr.push_back(0U);// color type: grayscale
    ihdr.push_back(0U);// compression
    ihdr.push_back(0U);// filter
    ihdr.push_back(0U);// interlace
    appendPngChunk(png, {'I', 'H', 'D', 'R'}, ihdr);

    std::vector<std::uint8_t> raw;
    raw.reserve(static_cast<std::size_t>(height) * (1U + static_cast<std::size_t>(width)));
    for (std::uint32_t r = 0; r < height; ++r) {
        raw.push_back(0U);// filter type None
        raw.insert(raw.end(), width, pixel_value);
    }

    auto const len = static_cast<std::uint16_t>(raw.size());
    auto const nlen = static_cast<std::uint16_t>(~len);
    std::vector<std::uint8_t> zlib_stream;
    zlib_stream.push_back(0x78U);// CMF: deflate, 32K window
    zlib_stream.push_back(0x01U);// FLG: FCHECK valid for 0x7801 (0x7801 % 31 == 0)
    zlib_stream.push_back(0x01U);// BFINAL=1, BTYPE=00 (stored/uncompressed)
    zlib_stream.push_back(static_cast<std::uint8_t>(len & 0xFFU));
    zlib_stream.push_back(static_cast<std::uint8_t>((len >> 8U) & 0xFFU));
    zlib_stream.push_back(static_cast<std::uint8_t>(nlen & 0xFFU));
    zlib_stream.push_back(static_cast<std::uint8_t>((nlen >> 8U) & 0xFFU));
    zlib_stream.insert(zlib_stream.end(), raw.begin(), raw.end());
    appendBigEndian32(zlib_stream, pngAdler32(raw.data(), raw.size()));
    appendPngChunk(png, {'I', 'D', 'A', 'T'}, zlib_stream);
    appendPngChunk(png, {'I', 'E', 'N', 'D'}, {});

    std::ofstream ofs(path, std::ios::binary);
    ofs.write(reinterpret_cast<char const *>(png.data()), static_cast<std::streamsize>(png.size()));
    return ofs.good();
}

}// namespace

TEST_CASE("ImageSequenceMediaStorage - Directory load, frame decode, and MediaData version contract",
          "[MediaData][MediaStorageWrapper][ImageSequenceMediaStorage]") {
    struct TempDirGuard {
        std::filesystem::path dir;
        explicit TempDirGuard(std::filesystem::path p)
            : dir(std::move(p)) {
            std::error_code ec;
            std::filesystem::remove_all(dir, ec);
            std::filesystem::create_directories(dir, ec);
        }
        ~TempDirGuard() {
            std::error_code ec;
            std::filesystem::remove_all(dir, ec);
        }
    };

    TempDirGuard const temp(
            std::filesystem::temp_directory_path() / "whiskertoolbox_media_storage_test_imgs");
    std::filesystem::path const p0 = temp.dir / "frame_0010.png";
    std::filesystem::path const p1 = temp.dir / "frame_0025.png";

    REQUIRE(writeUniformGray8Png(p0, ImageSize{.width = 3, .height = 2}, 42U));
    REQUIRE(writeUniformGray8Png(p1, ImageSize{.width = 3, .height = 2}, 128U));

    SECTION("Explicit path construction in MediaData") {
        MediaData media(MediaStorageWrapper{ImageSequenceMediaStorage{{p0, p1}}});
        REQUIRE(media.getStorageType() == MediaStorageType::Images);
        REQUIRE(media.getMediaType() == MediaData::MediaType::Images);
        REQUIRE(Neuralyzer::TypeTraits::containerToDmDataType<MediaData>() == DM_DataType::Media);
        REQUIRE(media.getTotalFrameCount() == 2);
        REQUIRE(media.GetFrameID(0) == "frame_0010.png");
        REQUIRE(media.GetFrameID(1) == "frame_0025.png");
        REQUIRE(media.getFrameIndexFromNumber(25) == 1);
        REQUIRE(media.version() == 1U);

        auto const & pixels = media.getRawData8(0);
        REQUIRE(media.getWidth() == 3);
        REQUIRE(media.getHeight() == 2);
        REQUIRE(pixels.size() == 6U);
        REQUIRE(pixels[0] == 42);
        // Lazy frame decode preserves version()
        REQUIRE(media.version() == 1U);

        auto clone = media.cloneForWorker();
        REQUIRE(clone != nullptr);
        REQUIRE(clone->getTotalFrameCount() == 2);
        REQUIRE(clone->getRawData8(1) == MediaStorage::ImageData8(6, 128));
    }

    SECTION("Directory loading via MediaData::LoadMedia") {
        MediaData media(MediaStorageWrapper{ImageSequenceMediaStorage{}});
        REQUIRE(media.version() == 1U);
        media.LoadMedia(temp.dir.string());
        REQUIRE(media.version() == 2U);
        REQUIRE(media.getFilename() == temp.dir.string());
        REQUIRE(media.getTotalFrameCount() == 2);

        media.LoadFrame(0);
        REQUIRE(media.version() == 2U);
    }
}
#endif

#ifdef ENABLE_FFMPEG
TEST_CASE("VideoMediaStorage - Basic MediaData wrapper contracts",
          "[MediaData][MediaStorageWrapper][VideoMediaStorage]") {
    MediaData media(MediaStorageWrapper{VideoMediaStorage{}});
    REQUIRE(media.getStorageType() == MediaStorageType::Video);
    REQUIRE(media.getMediaType() == MediaData::MediaType::Video);
    REQUIRE(Neuralyzer::TypeTraits::containerToDmDataType<MediaData>() == DM_DataType::Media);
    REQUIRE(media.getTotalFrameCount() == 0);
    REQUIRE(media.version() == 1U);
    REQUIRE(media.GetFrameID(5) == "5");
    REQUIRE(media.getFrameIndexFromNumber(5) == 5);
    REQUIRE_FALSE(media.mutableStorage().loadFrame(0, MediaDisplayFormat::Gray).has_value());
    REQUIRE(media.cloneForWorker() == nullptr);
}
#endif

#ifdef ENABLE_HDF5
TEST_CASE("HDF5MediaStorage - Basic MediaData wrapper contracts",
          "[MediaData][MediaStorageWrapper][HDF5MediaStorage]") {
    MediaData media(MediaStorageWrapper{HDF5MediaStorage{}});
    REQUIRE(media.getStorageType() == MediaStorageType::HDF5);
    REQUIRE(media.getMediaType() == MediaData::MediaType::HDF5);
    REQUIRE(Neuralyzer::TypeTraits::containerToDmDataType<MediaData>() == DM_DataType::Media);
    REQUIRE(media.getTotalFrameCount() == 0);
    REQUIRE(media.version() == 1U);
    REQUIRE(media.GetFrameID(3) == "3");
    REQUIRE(media.getFrameIndexFromNumber(3) == 3);
    REQUIRE_FALSE(
            media.mutableStorage()
                    .loadMedia("/nonexistent/path/does_not_exist.h5", MediaDisplayFormat::Gray)
                    .has_value());
    REQUIRE_FALSE(media.mutableStorage().loadFrame(0, MediaDisplayFormat::Gray).has_value());
}
#endif
