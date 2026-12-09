// SPDX-License-Identifier: LGPL-2.1-or-later

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <streambuf>
#include <string>
#include <vector>

#include <xercesc/util/PlatformUtils.hpp>
#include <zlib.h>

#include <Base/Exception.h>
#include <Base/FileInfo.h>
#include <Base/GZipStream.h>
#include <Base/Persistence.h>
#include <Base/Reader.h>
#include <Base/Stream.h>
#include <Base/Writer.h>
#include <Base/ZipArchive.h>

// NOLINTBEGIN(cppcoreguidelines-*,readability-*)

namespace
{

class TempDirGuard
{
public:
    TempDirGuard()
    {
        auto base = std::filesystem::temp_directory_path();
        path = base / ("fc_zip_test_" + std::to_string(reinterpret_cast<std::uintptr_t>(this)));
        std::filesystem::remove_all(path);
        std::filesystem::create_directories(path);
    }

    ~TempDirGuard()
    {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }

    std::string file(const std::string& name) const
    {
        return (path / name).string();
    }

private:
    std::filesystem::path path;
};

std::string readAll(std::istream& is)
{
    std::ostringstream oss;
    oss << is.rdbuf();
    return oss.str();
}

std::string makePattern(std::size_t size, unsigned seed = 17)
{
    std::string out(size, '\0');
    unsigned state = seed;
    for (std::size_t i = 0; i < size; ++i) {
        state = state * 1103515245U + 12345U;
        out[i] = static_cast<char>((state >> 16) & 0xFFU);
    }
    return out;
}

std::string gunzipBytes(const std::string& compressed)
{
    z_stream zs {};
    EXPECT_EQ(inflateInit2(&zs, 15 + 16), Z_OK);
    zs.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(compressed.data()));
    zs.avail_in = static_cast<uInt>(compressed.size());

    std::string out;
    char buf[4096];
    int rc = Z_OK;
    while (rc == Z_OK) {
        zs.next_out = reinterpret_cast<Bytef*>(buf);
        zs.avail_out = sizeof(buf);
        rc = inflate(&zs, Z_NO_FLUSH);
        std::size_t produced = sizeof(buf) - zs.avail_out;
        out.append(buf, produced);
    }
    EXPECT_EQ(rc, Z_STREAM_END);
    EXPECT_EQ(inflateEnd(&zs), Z_OK);
    return out;
}

std::size_t countSpillFilesInTempDir()
{
    std::size_t count = 0;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(Base::FileInfo::getTempPath(), ec)) {
        const std::string name = entry.path().filename().string();
        if (name.rfind("fc_zip_spill_", 0) == 0) {
            ++count;
        }
    }
    return count;
}

// Parse local file headers in a raw ZIP byte buffer to inspect compression method and
// compressed size directly (verifying true raw-copy without recompression).
struct LocalHeaderSummary
{
    std::uint16_t method {0};
    std::uint32_t crc {0};
    std::uint32_t compSize {0};
};

std::optional<LocalHeaderSummary> findLocalHeader(const std::string& rawZip, const std::string& name)
{
    auto readU16 = [&](std::size_t off) -> std::uint16_t {
        return static_cast<std::uint16_t>(
            static_cast<unsigned char>(rawZip[off])
            | (static_cast<std::uint16_t>(static_cast<unsigned char>(rawZip[off + 1])) << 8)
        );
    };
    auto readU32 = [&](std::size_t off) -> std::uint32_t {
        return static_cast<std::uint32_t>(static_cast<unsigned char>(rawZip[off]))
            | (static_cast<std::uint32_t>(static_cast<unsigned char>(rawZip[off + 1])) << 8)
            | (static_cast<std::uint32_t>(static_cast<unsigned char>(rawZip[off + 2])) << 16)
            | (static_cast<std::uint32_t>(static_cast<unsigned char>(rawZip[off + 3])) << 24);
    };

    std::size_t pos = 0;
    while (pos + 30 <= rawZip.size() && readU32(pos) == 0x04034b50U) {
        const std::uint16_t method = readU16(pos + 8);
        const std::uint32_t crc = readU32(pos + 14);
        const std::uint32_t compSize = readU32(pos + 18);
        const std::uint16_t nameLen = readU16(pos + 26);
        const std::uint16_t extraLen = readU16(pos + 28);
        const std::size_t dataStart = pos + 30 + nameLen + extraLen;
        if (dataStart + compSize > rawZip.size()) {
            break;
        }
        if (rawZip.compare(pos + 30, nameLen, name) == 0) {
            return LocalHeaderSummary {method, crc, compSize};
        }
        pos = dataStart + compSize;
    }
    return std::nullopt;
}

