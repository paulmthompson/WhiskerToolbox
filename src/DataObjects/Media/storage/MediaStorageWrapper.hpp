/**
 * @file MediaStorageWrapper.hpp
 * @brief Sean Parent type-erasure wrapper for `MediaStorageBase` concrete backends.
 *
 * Wraps any concrete media storage inheriting from `MediaStorageBase<Derived>` behind
 * a uniform, non-templated value handle backed by `std::shared_ptr<StorageConcept>`.
 * This decouples `MediaData` and its consumers from concrete storage types and optional
 * codec/file-format dependencies while still supporting typed recovery (`tryGetAs` /
 * `getAsChecked`) and independent worker-thread cloning (`cloneForWorker`).
 *
 * @note Owns shared type-erased backend lifetime and call forwarding; does not own
 *       frame caching, bit-depth conversion, image processing, or observer state.
 */

#ifndef NEURALYZER_MEDIA_STORAGE_WRAPPER_HPP
#define NEURALYZER_MEDIA_STORAGE_WRAPPER_HPP

#include "Media/storage/MediaStorageBase.hpp"

#include <concepts>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>

// StorageConcept / StorageModel carry virtual functions whose typeinfo must remain
// visible across shared-library boundaries for dynamic_cast (tryGetAs) to succeed.
#if defined(_WIN32) || defined(_WIN64)
#define MEDIA_STORAGE_RTTI_VISIBLE
#else
#define MEDIA_STORAGE_RTTI_VISIBLE __attribute__((visibility("default")))
#endif

/**
 * @brief Type-erased handle for any concrete `MediaStorageBase<Derived>` backend.
 *
 * Default construction yields a valid wrapper backed by `EmptyMediaStorage`.
 * Copying shares the underlying backend (`O(1)` reference count increment); use
 * `cloneForWorker()` to obtain an independent backend handle suitable for decoding
 * on another thread. All member functions are non-throwing on empty/moved-from state.
 */
class MediaStorageWrapper {
public:
    // ========== Construction ==========

    /**
     * @brief Construct a valid wrapper backed by `EmptyMediaStorage`.
     */
    MediaStorageWrapper();

    /**
     * @brief Wrap a concrete storage backend inheriting from `MediaStorageBase<StorageImpl>`.
     *
     * @tparam StorageImpl Concrete CRTP storage backend type.
     * @param impl Concrete backend instance moved into the wrapper.
     */
    template<typename StorageImpl>
        requires(!std::same_as<std::remove_cvref_t<StorageImpl>, MediaStorageWrapper>) &&
                std::derived_from<std::remove_cvref_t<StorageImpl>,
                                  MediaStorageBase<std::remove_cvref_t<StorageImpl>>>
    explicit MediaStorageWrapper(StorageImpl impl);

    MediaStorageWrapper(MediaStorageWrapper const &) = default;
    MediaStorageWrapper & operator=(MediaStorageWrapper const &) = default;
    MediaStorageWrapper(MediaStorageWrapper &&) noexcept = default;
    MediaStorageWrapper & operator=(MediaStorageWrapper &&) noexcept = default;
    ~MediaStorageWrapper() = default;

    // ========== Validity & Ownership ==========

    /**
     * @brief Return true when a storage backend is held (false only after being moved-from).
     */
    [[nodiscard]] bool isValid() const noexcept;

    /**
     * @brief Return true when the underlying backend is shared with another wrapper copy.
     */
    [[nodiscard]] bool isShared() const noexcept;

    /**
     * @brief Expose a type-erased shared ownership handle to the internal concept.
     */
    [[nodiscard]] std::shared_ptr<void const> sharedStorage() const noexcept;

    // ========== Delegated Storage Interface ==========

    [[nodiscard]] MediaStorageType getStorageType() const noexcept;

    [[nodiscard]] int getTotalFrameCount() const noexcept;

    [[nodiscard]] std::optional<MediaLoadMetadata> loadMedia(
            std::string const & path,
            MediaDisplayFormat format);

