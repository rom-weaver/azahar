// Copyright 2020-2026 Citra Emulator Project / Azahar Emulator Project
// Licensed under GPLv2 or any later version
// Refer to the misc/licenses/gplv2.txt file included.

// Copyright 2019 yuzu Emulator Project
// Licensed under GPLv2 or any later version
// Refer to the misc/licenses/gplv2.txt file included.

#include <algorithm>
#include <chrono>
#include <ctime>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <fmt/format.h>
#include <zstd.h>
#include <zstd_seekable.h>

#include <boost/serialization/base_object.hpp>
#include <boost/serialization/unique_ptr.hpp>
#include "common/alignment.h"
#include "common/archives.h"
#include "common/assert.h"
#include "common/file_derived.h"
#include "common/logging/log.h"
#include "common/zstd_compression.h"

namespace Common::Compression {
std::vector<u8> CompressDataZSTD(std::span<const u8> source, s32 compression_level) {
    compression_level = std::clamp(compression_level, ZSTD_minCLevel(), ZSTD_maxCLevel());
    const std::size_t max_compressed_size = ZSTD_compressBound(source.size());

    if (ZSTD_isError(max_compressed_size)) {
        LOG_ERROR(Common, "Error determining ZSTD maximum compressed size: {} ({})",
                  ZSTD_getErrorName(max_compressed_size), max_compressed_size);
        return {};
    }

    std::vector<u8> compressed(max_compressed_size);
    const std::size_t compressed_size = ZSTD_compress(
        compressed.data(), compressed.size(), source.data(), source.size(), compression_level);

    if (ZSTD_isError(compressed_size)) {
        LOG_ERROR(Common, "Error compressing ZSTD data: {} ({})",
                  ZSTD_getErrorName(compressed_size), compressed_size);
        return {};
    }

    compressed.resize(compressed_size);
    return compressed;
}

std::vector<u8> CompressDataZSTDDefault(std::span<const u8> source) {
    return CompressDataZSTD(source, ZSTD_CLEVEL_DEFAULT);
}

std::size_t GetDecompressedSize(std::span<const u8> compressed) {
    return ZSTD_getFrameContentSize(compressed.data(), compressed.size());
}

std::vector<u8> DecompressDataZSTD(std::span<const u8> compressed) {
    const std::size_t decompressed_size = GetDecompressedSize(compressed);

    if (decompressed_size == ZSTD_CONTENTSIZE_UNKNOWN) {
        LOG_ERROR(Common, "ZSTD decompressed size could not be determined.");
        return {};
    }
    if (decompressed_size == ZSTD_CONTENTSIZE_ERROR || ZSTD_isError(decompressed_size)) {
        LOG_ERROR(Common, "Error determining ZSTD decompressed size: {} ({})",
                  ZSTD_getErrorName(decompressed_size), decompressed_size);
        return {};
    }

    std::vector<u8> decompressed(decompressed_size);
    const std::size_t uncompressed_result_size = ZSTD_decompress(
        decompressed.data(), decompressed.size(), compressed.data(), compressed.size());

    if (decompressed_size != uncompressed_result_size) {
        LOG_ERROR(Common, "ZSTD decompression expected {} bytes, got {}", decompressed_size,
                  uncompressed_result_size);
        return {};
    }
    if (ZSTD_isError(uncompressed_result_size)) {
        LOG_ERROR(Common, "Error decompressing ZSTD data: {} ({})",
                  ZSTD_getErrorName(uncompressed_result_size), uncompressed_result_size);
        return {};
    }

    return decompressed;
}

static std::size_t ThrowOnError(std::size_t result) {
    if (ZSTD_isError(result)) {
        throw std::runtime_error(fmt::format("ZSTD error: {}", ZSTD_getErrorName(result)));
    }
    return result;
}

ZSTDOutputBuffer::ZSTDOutputBuffer(std::vector<u8>& destination_)
    : destination{destination_}, chunk(ZSTD_CStreamOutSize()), context{ZSTD_createCCtx()} {}

ZSTDOutputBuffer::~ZSTDOutputBuffer() {
    ZSTD_freeCCtx(context);
}

void ZSTDOutputBuffer::Compress(const void* data, std::size_t size, bool is_last) {
    ZSTD_inBuffer input{data, size, 0};
    const auto mode = is_last ? ZSTD_e_end : ZSTD_e_continue;
    std::size_t remaining = 0;
    do {
        ZSTD_outBuffer output{chunk.data(), chunk.size(), 0};
        remaining = ThrowOnError(ZSTD_compressStream2(context, &output, &input, mode));
        destination.insert(destination.end(), chunk.begin(), chunk.begin() + output.pos);
    } while (is_last ? remaining != 0 : input.pos < input.size);
}

void ZSTDOutputBuffer::Finish() {
    Compress(nullptr, 0, true);
}

ZSTDOutputBuffer::int_type ZSTDOutputBuffer::overflow(int_type character) {
    if (!traits_type::eq_int_type(character, traits_type::eof())) {
        const char value = traits_type::to_char_type(character);
        Compress(&value, 1, false);
    }
    return traits_type::not_eof(character);
}

std::streamsize ZSTDOutputBuffer::xsputn(const char* data, std::streamsize size) {
    Compress(data, static_cast<std::size_t>(size), false);
    return size;
}

ZSTDInputBuffer::ZSTDInputBuffer(std::span<const u8> source_)
    : source{source_}, chunk(ZSTD_DStreamOutSize()), context{ZSTD_createDCtx()} {}

ZSTDInputBuffer::~ZSTDInputBuffer() {
    ZSTD_freeDCtx(context);
}

std::size_t ZSTDInputBuffer::Decompress(char* data, std::size_t size) {
    ZSTD_outBuffer output{data, size, 0};
    while (output.pos == 0) {
        ZSTD_inBuffer input{source.data(), source.size(), 0};
        const std::size_t remaining = ThrowOnError(ZSTD_decompressStream(context, &output, &input));
        source = source.subspan(input.pos);
        // The frame has ended, or its rest is missing.
        if (output.pos == 0 && (remaining == 0 || source.empty())) {
            break;
        }
    }
    return output.pos;
}

ZSTDInputBuffer::int_type ZSTDInputBuffer::underflow() {
    const std::size_t size = Decompress(chunk.data(), chunk.size());
    setg(chunk.data(), chunk.data(), chunk.data() + size);
    return size == 0 ? traits_type::eof() : traits_type::to_int_type(chunk.front());
}

std::streamsize ZSTDInputBuffer::xsgetn(char* data, std::streamsize size) {
    std::streamsize copied = std::min<std::streamsize>(size, egptr() - gptr());
    std::copy_n(gptr(), copied, data);
    gbump(static_cast<int>(copied));
    while (copied < size) {
        // A large block goes straight to its place. A small one leaves the rest for the next read.
        if (size - copied >= static_cast<std::streamsize>(chunk.size())) {
            const std::size_t written =
                Decompress(data + copied, static_cast<std::size_t>(size - copied));
            if (written == 0) {
                break;
            }
            copied += static_cast<std::streamsize>(written);
            continue;
        }
        if (traits_type::eq_int_type(underflow(), traits_type::eof())) {
            break;
        }
        const auto part = std::min<std::streamsize>(size - copied, egptr() - gptr());
        std::copy_n(gptr(), part, data + copied);
        gbump(static_cast<int>(part));
        copied += part;
    }
    return copied;
}

} // namespace Common::Compression