// Non-seekable ostream wrapper to verify ZipArchiveWriter(std::ostream&) works on any stream.
class NonSeekableStreamBuf final: public std::streambuf
{
public:
    std::string data;

protected:
    int_type overflow(int_type ch) override
    {
        if (!traits_type::eq_int_type(ch, traits_type::eof())) {
            data.push_back(traits_type::to_char_type(ch));
        }
        return traits_type::not_eof(ch);
    }
};

// Craft a minimal valid ZIP containing one stored entry using bit 3 (data descriptor)
// where local header CRC/sizes are 0 and actual values appear in the trailing data descriptor
// and central directory.
std::string buildDataDescriptorZip(const std::string& name, const std::string& payload)
{
    auto appendU16 = [](std::string& s, std::uint16_t v) {
        s.push_back(static_cast<char>(v & 0xFFU));
        s.push_back(static_cast<char>((v >> 8) & 0xFFU));
    };
    auto appendU32 = [](std::string& s, std::uint32_t v) {
        s.push_back(static_cast<char>(v & 0xFFU));
        s.push_back(static_cast<char>((v >> 8) & 0xFFU));
        s.push_back(static_cast<char>((v >> 16) & 0xFFU));
        s.push_back(static_cast<char>((v >> 24) & 0xFFU));
    };

    const auto crc = static_cast<std::uint32_t>(
        crc32(0L, reinterpret_cast<const Bytef*>(payload.data()), static_cast<uInt>(payload.size()))
    );
    const auto sz = static_cast<std::uint32_t>(payload.size());
    const auto nameLen = static_cast<std::uint16_t>(name.size());

    std::string zip;

    // Local file header (bit 3 set, crc/comp/uncomp = 0)
    appendU32(zip, 0x04034b50U);
    appendU16(zip, 20);       // version needed
    appendU16(zip, 0x0008U);  // general purpose bit flag: bit 3 (data descriptor)
    appendU16(zip, 0);        // method: STORE
    appendU16(zip, 0);        // mod time
    appendU16(zip, 0);        // mod date
    appendU32(zip, 0);        // crc32 (deferred)
    appendU32(zip, 0);        // comp size (deferred)
    appendU32(zip, 0);        // uncomp size (deferred)
    appendU16(zip, nameLen);
    appendU16(zip, 0);  // extra len
    zip.append(name);
    zip.append(payload);

    // Data descriptor with signature
    appendU32(zip, 0x08074b50U);
    appendU32(zip, crc);
    appendU32(zip, sz);
    appendU32(zip, sz);

    const auto cdOffset = static_cast<std::uint32_t>(zip.size());

    // Central directory header
    appendU32(zip, 0x02014b50U);
    appendU16(zip, 20);       // version made by
    appendU16(zip, 20);       // version needed
    appendU16(zip, 0x0008U);  // flags
    appendU16(zip, 0);        // method: STORE
    appendU16(zip, 0);        // mod time
    appendU16(zip, 0);        // mod date
    appendU32(zip, crc);
    appendU32(zip, sz);
    appendU32(zip, sz);
    appendU16(zip, nameLen);
    appendU16(zip, 0);  // extra len
    appendU16(zip, 0);  // comment len
    appendU16(zip, 0);  // disk start
    appendU16(zip, 0);  // internal attr
    appendU32(zip, 0);  // external attr
    appendU32(zip, 0);  // local header offset
    zip.append(name);

    const auto cdSize = static_cast<std::uint32_t>(zip.size()) - cdOffset;

    // End of central directory record
    appendU32(zip, 0x06054b50U);
    appendU16(zip, 0);  // disk number
    appendU16(zip, 0);  // start disk
    appendU16(zip, 1);  // entries on disk
    appendU16(zip, 1);  // total entries
    appendU32(zip, cdSize);
    appendU32(zip, cdOffset);
    appendU16(zip, 0);  // comment len

    return zip;
}

}  // namespace

