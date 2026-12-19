/**
 * @file StrongTimeTypes.hpp
 * @brief Strong wrapper types for array indices (DataArrayIndex) and logical DataManager/TimeFrame
 *        lookup keys (DataKey, TimeKey) with lightweight stream insertion and std::hash support.
 */
#ifndef STRONG_TIME_TYPES_HPP
#define STRONG_TIME_TYPES_HPP

#include <cstddef>
#include <cstdint>
#include <functional>
#include <iosfwd>
#include <string>
#include <string_view>
#include <utility>

/**
 * @brief Strong type for indices into data arrays within time series objects
 * 
 * Represents direct indices into the _data vector of time series classes.
 * This is distinct from TimeFrameIndex (which indexes into time coordinate space)
 * and from time coordinates themselves. Use this when you need to access
 * data by its position in the storage array, regardless of time semantics.
 */
class DataArrayIndex {
public:
    explicit DataArrayIndex(size_t value)
        : _value(value) {}

    [[nodiscard]] size_t getValue() const { return _value; }

    // Comparison operators
    bool operator==(DataArrayIndex const & other) const { return _value == other._value; }
    bool operator!=(DataArrayIndex const & other) const { return _value != other._value; }
    bool operator<(DataArrayIndex const & other) const { return _value < other._value; }
    bool operator<=(DataArrayIndex const & other) const { return _value <= other._value; }
    bool operator>(DataArrayIndex const & other) const { return _value > other._value; }
    bool operator>=(DataArrayIndex const & other) const { return _value >= other._value; }

    // Arithmetic operations
    DataArrayIndex operator+(size_t offset) const { return DataArrayIndex(_value + offset); }
    DataArrayIndex operator-(size_t offset) const { return DataArrayIndex(_value - offset); }
    size_t operator-(DataArrayIndex const & other) const { return _value - other._value; }

    // Pre and post increment/decrement for iteration
    DataArrayIndex & operator++() {
        ++_value;
        return *this;
    }
    DataArrayIndex operator++(int) {
        DataArrayIndex temp(*this);
        ++_value;
        return temp;
    }
    DataArrayIndex & operator--() {
        --_value;
        return *this;
    }
    DataArrayIndex operator--(int) {
        DataArrayIndex temp(*this);
        --_value;
        return temp;
    }

private:
    size_t _value;
};

// ======================== Strong key types ========================

/**
 * @brief Strong type wrapper for data keys used to index data objects in DataManager
 */
class DataKey {
public:
    /**
     * @brief Construct an empty DataKey
     */
    DataKey() = default;

    /**
     * @brief Explicitly construct from std::string
     * @param value Key string
     */
    explicit DataKey(std::string value)
        : _value(std::move(value)) {}

    /**
     * @brief Explicitly construct from std::string_view
     * @param value Key string view
     */
    explicit DataKey(std::string_view value)
        : _value(value) {}

    /**
     * @brief Access the underlying string value
     */
    [[nodiscard]] std::string const & str() const noexcept { return _value; }

    /**
     * @brief Check if the key is empty
     */
    [[nodiscard]] bool empty() const noexcept { return _value.empty(); }

    // Comparisons
    [[nodiscard]] bool operator==(DataKey const & other) const noexcept { return _value == other._value; }
    [[nodiscard]] bool operator!=(DataKey const & other) const noexcept { return _value != other._value; }
    [[nodiscard]] bool operator<(DataKey const & other) const noexcept { return _value < other._value; }

    /**
     * @brief Stream insertion for DataKey (hidden friend template via <iosfwd>)
     */
    template<typename CharT, typename Traits>
    friend std::basic_ostream<CharT, Traits> & operator<<(
            std::basic_ostream<CharT, Traits> & os,
            DataKey const & key) {
        return os << key._value;
    }

private:
    std::string _value;
};

/**
 * @brief Strong type wrapper for time frame keys used to index TimeFrame objects in DataManager
 */
class TimeKey {
public:
    /**
     * @brief Construct an empty TimeKey
     */
    TimeKey() = default;
    // construct from const char*
    explicit TimeKey(char const * value)
        : _value(value) {}

    /**
     * @brief Explicitly construct from std::string
     * @param value Key string
     */
    explicit TimeKey(std::string value)
        : _value(std::move(value)) {}

    /**
     * @brief Explicitly construct from std::string_view
     * @param value Key string view
     */
    explicit TimeKey(std::string_view value)
        : _value(value) {}

    /**
     * @brief Access the underlying string value
     */
    [[nodiscard]] std::string const & str() const noexcept { return _value; }

    /**
     * @brief Check if the key is empty
     */
    [[nodiscard]] bool empty() const noexcept { return _value.empty(); }

    // Comparisons
    [[nodiscard]] bool operator==(TimeKey const & other) const noexcept { return _value == other._value; }
    [[nodiscard]] bool operator!=(TimeKey const & other) const noexcept { return _value != other._value; }
    [[nodiscard]] bool operator<(TimeKey const & other) const noexcept { return _value < other._value; }

    /**
     * @brief Stream insertion for TimeKey (hidden friend template via <iosfwd>)
     */
    template<typename CharT, typename Traits>
    friend std::basic_ostream<CharT, Traits> & operator<<(
            std::basic_ostream<CharT, Traits> & os,
            TimeKey const & key) {
        return os << key._value;
    }

private:
    std::string _value;
};

/**
 * @brief Convert DataKey to std::string
 */
inline std::string to_string(DataKey const & key) { return key.str(); }

/**
 * @brief Convert TimeKey to std::string
 */
inline std::string to_string(TimeKey const & key) { return key.str(); }

/**
 * @brief std::hash specialization for DataKey
 */
template<>
struct std::hash<DataKey> {
    std::size_t operator()(DataKey const & key) const noexcept {
        return std::hash<std::string>{}(key.str());
    }
};

/**
 * @brief std::hash specialization for TimeKey
 */
template<>
struct std::hash<TimeKey> {
    std::size_t operator()(TimeKey const & key) const noexcept {
        return std::hash<std::string>{}(key.str());
    }
};

#endif// STRONG_TIME_TYPES_HPP