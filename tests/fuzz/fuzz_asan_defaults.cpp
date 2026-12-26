/**
 * @file fuzz_asan_defaults.cpp
 * @brief Default AddressSanitizer runtime options for FuzzTest executables.
 *
 * vcpkg builds Abseil (libabsl_raw_hash_set / libre2) without ASan, whereas
 * FuzzTest headers instantiated inside ASan-instrumented fuzz executables
 * compile with ABSL_HAVE_ADDRESS_SANITIZER defined. That mismatch causes
 * header-side HashSetResizeHelper::InitializeSlots to manually poison slots
 * (shadow byte 0xf7) while vcpkg's PrepareInsertNonSoo does not unpoison them,
 * causing false-positive use-after-poison crashes in FuzzTest's
 * TableOfRecentlyComparedBuffers when SanitizerCoverage is active.
 *
 * Disabling manual user poisoning (allow_user_poisoning=0) avoids this vcpkg
 * ABI mismatch while keeping all real ASan checks (heap/stack/global buffer
 * overflows, use-after-free, double-free) fully enabled.
 */

#if defined(__linux__)
extern "C" __attribute__((visibility("default"), used)) char const *
__asan_default_options() {// NOLINT(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp)
    return "detect_leaks=0:allow_user_poisoning=0:hard_rss_limit_mb=4096";
}
#endif