TEST(ZipArchiveTest, InvalidAndMissingArchives)
{
    Base::ZipArchiveReader emptyReader;
    EXPECT_FALSE(emptyReader.isValid());
    EXPECT_EQ(emptyReader.entryCount(), 0U);
    EXPECT_TRUE(emptyReader.entries().empty());
    EXPECT_EQ(emptyReader.openEntry(0), nullptr);
    EXPECT_EQ(emptyReader.openEntry("Document.xml"), nullptr);

    Base::ZipArchiveReader missing("/nonexistent/path/to/archive.zip");
    EXPECT_FALSE(missing.isValid());

    std::istringstream garbage("this is definitely not a zip archive");
    Base::ZipArchiveReader invalidStream(garbage);
    EXPECT_FALSE(invalidStream.isValid());
}

TEST(ZipArchiveTest, EmptyArchiveRoundTrip)
{
    TempDirGuard dir;
    const std::string path = dir.file("empty.zip");

    {
        Base::ZipArchiveWriter writer(path);
        writer.finish();
    }

    EXPECT_TRUE(Base::FileInfo(path).exists());

    Base::ZipArchiveReader reader(path);
    EXPECT_TRUE(reader.isValid());
    EXPECT_EQ(reader.entryCount(), 0U);
    EXPECT_TRUE(reader.entries().empty());
}

TEST(ZipArchiveTest, FileAndStreamRoundTrip)
{
    TempDirGuard dir;
    const std::string path = dir.file("roundtrip.fcstd");
    const std::string xmlData = "<Document>Hello FreeCAD!</Document>";
    const std::string binData = makePattern(50000, 42);
    const std::string utf8Name = "folder/résumé_日本語.txt";
    const std::string utf8Payload = "UTF-8 payload content";

    {
        Base::ZipArchiveWriter writer(path);
        writer.setComment("FreeCAD Document");
        writer.setCompressionLevel(6);

        writer.beginEntry("Document.xml") << xmlData;
        writer.endEntry();

        writer.beginEntry("empty.dat");
        writer.endEntry();

        auto& binOut = writer.beginEntry("mesh.bin");
        binOut.write(binData.data(), static_cast<std::streamsize>(binData.size()));
        writer.endEntry();

        writer.beginEntry(utf8Name) << utf8Payload;
        writer.finish();
    }

    // Read from file path
    {
        Base::ZipArchiveReader reader(path);
        ASSERT_TRUE(reader.isValid());
        EXPECT_EQ(reader.entryCount(), 4U);

        const auto all = reader.entries();
        ASSERT_EQ(all.size(), 4U);
        EXPECT_EQ(all[0].index, 0U);
        EXPECT_EQ(all[0].name, "Document.xml");
        EXPECT_EQ(all[0].size, xmlData.size());
        EXPECT_EQ(all[1].name, "empty.dat");
        EXPECT_EQ(all[1].size, 0U);

        EXPECT_TRUE(reader.getEntry("Document.xml").has_value());
        EXPECT_FALSE(reader.getEntry("nonexistent.xml").has_value());

        auto docStream = reader.openEntry("Document.xml");
        ASSERT_NE(docStream, nullptr);
        EXPECT_EQ(readAll(*docStream), xmlData);

        auto emptyStream = reader.openEntry("empty.dat");
        ASSERT_NE(emptyStream, nullptr);
        EXPECT_EQ(readAll(*emptyStream), "");

        auto binStream = reader.openEntry("mesh.bin");
        ASSERT_NE(binStream, nullptr);
        EXPECT_EQ(readAll(*binStream), binData);

        auto utf8Stream = reader.openEntry(utf8Name);
        ASSERT_NE(utf8Stream, nullptr);
        EXPECT_EQ(readAll(*utf8Stream), utf8Payload);
    }

    // Read from seekable std::istream with non-zero base offset
    {
        std::ifstream ifs(path, std::ios::binary);
        std::string rawZip = readAll(ifs);
        std::istringstream prefixed("PREFIX_BYTES" + rawZip);
        prefixed.seekg(12, std::ios::beg);

        Base::ZipArchiveReader reader(prefixed);
        ASSERT_TRUE(reader.isValid());
        EXPECT_EQ(reader.entryCount(), 4U);

        auto binStream = reader.openEntry("mesh.bin");
        ASSERT_NE(binStream, nullptr);
        EXPECT_EQ(readAll(*binStream), binData);
    }
}