namespace FileUtil {

template <typename T>
void ReadFromIStream(std::istringstream& s, T* out, size_t out_size) {
    s.read(reinterpret_cast<char*>(out), out_size);
}

template <typename T>
void WriteToOStream(std::ostringstream& s, const T* out, size_t out_size) {
    s.write(reinterpret_cast<const char*>(out), out_size);
}

Z3DSMetadata::Z3DSMetadata(const std::span<u8>& source_data) {
    if (source_data.empty())
        return;
    std::string buf(reinterpret_cast<const char*>(source_data.data()), source_data.size());
    std::istringstream in(buf, std::ios::binary);

    u8 version;
    ReadFromIStream(in, &version, sizeof(version));

    if (version != METADATA_VERSION) {
        return;
    }

    while (!in.eof()) {
        Item item;
        ReadFromIStream(in, &item, sizeof(Item));
        // If end item is reached, stop processing
        if (item.type == Item::TYPE_END) {
            break;
        }
        // Only binary type supported for now
        if (item.type != Item::TYPE_BINARY) {
            in.ignore(static_cast<std::streamsize>(item.name_len) + item.data_len);
            continue;
        }
        std::string name(item.name_len, '\0');
        std::vector<u8> data(item.data_len);
        ReadFromIStream(in, name.data(), name.size());
        ReadFromIStream(in, data.data(), data.size());
        items.insert({std::move(name), std::move(data)});
    }
}

std::vector<u8> Z3DSMetadata::AsBinary() {
    if (items.empty())
        return {};
    std::ostringstream out;
    u8 version = METADATA_VERSION;
    WriteToOStream(out, &version, sizeof(u8));

    for (const auto& it : items) {
        Item item{
            .type = Item::TYPE_BINARY,
            .name_len = static_cast<u8>(std::min<size_t>(0xFF, it.first.size())),
            .data_len = static_cast<u16>(std::min<size_t>(0xFFFF, it.second.size())),
        };
        WriteToOStream(out, &item, sizeof(item));
        WriteToOStream(out, it.first.data(), item.name_len);
        WriteToOStream(out, it.second.data(), item.data_len);
    }

    // Write end item
    Item end{};
    WriteToOStream(out, &end, sizeof(end));

    std::string out_str = out.str();
    return std::vector<u8>(out_str.begin(), out_str.end());
}

bool CompressZ3DSFile(const std::string& src_file_name, const std::string& dst_file_name,
                      const std::array<u8, 4>& underlying_magic, size_t frame_size,
                      std::function<ProgressCallback>&& update_callback,
                      std::unordered_map<std::string, std::vector<u8>> metadata) {

    IOFile in_file(src_file_name, "rb");
    if (!in_file.IsOpen()) {
        LOG_ERROR(Common_Filesystem, "Failed to open source file: {}", src_file_name);
        return false;
    }

    std::unique_ptr<IOFile> out_file = std::make_unique<IOFile>(dst_file_name, "wb");
    if (!out_file->IsOpen()) {
        LOG_ERROR(Common_Filesystem, "Failed to open destination file: {}", dst_file_name);
        return false;
    }

    if (Z3DSReadIOFile::GetUnderlyingFileMagic(&in_file) != std::nullopt) {
        LOG_ERROR(Common_Filesystem, "Source file is already compressed, nothing to do: {}",
                  src_file_name);
        return false;
    }

    Z3DSWriteIOFile out_compress_file(std::move(out_file), underlying_magic, frame_size);

    for (auto& it : metadata) {
        std::string val_str(it.second.size(), '\0');
        memcpy(val_str.data(), it.second.data(), val_str.size());
        out_compress_file.Metadata().Add(it.first, val_str);
    }

    size_t next_chunk = out_compress_file.GetNextWriteHint();
    std::vector<u8> buffer(next_chunk);
    size_t in_size = in_file.GetSize();
    size_t written = 0;

    while (written != in_size) {
        size_t to_read = ((in_size - written) > next_chunk) ? next_chunk : (in_size - written);
        if (buffer.size() < to_read) {
            buffer.resize(to_read);
        }
        if (in_file.ReadBytes(buffer.data(), to_read) != to_read) {
            LOG_ERROR(Common_Filesystem, "Failed to read from source file");
            return false;
        }
        if (out_compress_file.WriteBytes(buffer.data(), to_read) != to_read) {
            LOG_ERROR(Common_Filesystem, "Failed to write to destination file");
        }
        written += to_read;
        next_chunk = out_compress_file.GetNextWriteHint();
        if (update_callback) {
            update_callback(written, in_size);
        }
    }
    LOG_INFO(Common_Filesystem, "File {} compressed successfully to {}", src_file_name,
             dst_file_name);
    return true;
}

bool DeCompressZ3DSFile(const std::string& src_file_name, const std::string& dst_file_name,
                        std::function<ProgressCallback>&& update_callback) {

    std::unique_ptr<IOFile> in_file = std::make_unique<IOFile>(src_file_name, "rb");
    if (!in_file->IsOpen()) {
        LOG_ERROR(Common_Filesystem, "Failed to open source file: {}", src_file_name);
        return false;
    }

    IOFile out_file(dst_file_name, "wb");
    if (!out_file.IsOpen()) {
        LOG_ERROR(Common_Filesystem, "Failed to open destination file: {}", dst_file_name);
        return false;
    }

    if (Z3DSReadIOFile::GetUnderlyingFileMagic(in_file.get()) == std::nullopt) {
        LOG_ERROR(Common_Filesystem,
                  "Source file is not compressed or is invalid, nothing to do: {}", src_file_name);
        return false;
    }

    Z3DSReadIOFile in_compress_file(std::move(in_file));
    size_t next_chunk = 64 * 1024 * 1024;
    std::vector<u8> buffer(next_chunk);
    size_t in_size = in_compress_file.GetSize();
    size_t written = 0;

    while (written != in_size) {
        size_t to_read = (in_size - written) > next_chunk ? next_chunk : (in_size - written);
        if (buffer.size() < to_read) {
            buffer.resize(to_read);
        }
        if (in_compress_file.ReadBytes(buffer.data(), to_read) != to_read) {
            LOG_ERROR(Common_Filesystem, "Failed to read from source file");
            return false;
        }
        if (out_file.WriteBytes(buffer.data(), to_read) != to_read) {
            LOG_ERROR(Common_Filesystem, "Failed to write to destination file");
        }
        written += to_read;
        if (update_callback) {
            update_callback(written, in_size);
        }
    }
    LOG_INFO(Common_Filesystem, "File {} decompressed successfully to {}", src_file_name,
             dst_file_name);
    return true;
}
} // namespace FileUtil