    [[nodiscard]] std::optional<DecodedMediaFrame> loadFrame(
            int frame_id,
            MediaDisplayFormat format);

    void onDisplayFormatChanged(MediaDisplayFormat format);

    [[nodiscard]] std::string getFrameID(int frame_id) const;

    [[nodiscard]] int getFrameIndexFromNumber(int frame_id) const;

    [[nodiscard]] int findNearestSnapFrame(int frame_id) const;

    /**
     * @brief Create an independent backend instance suitable for use on a worker thread.
     *
     * Invokes `StorageImpl::cloneForWorkerImpl(source_filename, format)` when provided,
     * falls back to copy-constructing `StorageImpl` when copy-constructible, and returns
     * `std::nullopt` for move-only backends without a custom clone implementation or for
     * moved-from wrappers.
     */
    [[nodiscard]] std::optional<MediaStorageWrapper> cloneForWorker(
            std::string const & source_filename,
            MediaDisplayFormat format) const;

    // ========== Concrete Type Recovery ==========

    /**
     * @brief Recover a read-only pointer to concrete storage @p T via `dynamic_cast`.
     * @return Non-owning pointer valid while this wrapper or a shared copy lives, or
     *         `nullptr` if empty or holding another backend.
     */
    template<typename T>
    [[nodiscard]] T const * tryGetAs() const noexcept;

    /**
     * @brief Recover a mutable pointer to concrete storage @p T via `dynamic_cast`.
     * @return Non-owning pointer valid while this wrapper or a shared copy lives, or
     *         `nullptr` if empty or holding another backend.
     * @note Mutations through this pointer are observed by all shared copies of this wrapper.
     */
    template<typename T>
    [[nodiscard]] T * tryGetMutableAs() noexcept;

    /**
     * @brief Enum-checked `static_cast` recovery safe across hidden-visibility DSO boundaries.
     *
     * @pre @p expected_type must uniquely identify @p T.
     * @return Non-owning pointer valid while this wrapper or a shared copy lives, or
     *         `nullptr` if empty or `getStorageType() != expected_type`.
     */
    template<typename T>
    [[nodiscard]] T const * getAsChecked(MediaStorageType expected_type) const noexcept;

    /**
     * @brief Mutable counterpart of `getAsChecked()`.
     *
     * @pre @p expected_type must uniquely identify @p T.
     * @note Mutations through this pointer are observed by all shared copies of this wrapper.
     */
    template<typename T>
    [[nodiscard]] T * getMutableAsChecked(MediaStorageType expected_type) noexcept;

private:
    struct MEDIA_STORAGE_RTTI_VISIBLE StorageConcept {
        virtual ~StorageConcept() = default;

        [[nodiscard]] virtual MediaStorageType getStorageType() const noexcept = 0;
        [[nodiscard]] virtual int getTotalFrameCount() const noexcept = 0;
        [[nodiscard]] virtual std::optional<MediaLoadMetadata> loadMedia(
                std::string const & path,
                MediaDisplayFormat format) = 0;
        [[nodiscard]] virtual std::optional<DecodedMediaFrame> loadFrame(
                int frame_id,
                MediaDisplayFormat format) = 0;
        virtual void onDisplayFormatChanged(MediaDisplayFormat format) = 0;
        [[nodiscard]] virtual std::string getFrameID(int frame_id) const = 0;
        [[nodiscard]] virtual int getFrameIndexFromNumber(int frame_id) const = 0;
        [[nodiscard]] virtual int findNearestSnapFrame(int frame_id) const = 0;
        [[nodiscard]] virtual std::shared_ptr<StorageConcept> cloneForWorker(
                std::string const & source_filename,
                MediaDisplayFormat format) const = 0;
    };

    template<typename T>
    struct MEDIA_STORAGE_RTTI_VISIBLE StorageModel final : StorageConcept {
        explicit StorageModel(T storage)
            : _storage(std::move(storage)) {}

        [[nodiscard]] MediaStorageType getStorageType() const noexcept override {
            return _storage.getStorageType();
        }