TEST(ZipArchiveTest, SeekableAndNonSeekableOStreamWriters)
{
    const std::string payload = makePattern(12345, 99);

    // Seekable std::ostringstream
    {
        std::ostringstream oss(std::ios::binary);
        Base::ZipArchiveWriter writer(oss);
        writer.beginEntry("a.bin").write(payload.data(), static_cast<std::streamsize>(payload.size()));
        writer.finish();

        std::istringstream iss(oss.str(), std::ios::binary);
        Base::ZipArchiveReader reader(iss);
        ASSERT_TRUE(reader.isValid());
        auto entry = reader.openEntry("a.bin");
        ASSERT_NE(entry, nullptr);
        EXPECT_EQ(readAll(*entry), payload);
    }

    // Non-seekable std::ostream
    {
        NonSeekableStreamBuf rawBuf;
        std::ostream nonSeekable(&rawBuf);
        Base::ZipArchiveWriter writer(nonSeekable);
        writer.beginEntry("b.bin").write(payload.data(), static_cast<std::streamsize>(payload.size()));
        writer.finish();

        std::istringstream iss(rawBuf.data, std::ios::binary);
        Base::ZipArchiveReader reader(iss);
        ASSERT_TRUE(reader.isValid());
        auto entry = reader.openEntry("b.bin");
        ASSERT_NE(entry, nullptr);
        EXPECT_EQ(readAll(*entry), payload);
    }
}

TEST(ZipArchiveTest, BoundedRamSpillRolloverEmptyEntriesAndCleanup)
{
    TempDirGuard dir;
    const std::string path = dir.file("spilled.zip");
    constexpr std::size_t ramBudget = 4096U;
    const std::size_t spillCountBefore = countSpillFilesInTempDir();

    const std::string smallInRam = makePattern(2000, 1);
    const std::string rolloverEntry = makePattern(12000, 2);

    constexpr int numExtraEntries = 150;
    std::vector<std::string> extraPayloads;
    extraPayloads.reserve(numExtraEntries);
    for (int i = 0; i < numExtraEntries; ++i) {
        extraPayloads.push_back(
            makePattern(3500 + static_cast<std::size_t>(i * 17), static_cast<unsigned>(i + 10))
        );
    }

    {
        Base::ZipArchiveWriter writer(path, ramBudget);

        // Entry 0 fits inside RAM budget: no spill file created yet.
        writer.beginEntry("small.bin")
            .write(smallInRam.data(), static_cast<std::streamsize>(smallInRam.size()));
        writer.endEntry();
        EXPECT_FALSE(writer.hasSpilled());

        // Entry 1 exceeds remaining RAM budget and rolls over mid-entry to the single spill file.
        auto& out1 = writer.beginEntry("rollover.bin");
        out1.write(rolloverEntry.data(), 1000);
        out1.flush();
        out1.write(
            rolloverEntry.data() + 1000,
            static_cast<std::streamsize>(rolloverEntry.size() - 1000)
        );
        writer.endEntry();
        EXPECT_TRUE(writer.hasSpilled());
        EXPECT_EQ(countSpillFilesInTempDir(), spillCountBefore + 1U);

        // Empty (0-byte) entry AFTER spill rollover: must NOT read spill file to EOF
        // (regression check for zip_source_file_create len == 0 == ZIP_LENGTH_TO_END).
        writer.beginEntry("empty_after_spill.dat");
        writer.endEntry();

        // Write 150 additional entries plus another empty entry: all share the single spill file.
        for (int i = 0; i < numExtraEntries; ++i) {
            const std::string name = "entry_" + std::to_string(i) + ".bin";
            const auto& data = extraPayloads[static_cast<std::size_t>(i)];
            writer.beginEntry(name).write(data.data(), static_cast<std::streamsize>(data.size()));
            writer.endEntry();
        }
        writer.beginEntry("empty_tail.dat");
        writer.endEntry();

        EXPECT_EQ(countSpillFilesInTempDir(), spillCountBefore + 1U);

        writer.finish();
        EXPECT_FALSE(writer.hasSpilled());
        EXPECT_EQ(countSpillFilesInTempDir(), spillCountBefore);
    }

    // Verify every single entry (including empty entries after rollover) round-trips intact.
    Base::ZipArchiveReader reader(path);
    ASSERT_TRUE(reader.isValid());
    EXPECT_EQ(reader.entryCount(), static_cast<std::size_t>(4 + numExtraEntries));

    auto s0 = reader.openEntry("small.bin");
    ASSERT_NE(s0, nullptr);
    EXPECT_EQ(readAll(*s0), smallInRam);

    auto s1 = reader.openEntry("rollover.bin");
    ASSERT_NE(s1, nullptr);
    EXPECT_EQ(readAll(*s1), rolloverEntry);

    auto eMid = reader.openEntry("empty_after_spill.dat");
    ASSERT_NE(eMid, nullptr);
    EXPECT_EQ(readAll(*eMid), "");
    EXPECT_EQ(reader.getEntry("empty_after_spill.dat")->size, 0U);

    auto eTail = reader.openEntry("empty_tail.dat");
    ASSERT_NE(eTail, nullptr);
    EXPECT_EQ(readAll(*eTail), "");
    EXPECT_EQ(reader.getEntry("empty_tail.dat")->size, 0U);

    for (int i = 0; i < numExtraEntries; ++i) {
        const std::string name = "entry_" + std::to_string(i) + ".bin";
        auto s = reader.openEntry(name);
        ASSERT_NE(s, nullptr) << "missing " << name;
        EXPECT_EQ(readAll(*s), extraPayloads[static_cast<std::size_t>(i)]) << "mismatch on " << name;
    }
}

