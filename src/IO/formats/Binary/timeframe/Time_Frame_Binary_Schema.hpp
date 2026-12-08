/**
 * @file Time_Frame_Binary_Schema.hpp
 * @brief ParameterSchema factories for binary TimeFrame loader formats.
 */
#ifndef TIME_FRAME_BINARY_SCHEMA_HPP
#define TIME_FRAME_BINARY_SCHEMA_HPP

#include "ParameterSchema/ParameterSchema.hpp"

[[nodiscard]] ParameterSchema getBinaryTimeFrameEventsLoaderSchema();
[[nodiscard]] ParameterSchema getBinaryTimeFrameLengthLoaderSchema();

#endif// TIME_FRAME_BINARY_SCHEMA_HPP
