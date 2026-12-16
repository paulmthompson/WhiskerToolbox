#include "AtomicWrite.hpp"
#include <fstream>
#include <iostream>
#include <system_error>

namespace {

/**
 * For non-mission-critical apps, we ensure the C++ buffer is flushed
 * to the OS. The OS will then handle the physical write during the
 * close() or shortly after.
 */
bool prepareForRename(std::ofstream & stream) {
    stream.flush();
    return stream.good();
}

}// anonymous namespace

bool atomicWritePath(
        std::filesystem::path const & target_path,
        std::function<bool(std::filesystem::path const &)> const & write_callback) {

    if (!write_callback) return false;

    // 1. Ensure parent directory exists
    auto parent = target_path.parent_path();
    if (!parent.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(parent, ec);
        if (ec) return false;
    }

    // 2. Build temporary path (e.g., "data.parquet.tmp")
    auto tmp_path = target_path;
    tmp_path += ".tmp";

    // 3. Run callback to populate temporary file; clean up on error or exception
    bool ok = false;
    try {
        ok = write_callback(tmp_path);
    } catch (...) {
        std::error_code remove_ec;
        std::filesystem::remove(tmp_path, remove_ec);
        throw;
    }

    if (!ok) {
        std::error_code remove_ec;
        std::filesystem::remove(tmp_path, remove_ec);
        return false;
    }

    // 4. Atomically rename temp → target
    std::error_code rename_ec;
    std::filesystem::rename(tmp_path, target_path, rename_ec);

    if (rename_ec) {
        std::error_code remove_ec;
        std::filesystem::remove(tmp_path, remove_ec);
        return false;
    }

    return true;
}

bool atomicWriteFile(
        std::filesystem::path const & target_path,
        std::function<bool(std::ostream &)> const & write_callback) {

    if (!write_callback) return false;

    return atomicWritePath(target_path, [&](std::filesystem::path const & tmp_path) {
        std::ofstream ofs(tmp_path, std::ios::binary | std::ios::trunc);
        if (!ofs.is_open()) return false;

        return write_callback(ofs) && prepareForRename(ofs);
    });
}