        [[nodiscard]] int getTotalFrameCount() const noexcept override {
            return _storage.getTotalFrameCount();
        }

        [[nodiscard]] std::optional<MediaLoadMetadata> loadMedia(
                std::string const & path,
                MediaDisplayFormat format) override {
            return _storage.loadMedia(path, format);
        }

        [[nodiscard]] std::optional<DecodedMediaFrame> loadFrame(
                int frame_id,
                MediaDisplayFormat format) override {
            return _storage.loadFrame(frame_id, format);
        }

        void onDisplayFormatChanged(MediaDisplayFormat format) override {
            _storage.onDisplayFormatChanged(format);
        }

        [[nodiscard]] std::string getFrameID(int frame_id) const override {
            return _storage.getFrameID(frame_id);
        }

        [[nodiscard]] int getFrameIndexFromNumber(int frame_id) const override {
            return _storage.getFrameIndexFromNumber(frame_id);
        }

        [[nodiscard]] int findNearestSnapFrame(int frame_id) const override {
            return _storage.findNearestSnapFrame(frame_id);
        }

        [[nodiscard]] std::shared_ptr<StorageConcept> cloneForWorker(
                std::string const & source_filename,
                MediaDisplayFormat format) const override;

        T _storage;
    };

    explicit MediaStorageWrapper(std::shared_ptr<StorageConcept> impl) noexcept
        : _impl(std::move(impl)) {}

    std::shared_ptr<StorageConcept> _impl;
};

// =============================================================================
// Template Implementations
// =============================================================================

template<typename T>
std::shared_ptr<MediaStorageWrapper::StorageConcept>
MediaStorageWrapper::StorageModel<T>::cloneForWorker(
        std::string const & source_filename,
        MediaDisplayFormat format) const {
    if constexpr (requires(T const & s) {
                      {
                          s.cloneForWorkerImpl(source_filename, format)
                      } -> std::same_as<std::optional<MediaStorageWrapper>>;
                  }) {
        auto cloned = _storage.cloneForWorkerImpl(source_filename, format);
        return cloned ? std::move(cloned->_impl) : nullptr;
    } else if constexpr (std::is_copy_constructible_v<T>) {
        return std::make_shared<StorageModel<T>>(_storage);
    } else {
        return nullptr;
    }
}

template<typename StorageImpl>
    requires(!std::same_as<std::remove_cvref_t<StorageImpl>, MediaStorageWrapper>) &&
            std::derived_from<std::remove_cvref_t<StorageImpl>,
                              MediaStorageBase<std::remove_cvref_t<StorageImpl>>>
MediaStorageWrapper::MediaStorageWrapper(StorageImpl impl)
    : _impl(std::make_shared<StorageModel<std::remove_cvref_t<StorageImpl>>>(std::move(impl))) {}

template<typename T>
T const * MediaStorageWrapper::tryGetAs() const noexcept {
    if (!_impl) {
        return nullptr;
    }
    auto const * model = dynamic_cast<StorageModel<T> const *>(_impl.get());
    return model != nullptr ? &model->_storage : nullptr;
}

template<typename T>
T * MediaStorageWrapper::tryGetMutableAs() noexcept {
    if (!_impl) {
        return nullptr;
    }
    auto * model = dynamic_cast<StorageModel<T> *>(_impl.get());
    return model != nullptr ? &model->_storage : nullptr;
}

template<typename T>
T const * MediaStorageWrapper::getAsChecked(MediaStorageType expected_type) const noexcept {
    if (!_impl || _impl->getStorageType() != expected_type) {
        return nullptr;
    }
    auto const * model = static_cast<StorageModel<T> const *>(_impl.get());
    return &model->_storage;
}

template<typename T>
T * MediaStorageWrapper::getMutableAsChecked(MediaStorageType expected_type) noexcept {
    if (!_impl || _impl->getStorageType() != expected_type) {
        return nullptr;
    }
    auto * model = static_cast<StorageModel<T> *>(_impl.get());
    return &model->_storage;
}

#endif// NEURALYZER_MEDIA_STORAGE_WRAPPER_HPP
