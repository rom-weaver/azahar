// Copyright 2020-2026 Citra Emulator Project / Azahar Emulator Project
// Licensed under GPLv2 or any later version
// Refer to the misc/licenses/gplv2.txt file included.

// Copyright 2019 yuzu Emulator Project
// Licensed under GPLv2 or any later version
// Refer to the misc/licenses/gplv2.txt file included.

#pragma once

#include <span>
#include <streambuf>
#include <unordered_map>
#include <vector>

#include <boost/serialization/array.hpp>
#include <boost/serialization/unordered_map.hpp>
#include "common/archives.h"
#include "common/common_types.h"

struct ZSTD_CCtx_s;
struct ZSTD_DCtx_s;

namespace Common::Compression {

/**
 * Compresses a source memory region with Zstandard and returns the compressed data in a vector.
 *
 * @param source the uncompressed source memory region.
 * @param compression_level the used compression level. Should be between 1 and 22.
 *
 * @return the compressed data.
 */
[[nodiscard]] std::vector<u8> CompressDataZSTD(std::span<const u8> source, s32 compression_level);

/**
 * Compresses a source memory region with Zstandard with the default compression level and returns
 * the compressed data in a vector.
 *
 * @param source the uncompressed source memory region.
 *
 * @return the compressed data.
 */
[[nodiscard]] std::vector<u8> CompressDataZSTDDefault(std::span<const u8> source);

/**
 * Gets the decompressed size of the specified Zstandard compressed memory region.
 *
 * @param compressed the compressed source memory region.
 *
 * @return the size of the decompressed data.
 */
[[nodiscard]] std::size_t GetDecompressedSize(std::span<const u8> compressed);

/**
 * Decompresses a source memory region with Zstandard and returns the uncompressed data in a vector.
 *
 * @param compressed the compressed source memory region.
 *
 * @return the decompressed data.
 */
[[nodiscard]] std::vector<u8> DecompressDataZSTD(std::span<const u8> compressed);

/// Appends what is written to it to a vector, as one Zstandard frame. Throws on a Zstandard error.
class ZSTDOutputBuffer final : public std::streambuf {
public:
    explicit ZSTDOutputBuffer(std::vector<u8>& destination);
    ~ZSTDOutputBuffer() override;

    /// Ends the frame. Nothing can be written after it.
    void Finish();

protected:
    int_type overflow(int_type character) override;
    std::streamsize xsputn(const char* data, std::streamsize size) override;

private:
    void Compress(const void* data, std::size_t size, bool is_last);

    std::vector<u8>& destination;
    std::vector<u8> chunk;
    ZSTD_CCtx_s* context;
};

/// Reads the contents of one Zstandard frame. Throws on a Zstandard error.
class ZSTDInputBuffer final : public std::streambuf {
public:
    explicit ZSTDInputBuffer(std::span<const u8> source);
    ~ZSTDInputBuffer() override;

protected:
    int_type underflow() override;
    std::streamsize xsgetn(char* data, std::streamsize size) override;

private:
    /// Returns the number of bytes written, which is zero only at the end of the frame.
    std::size_t Decompress(char* data, std::size_t size);

    std::span<const u8> source;
    std::vector<char> chunk;
    ZSTD_DCtx_s* context;
};

} // namespace Common::Compression

namespace FileUtil {

using ProgressCallback = void(std::size_t, std::size_t);

bool CompressZ3DSFile(const std::string& src_file, const std::string& dst_file,
                      const std::array<u8, 4>& underlying_magic, size_t frame_size,
                      std::function<ProgressCallback>&& update_callback = nullptr,
                      std::unordered_map<std::string, std::vector<u8>> metadata = {});

bool DeCompressZ3DSFile(const std::string& src_file, const std::string& dst_file,
                        std::function<ProgressCallback>&& update_callback = nullptr);

} // namespace FileUtil