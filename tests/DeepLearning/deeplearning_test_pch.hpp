/**
 * @file deeplearning_test_pch.hpp
 * @brief Precompiled header for test_DeepLearning combining LibTorch ATen headers with Catch2.
 *
 * Includes LibTorch ATen headers before Catch2 and undefines LibTorch's CHECK macro
 * (from c10/util/logging_is_not_google_glog.h) so Catch2's CHECK(...) macro remains active
 * without macro redefinition warnings.
 */

#ifndef DEEP_LEARNING_TEST_PCH_HPP
#define DEEP_LEARNING_TEST_PCH_HPP

#include <ATen/Functions.h>
#include <ATen/core/Tensor.h>

#ifdef CHECK
#undef CHECK
#endif

#include "../whiskertoolbox_test_pch.hpp"

#endif// DEEP_LEARNING_TEST_PCH_HPP