TEST(ZipArchiveTest, SpillFileCleanedUpOnExceptionAndDiscard)
{
    TempDirGuard dir;
    const std::string path = dir.file("aborted.zip");
    const std::size_t spillCountBefore = countSpillFilesInTempDir();

    // 1. Cleanup during stack unwinding when an exception is thrown
    try {
        Base::ZipArchiveWriter writer(path, 0U);  // 0-byte budget forces immediate spill
        const std::string payload = makePattern(8192, 7);
        writer.beginEntry("data.bin")
            .write(payload.data(), static_cast<std::streamsize>(payload.size()));
        writer.endEntry();
        ASSERT_TRUE(writer.hasSpilled());
        EXPECT_EQ(countSpillFilesInTempDir(), spillCountBefore + 1U);
        throw Base::RuntimeError("simulated failure mid-save");
    }
    catch (const Base::RuntimeError&) {
        // Expected
    }

    EXPECT_EQ(countSpillFilesInTempDir(), spillCountBefore);

    // 2. Explicit discard() cleanup
    {
        Base::ZipArchiveWriter writer(path, 0U);
        const std::string payload = makePattern(4096, 8);
        writer.beginEntry("data2.bin")
            .write(payload.data(), static_cast<std::streamsize>(payload.size()));
        writer.endEntry();
        ASSERT_TRUE(writer.hasSpilled());
        EXPECT_EQ(countSpillFilesInTempDir(), spillCountBefore + 1U);
        writer.discard();
        EXPECT_FALSE(writer.hasSpilled());
        EXPECT_EQ(countSpillFilesInTempDir(), spillCountBefore);
    }
}

TEST(ZipArchiveTest, DirectFileFromPathZeroRam)
{
    TempDirGuard dir;
    const std::string diskFile = dir.file("source_asset.bin");
    const std::string zipPath = dir.file("from_path.zip");
    const std::string payload = makePattern(65536, 123);

    {
        std::ofstream ofs(diskFile, std::ios::binary);
        ofs.write(payload.data(), static_cast<std::streamsize>(payload.size()));
    }

    {
        Base::ZipArchiveWriter writer(zipPath, 1024U);
        writer.addFileFromPath("assets/source_asset.bin", diskFile);
        EXPECT_FALSE(writer.hasSpilled());
        writer.finish();
    }

    Base::ZipArchiveReader reader(zipPath);
    ASSERT_TRUE(reader.isValid());
    auto s = reader.openEntry("assets/source_asset.bin");
    ASSERT_NE(s, nullptr);
    EXPECT_EQ(readAll(*s), payload);

    Base::ZipArchiveWriter writer2(dir.file("bad.zip"));
    EXPECT_THROW(writer2.addFileFromPath("missing", dir.file("does_not_exist.bin")), Base::FileException);
    writer2.discard();
}

