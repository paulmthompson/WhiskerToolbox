#include "Line_Data_Binary.hpp"

#include "Lines/Line_Data.hpp"
#include "common/Serialization.hpp"

#include <capnp/message.h>
#include <capnp/serialize.h>
#include <kj/array.h>
#include <spdlog/spdlog.h>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>


bool save(std::string const & filepath,
          LineData const & data,
          CapnProtoLineFormat const & /*format*/) {
    std::filesystem::path const target_path(filepath);
    auto const parent = target_path.parent_path();
    if (!parent.empty() && !std::filesystem::exists(parent)) {
        std::filesystem::create_directories(parent);
        std::cout << "Created directory: " << parent << std::endl;
    }

    try {

        kj::Array<capnp::word> message_words = IO::CapnProto::serializeLineData(&data);
        kj::ArrayPtr<char const> message_chars = message_words.asChars();

        std::ofstream outfile(target_path, std::ios::binary | std::ios::trunc);
        if (!outfile.is_open()) {
            std::cerr << "Error: Could not open file for writing: " << target_path << std::endl;
            return false;
        }

        outfile.write(message_chars.begin(), message_chars.size());

        if (outfile.fail()) {
            std::cerr << "Error: Failed to write all data to file: " << target_path << std::endl;
            outfile.close();
            return false;
        }
        outfile.close();
        return true;

    } catch (kj::Exception const & e) {
        std::cerr << "Cap'n Proto Exception during save: " << e.getDescription().cStr() << std::endl;
        return false;
    } catch (std::exception const & e) {
        std::cerr << "Standard Exception during save: " << e.what() << std::endl;
        return false;
    }
}

bool save(LineData const & data, BinaryLineSaverOptions const & opts) {
    auto const target_path = std::filesystem::path(opts.parent_dir) / opts.filename;
    return save(target_path.string(), data, CapnProtoLineFormat{});
}

std::shared_ptr<LineData> load(std::string const & filepath,
                               CapnProtoLineFormat const & /*format*/) {
    try {
        std::ifstream infile(filepath, std::ios::binary | std::ios::ate);
        if (!infile.is_open()) {
            std::cerr << "Error: Could not open file for reading: " << filepath << std::endl;
            return nullptr;
        }

        std::streamsize const size = infile.tellg();
        infile.seekg(0, std::ios::beg);

        if (size == 0) {
            std::cerr << "Error: File is empty: " << filepath << std::endl;
            return nullptr;
        }
        if (size % sizeof(capnp::word) != 0) {
            std::cerr << "Error: File size "
                      << size
                      << " is not a multiple of Cap'n Proto word size ("
                      << sizeof(capnp::word)
                      << ") for file: "
                      << filepath << std::endl;
            return nullptr;
        }

        kj::Array<capnp::word> words = kj::heapArray<capnp::word>(size / sizeof(capnp::word));
        if (!infile.read(reinterpret_cast<char *>(words.begin()), size)) {
            std::cerr << "Error: Failed to read all data from file: " << filepath << std::endl;
            infile.close();
            return nullptr;
        }
        infile.close();

        capnp::ReaderOptions options;
        options.traversalLimitInWords = 256ull * 1024 * 1024;
        return IO::CapnProto::deserializeLineData(words.asPtr(), options);

    } catch (kj::Exception const & e) {
        std::cerr << "Cap'n Proto Exception during load: " << e.getDescription().cStr() << std::endl;
        return nullptr;
    } catch (std::exception const & e) {
        std::cerr << "Standard Exception during load: " << e.what() << std::endl;
        return nullptr;
    }
}

std::shared_ptr<LineData> load(BinaryLineLoaderOptions & opts) {
    return load(opts.file_path, CapnProtoLineFormat{});
}

/*
std::shared_ptr<LineData> BinaryFileCapnpStorage::loadMemoryMapped(const void* mapped_data, size_t mapped_size) {
    if (!mapped_data || mapped_size == 0) {
        std::cerr << "Error: Invalid memory mapped region provided." << std::endl;
        return nullptr;
    }
    if (mapped_size % sizeof(capnp::word) != 0) {
        std::cerr << "Error: Mapped size " << mapped_size << " is not a multiple of Cap'n Proto word size (" << sizeof(capnp::word) << ")." << std::endl;
        return nullptr;
    }

}
*/
