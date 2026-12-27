/**
 * @file DM_DataType.hpp
 * @brief Core container category enumeration (`DM_DataType`) and forward declarations.
 *
 * Defines the zero-dependency `DM_DataType` discriminator and forward declarations for all
 * core data object container types so lower-tier libraries and interfaces can identify
 * container categories without including concrete container headers.
 *
 * @note Intentionally has zero library dependencies; string formatting, parsing, and
 *       container storage orchestration live in upper-tier libraries.
 */
#ifndef DATAMANAGERFWD_HPP
#define DATAMANAGERFWD_HPP

class AnalogTimeSeries;
class DigitalEventSeries;
class DigitalIntervalSeries;
class LineData;
class MaskData;
class MediaData;
class PointData;
class RaggedAnalogTimeSeries;
class TensorData;

/**
 * @brief Discriminator identifying the logical category of a data container or clock.
 */
enum class DM_DataType {
    Video,
    Images,
    Media,
    Points,
    Mask,
    Line,
    Analog,
    RaggedAnalog,
    DigitalEvent,
    DigitalInterval,
    Tensor,
    Time,
    Unknown
};

#endif// DATAMANAGERFWD_HPP