TEST(ZipArchiveTest, RawCopyWithoutRecompressionAndLifetimeSafety)
{
    TempDirGuard dir;
    const std::string srcPath = dir.file("src.zip");
    const std::string dstPath = dir.file("dst.zip");

    std::string compressible;
    for (int i = 0; i < 2000; ++i) {
        compressible += "FreeCAD_repetitive_geometry_data_block_0123456789_"
            + std::to_string(i % 13) + "\n";
    }
    const std::string storedData = "Uncompressed stored entry payload";
    const std::string replacementData = "Replaced Document.xml content";

    {
        Base::ZipArchiveWriter srcWriter(srcPath);
        srcWriter.setCompressionLevel(0);  // ZIP_CM_STORE
        srcWriter.beginEntry("stored.txt") << storedData;
        srcWriter.endEntry();

        srcWriter.setCompressionLevel(9);  // ZIP_CM_DEFLATE level 9
        srcWriter.beginEntry("heavy.txt") << compressible;
        srcWriter.endEntry();

        srcWriter.setCompressionLevel(6);
        srcWriter.beginEntry("Document.xml") << "Original";
        srcWriter.finish();
    }

    {
        Base::ZipArchiveWriter dstWriter(dstPath);
        dstWriter.setCompressionLevel(1);  // Fast deflate for newly written entries

        {
            Base::ZipArchiveReader srcReader(srcPath);
            ASSERT_TRUE(srcReader.isValid());

            dstWriter.copyEntryFrom(srcReader, "stored.txt");
            dstWriter.copyEntryFrom(srcReader, "heavy.txt");
            dstWriter.beginEntry("Document.xml") << replacementData;
            dstWriter.endEntry();
            // Intentionally destroy srcReader BEFORE dstWriter.finish() to verify shared lifetime.
        }

        dstWriter.finish();
    }

    // Verify local headers match verbatim (same compression method, compressed size, and CRC).
    std::ifstream srcIfs(srcPath, std::ios::binary);
    std::ifstream dstIfs(dstPath, std::ios::binary);
    const std::string srcRaw = readAll(srcIfs);
    const std::string dstRaw = readAll(dstIfs);

    const auto srcStored = findLocalHeader(srcRaw, "stored.txt");
    const auto dstStored = findLocalHeader(dstRaw, "stored.txt");
    ASSERT_TRUE(srcStored.has_value());
    ASSERT_TRUE(dstStored.has_value());
    EXPECT_EQ(dstStored->method, 0U);  // ZIP_CM_STORE preserved despite dstWriter level 1
    EXPECT_EQ(dstStored->compSize, srcStored->compSize);
    EXPECT_EQ(dstStored->crc, srcStored->crc);

    const auto srcHeavy = findLocalHeader(srcRaw, "heavy.txt");
    const auto dstHeavy = findLocalHeader(dstRaw, "heavy.txt");
    ASSERT_TRUE(srcHeavy.has_value());
    ASSERT_TRUE(dstHeavy.has_value());
    EXPECT_EQ(dstHeavy->method, 8U);  // ZIP_CM_DEFLATE preserved
    EXPECT_EQ(dstHeavy->compSize, srcHeavy->compSize);
    EXPECT_EQ(dstHeavy->crc, srcHeavy->crc);

    Base::ZipArchiveReader dstReader(dstPath);
    ASSERT_TRUE(dstReader.isValid());
    EXPECT_EQ(dstReader.entryCount(), 3U);
    EXPECT_EQ(readAll(*dstReader.openEntry("stored.txt")), storedData);
    EXPECT_EQ(readAll(*dstReader.openEntry("heavy.txt")), compressible);
    EXPECT_EQ(readAll(*dstReader.openEntry("Document.xml")), replacementData);
}

TEST(ZipArchiveTest, EntryStreamSurvivesReaderDestructionAndConcurrentReads)
{
    TempDirGuard dir;
    const std::string path = dir.file("lifetime.zip");
    const std::string dataA = makePattern(40000, 11);
    const std::string dataB = makePattern(40000, 22);

    {
        Base::ZipArchiveWriter writer(path);
        writer.beginEntry("a.bin").write(dataA.data(), static_cast<std::streamsize>(dataA.size()));
        writer.beginEntry("b.bin").write(dataB.data(), static_cast<std::streamsize>(dataB.size()));
        writer.finish();
    }

    std::unique_ptr<std::istream> streamA;
    std::unique_ptr<std::istream> streamB;
    {
        Base::ZipArchiveReader reader(path);
        ASSERT_TRUE(reader.isValid());
        streamA = reader.openEntry("a.bin");
        streamB = reader.openEntry("b.bin");
    }

    ASSERT_NE(streamA, nullptr);
    ASSERT_NE(streamB, nullptr);

    std::string outA;
    std::string outB;
    char buf[1024];
    while (streamA->good() || streamB->good()) {
        if (streamA->good()) {
            streamA->read(buf, sizeof(buf));
            outA.append(buf, static_cast<std::size_t>(streamA->gcount()));
        }
        if (streamB->good()) {
            streamB->read(buf, sizeof(buf));
            outB.append(buf, static_cast<std::size_t>(streamB->gcount()));
        }
    }

    EXPECT_EQ(outA, dataA);
    EXPECT_EQ(outB, dataB);
}

