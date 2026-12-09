// SPDX-License-Identifier: LGPL-2.1-or-later

#pragma once

#include <cstddef>
#include <cstdint>
#include <istream>
#include <memory>
#include <optional>
#include <ostream>
#include <string>
#include <vector>

#include <FCGlobal.h>

namespace Base
{

/** Metadata for a single entry inside a ZIP archive. */
struct ZipEntryInfo
{
    std::string name;
    std::uint64_t index {0};
    std::uint64_t size {0};
    bool isDirectory {false};
};

class ZipArchiveWriter;

/** Read-only ZIP archive reader backed by libzip.
 *
 * Opens either a UTF-8 file path or a seekable std::istream&. Returned entry
 * streams hold a shared reference to the archive handle so destroying the
 * reader before an entry stream cannot dangle.
 */
class BaseExport ZipArchiveReader
{
public:
    ZipArchiveReader();
    explicit ZipArchiveReader(const std::string& filePath);
    /// The caller must keep @a stream alive while this reader or any opened
    /// entry stream remains in use.
    explicit ZipArchiveReader(std::istream& stream);
    ~ZipArchiveReader();

    ZipArchiveReader(const ZipArchiveReader&) = delete;
    ZipArchiveReader& operator=(const ZipArchiveReader&) = delete;
    ZipArchiveReader(ZipArchiveReader&&) noexcept;
    ZipArchiveReader& operator=(ZipArchiveReader&&) noexcept;

    bool isValid() const;
    std::size_t entryCount() const;
    std::vector<ZipEntryInfo> entries() const;

    std::optional<ZipEntryInfo> getEntry(std::uint64_t index) const;
    std::optional<ZipEntryInfo> getEntry(const std::string& name) const;

    std::unique_ptr<std::istream> openEntry(std::uint64_t index) const;
    std::unique_ptr<std::istream> openEntry(const std::string& name) const;

    void close();

private:
    friend class ZipArchiveWriter;
    struct ArchiveState;

    std::shared_ptr<ArchiveState> archive;
};

using ZipReader = ZipArchiveReader;

/** ZIP archive writer backed by libzip with bounded-RAM + single spill file staging.
 *
 * Supports three entry-addition paths:
 *  1. addFileFromPath(): zero-RAM file source read directly from disk.
 *  2. copyEntryFrom(): zero-RAM raw compressed copy from a ZipArchiveReader.
 *  3. beginEntry() / stream() / endEntry(): streamed entries buffered in RAM up
 *     to @a ramBudgetBytes (default 16 MiB), then spilled sequentially into a
 *     single temporary file deleted on finish()/discard()/destruction.
 */
class BaseExport ZipArchiveWriter
{
public:
    static constexpr std::size_t DefaultRamBudgetBytes = 16U * 1024U * 1024U;

    explicit ZipArchiveWriter(
        const std::string& filePath,
        std::size_t ramBudgetBytes = DefaultRamBudgetBytes
    );
    explicit ZipArchiveWriter(
        std::ostream& outputStream,
        std::size_t ramBudgetBytes = DefaultRamBudgetBytes
    );
    ~ZipArchiveWriter();

    ZipArchiveWriter(const ZipArchiveWriter&) = delete;
    ZipArchiveWriter& operator=(const ZipArchiveWriter&) = delete;
    ZipArchiveWriter(ZipArchiveWriter&&) = delete;
    ZipArchiveWriter& operator=(ZipArchiveWriter&&) = delete;

    void setComment(const std::string& comment);
    /// 0 stores uncompressed; 1..9 uses deflate at that level; <0 uses default.
    void setCompressionLevel(int level);

    std::ostream& beginEntry(const std::string& entryName);
    void endEntry();

    std::ostream& stream();
    const std::ostream& stream() const;

    /// Adds an entry directly from disk; source file must remain intact until finish().
    void addFileFromPath(const std::string& entryName, const std::string& filePath);

    /// Raw-copies compressed bytes from @a sourceReader without recompression.
    void copyEntryFrom(
        const ZipArchiveReader& sourceReader,
        const std::string& sourceEntryName,
        const std::string& destEntryName = {}
    );

    void finish();
    void discard() noexcept;
    bool hasSpilled() const;

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

}  // namespace Base