TEST(ZipArchiveTest, DataDescriptorZipReadsCleanly)
{
    TempDirGuard dir;
    const std::string payload = "3MF model content using ZIP data descriptor (bit 3)";
    const std::string rawZip = buildDataDescriptorZip("3D/3dmodel.model", payload);
    const std::string path = dir.file("datadesc.3mf");

    {
        std::ofstream ofs(path, std::ios::binary);
        ofs.write(rawZip.data(), static_cast<std::streamsize>(rawZip.size()));
    }

    {
        Base::ZipArchiveReader reader(path);
        ASSERT_TRUE(reader.isValid());
        auto s = reader.openEntry("3D/3dmodel.model");
        ASSERT_NE(s, nullptr);
        EXPECT_EQ(readAll(*s), payload);
    }

    {
        std::istringstream iss(rawZip, std::ios::binary);
        Base::ZipArchiveReader reader(iss);
        ASSERT_TRUE(reader.isValid());
        auto s = reader.openEntry("3D/3dmodel.model");
        ASSERT_NE(s, nullptr);
        EXPECT_EQ(readAll(*s), payload);
    }
}

TEST(ZipArchiveTest, BaseZipWriterAndXmlReaderIntegration)
{
    XERCES_CPP_NAMESPACE::XMLPlatformUtils::Initialize();
    TempDirGuard dir;
    const std::string path = dir.file("integration.fcstd");

    struct DummyPersist final: public Base::Persistence
    {
        std::string payload;
        unsigned int getMemSize() const override
        {
            return static_cast<unsigned int>(payload.size());
        }
        void Save(Base::Writer& writer) const override
        {
            const std::string fn = writer.addFile("data.txt", this);
            writer.Stream() << "<Item value=\"1.25\" file=\"" << fn << "\"/>\n";
        }
        void Restore(Base::XMLReader& reader) override
        {
            reader.readElement("Item");
            EXPECT_DOUBLE_EQ(reader.getAttribute<double>("value"), 1.25);
            const char* fn = reader.getAttribute<const char*>("file");
            reader.addFile(fn, this);
        }
        void SaveDocFile(Base::Writer& writer) const override
        {
            writer.Stream() << payload;
        }
        void RestoreDocFile(Base::Reader& reader) override
        {
            payload = readAll(reader);
        }
    };

    DummyPersist saved;
    saved.payload = "auxiliary persistence payload";

    {
        Base::ZipWriter writer(path.c_str());
        writer.setComment("FreeCAD Document");
        writer.setLevel(6);
        writer.putNextEntry("Document.xml");
        writer.Stream() << "<?xml version='1.0' encoding='utf-8'?>\n<Document>\n";
        saved.Save(writer);
        writer.Stream() << "</Document>\n";
        writer.writeFiles();
        writer.finish();
    }

    DummyPersist loaded;
    Base::ZipReader reader(path);
    ASSERT_TRUE(reader.isValid());
    auto docStream = reader.openEntry("Document.xml");
    ASSERT_NE(docStream, nullptr);
    Base::XMLReader xmlReader(path.c_str(), *docStream);
    ASSERT_TRUE(xmlReader.isValid());
    loaded.Restore(xmlReader);
    xmlReader.readFiles(reader);

    EXPECT_EQ(loaded.payload, saved.payload);
}

// Regression test for #28565: archives repacked with Document.xml NOT at index 0 and
// embedded files in shuffled/reversed order relative to XMLReader::FileList must still
// restore every registered file cleanly.
TEST(ZipArchiveTest, OutOfOrderArchiveRestoresAllFiles)
{
    XERCES_CPP_NAMESPACE::XMLPlatformUtils::Initialize();
    TempDirGuard dir;
    const std::string path = dir.file("repacked_out_of_order.fcstd");

    struct ItemPersist final: public Base::Persistence
    {
        std::string payload;
        unsigned int getMemSize() const override
        {
            return static_cast<unsigned int>(payload.size());
        }
        void Save(Base::Writer&) const override
        {}
        void Restore(Base::XMLReader&) override
        {}
        void SaveDocFile(Base::Writer&) const override
        {}
        void RestoreDocFile(Base::Reader& reader) override
        {
            payload = readAll(reader);
        }
    };

    // Write entries in shuffled/reversed order with Document.xml NOT at index 0.
    {
        Base::ZipArchiveWriter writer(path);
        writer.beginEntry("third.dat") << "payload-3";
        writer.beginEntry("first.dat") << "payload-1";
        writer.beginEntry("Document.xml") << "<?xml version='1.0' encoding='utf-8'?>\n"
                                             "<Document>\n"
                                             "  <A file=\"first.dat\"/>\n"
                                             "  <B file=\"second.dat\"/>\n"
                                             "  <C file=\"third.dat\"/>\n"
                                             "</Document>\n";
        writer.beginEntry("second.dat") << "payload-2";
        writer.finish();
    }

    Base::ZipReader zipReader(path);
    ASSERT_TRUE(zipReader.isValid());
    ASSERT_NE(zipReader.entries().front().name, "Document.xml");

    auto docStream = zipReader.openEntry("Document.xml");
    ASSERT_NE(docStream, nullptr);
    Base::XMLReader xmlReader(path.c_str(), *docStream);
    ASSERT_TRUE(xmlReader.isValid());

    ItemPersist item1;
    ItemPersist item2;
    ItemPersist item3;
    xmlReader.readElement("A");
    xmlReader.addFile(xmlReader.getAttribute<const char*>("file"), &item1);
    xmlReader.readElement("B");
    xmlReader.addFile(xmlReader.getAttribute<const char*>("file"), &item2);
    xmlReader.readElement("C");
    xmlReader.addFile(xmlReader.getAttribute<const char*>("file"), &item3);

    xmlReader.readFiles(zipReader);

    EXPECT_EQ(item1.payload, "payload-1");
    EXPECT_EQ(item2.payload, "payload-2");
    EXPECT_EQ(item3.payload, "payload-3");
}

TEST(ZipArchiveTest, ErrorHandlingOnUnwritablePath)
{
    EXPECT_THROW(
        {
            Base::ZipArchiveWriter writer("/nonexistent_dir_fc_zip_test/out.zip");
            writer.beginEntry("a.txt") << "hello";
            writer.finish();
        },
        Base::FileException
    );
}

TEST(GZipOutputStreamTest, RoundTripEmptySmallAndLarge)
{
    // Empty stream
    {
        std::ostringstream oss(std::ios::binary);
        {
            Base::GZipOutputStream gzip(oss);
            ASSERT_TRUE(gzip.good());
            gzip.close();
            EXPECT_TRUE(gzip.good());
        }
        const std::string gz = oss.str();
        ASSERT_GE(gz.size(), 18U);
        EXPECT_EQ(static_cast<unsigned char>(gz[0]), 0x1FU);
        EXPECT_EQ(static_cast<unsigned char>(gz[1]), 0x8BU);
        EXPECT_EQ(gunzipBytes(gz), "");
    }

    // Small ASCII via RAII destructor (no explicit close)
    {
        const std::string text = "#VRML V2.0 utf8\nShape { geometry Box {} }\n";
        std::ostringstream oss(std::ios::binary);
        {
            Base::GZipOutputStream gzip(oss);
            gzip << text;
        }
        EXPECT_EQ(gunzipBytes(oss.str()), text);
    }

    // Large binary spanning multiple internal 16 KiB buffers
    {
        const std::string large = makePattern(120000, 77);
        std::ostringstream oss(std::ios::binary);
        {
            Base::GZipOutputStream gzip(oss, 6);
            gzip.write(large.data(), static_cast<std::streamsize>(large.size()));
            gzip.close();
            EXPECT_TRUE(gzip.good());
        }
        EXPECT_EQ(gunzipBytes(oss.str()), large);
    }

    // Failed underlying sink marks GZipOutputStream as bad
    {
        std::ostringstream oss;
        oss.setstate(std::ios::badbit);
        Base::GZipOutputStream gzip(oss);
        EXPECT_FALSE(static_cast<bool>(gzip));
    }
}

// NOLINTEND(cppcoreguidelines-*,readability-*)
