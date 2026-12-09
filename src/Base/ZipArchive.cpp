// SPDX-License-Identifier: LGPL-2.1-or-later

#include "ZipArchive.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <limits>
#include <mutex>
#include <streambuf>
#include <utility>
#include <vector>

#ifndef _WIN32
# include <unistd.h>
#endif

#include <zip.h>

#include "Exception.h"
#include "FileInfo.h"
#include "Stream.h"

using namespace Base;

namespace
{

constexpr std::size_t EntryReadBufferSize = 16U * 1024U;
constexpr std::size_t EntryWriteBufferSize = 8U * 1024U;

struct ZipError
{
    zip_error_t err {};

    ZipError()
    {
        zip_error_init(&err);
    }

    ~ZipError()
    {
        zip_error_fini(&err);
    }

    ZipError(const ZipError&) = delete;
    ZipError& operator=(const ZipError&) = delete;

    std::string format(const std::string& prefix)
    {
        const char* msg = zip_error_strerror(&err);
        return (msg && *msg) ? (prefix + ": " + msg) : prefix;
    }
};

zip_source_t* createFileZipSource(
    const std::string& filePath,
    zip_uint64_t start,
    zip_int64_t len,
    zip_error_t* error
)
{
#ifdef _WIN32
    std::wstring widePath = FileInfo(filePath).toStdWString();
    return zip_source_win32w_create(widePath.c_str(), start, len, error);
#else
    return zip_source_file_create(filePath.c_str(), start, len, error);
#endif
}

std::string createTempSpillPath()
{
#ifdef _WIN32
    return FileInfo::getTempFileName("fc_zip_spill_");
#else
    std::string tmpl = FileInfo::getTempPath();
    if (!tmpl.empty() && tmpl.back() != '/') {
        tmpl.push_back('/');
    }
    tmpl += "fc_zip_spill_XXXXXX";
    std::vector<char> mutablePath(tmpl.begin(), tmpl.end());
    mutablePath.push_back('\0');
    const int fd = mkstemp(mutablePath.data());
    if (fd < 0) {
        throw FileException("Failed to create temporary ZIP spill file", tmpl);
    }
    close(fd);
    return std::string(mutablePath.data());
#endif
}

ZipEntryInfo makeEntryInfo(const zip_stat_t& st)
{
    ZipEntryInfo info;
    if ((st.valid & ZIP_STAT_NAME) != 0 && st.name != nullptr) {
        info.name = st.name;
    }
    if ((st.valid & ZIP_STAT_INDEX) != 0) {
        info.index = st.index;
    }
    if ((st.valid & ZIP_STAT_SIZE) != 0) {
        info.size = st.size;
    }
    info.isDirectory = !info.name.empty() && info.name.back() == '/';
    return info;
}

// ---------------------------------------------------------------------------
// Seekable std::istream source for ZipArchiveReader
// ---------------------------------------------------------------------------

struct IStreamSourceCtx
{
    std::istream* stream {nullptr};
    std::streamoff baseOffset {0};
    zip_uint64_t totalSize {0};
    zip_uint64_t pos {0};
    ZipError error;
    std::mutex mutex;

    IStreamSourceCtx(std::istream& is, std::streamoff base, zip_uint64_t size)
        : stream(&is)
        , baseOffset(base)
        , totalSize(size)
    {}
};

zip_int64_t istreamSourceCallback(
    void* userdata,
    void* data,
    zip_uint64_t len,
    zip_source_cmd_t cmd
)
{
    auto* ctx = static_cast<IStreamSourceCtx*>(userdata);
    try {
        switch (cmd) {
            case ZIP_SOURCE_OPEN: {
                std::lock_guard<std::mutex> lock(ctx->mutex);
                ctx->pos = 0;
                return 0;
            }
            case ZIP_SOURCE_READ: {
                std::lock_guard<std::mutex> lock(ctx->mutex);
                if (ctx->pos >= ctx->totalSize) {
                    return 0;
                }
                const zip_uint64_t toRead = std::min<zip_uint64_t>(len, ctx->totalSize - ctx->pos);
                if (toRead == 0) {
                    return 0;
                }
                ctx->stream->clear();
                ctx->stream->seekg(
                    ctx->baseOffset + static_cast<std::streamoff>(ctx->pos),
                    std::ios::beg
                );
                if (!ctx->stream->good()) {
                    zip_error_set(&ctx->error.err, ZIP_ER_SEEK, errno);
                    return -1;
                }
                const auto maxChunk = static_cast<zip_uint64_t>(
                    std::numeric_limits<std::streamsize>::max()
                );
                ctx->stream->read(
                    static_cast<char*>(data),
                    static_cast<std::streamsize>(std::min(toRead, maxChunk))
                );
                const std::streamsize got = ctx->stream->gcount();
                if (got < 0 || (got == 0 && ctx->stream->bad())) {
                    zip_error_set(&ctx->error.err, ZIP_ER_READ, errno);
                    return -1;
                }
                ctx->pos += static_cast<zip_uint64_t>(got);
                return static_cast<zip_int64_t>(got);
            }
            case ZIP_SOURCE_CLOSE:
                return 0;
            case ZIP_SOURCE_STAT: {
                if (len < sizeof(zip_stat_t)) {
                    zip_error_set(&ctx->error.err, ZIP_ER_INVAL, 0);
                    return -1;
                }
                auto* st = static_cast<zip_stat_t*>(data);
                zip_stat_init(st);
                st->valid = ZIP_STAT_SIZE;
                st->size = ctx->totalSize;
                return static_cast<zip_int64_t>(sizeof(zip_stat_t));
            }
            case ZIP_SOURCE_SEEK: {
                std::lock_guard<std::mutex> lock(ctx->mutex);
                const zip_int64_t newPos = zip_source_seek_compute_offset(
                    ctx->pos,
                    ctx->totalSize,
                    data,
                    len,
                    &ctx->error.err
                );
                if (newPos < 0) {
                    return -1;
                }
                ctx->pos = static_cast<zip_uint64_t>(newPos);
                return 0;
            }
            case ZIP_SOURCE_TELL: {
                std::lock_guard<std::mutex> lock(ctx->mutex);
                return static_cast<zip_int64_t>(ctx->pos);
            }
            case ZIP_SOURCE_ERROR:
                return zip_error_to_data(&ctx->error.err, data, len);
            case ZIP_SOURCE_SUPPORTS:
                return ZIP_SOURCE_SUPPORTS_SEEKABLE;
            case ZIP_SOURCE_FREE:
                delete ctx;
                return 0;
            default:
                zip_error_set(&ctx->error.err, ZIP_ER_OPNOTSUPP, 0);
                return -1;
        }
    }
    catch (...) {
        zip_error_set(&ctx->error.err, ZIP_ER_INTERNAL, 0);
        return -1;
    }
}

}  // namespace

// ===========================================================================
// ZipArchiveReader
// ===========================================================================

struct ZipArchiveReader::ArchiveState
{
    class EntryStreamBuf final: public std::streambuf
    {
    public:
        EntryStreamBuf(std::shared_ptr<ArchiveState> archiveState, zip_file_t* zipFile)
            : archive(std::move(archiveState))
            , file(zipFile)
        {
            setg(buffer.data(), buffer.data(), buffer.data());
        }

        ~EntryStreamBuf() override
        {
            if (file) {
                zip_fclose(file);
                file = nullptr;
            }
        }

        EntryStreamBuf(const EntryStreamBuf&) = delete;
        EntryStreamBuf& operator=(const EntryStreamBuf&) = delete;

    protected:
        int_type underflow() override
        {
            if (gptr() < egptr()) {
                return traits_type::to_int_type(*gptr());
            }
            if (!file) {
                return traits_type::eof();
            }
            const zip_int64_t n = zip_fread(file, buffer.data(), buffer.size());
            if (n < 0) {
                throw FileException(
                    std::string("Failed to read ZIP entry: ") + zip_file_strerror(file)
                );
            }
            if (n == 0) {
                return traits_type::eof();
            }
            setg(buffer.data(), buffer.data(), buffer.data() + n);
            return traits_type::to_int_type(*gptr());
        }

    private:
        // ArchiveState is declared before file so file is always closed before archive is released.
        std::shared_ptr<ArchiveState> archive;
        zip_file_t* file {nullptr};
        std::array<char, EntryReadBufferSize> buffer {};
    };

    class EntryStream final: public std::istream
    {
    public:
        EntryStream(std::shared_ptr<ArchiveState> archiveState, zip_file_t* zipFile)
            : std::istream(nullptr)
            , streamBuf(std::make_unique<EntryStreamBuf>(std::move(archiveState), zipFile))
        {
            rdbuf(streamBuf.get());
        }

        ~EntryStream() override
        {
            rdbuf(nullptr);
        }

        EntryStream(const EntryStream&) = delete;
        EntryStream& operator=(const EntryStream&) = delete;

    private:
        std::unique_ptr<EntryStreamBuf> streamBuf;
    };

    zip_t* handle {nullptr};

    explicit ArchiveState(zip_t* h)
        : handle(h)
    {}

    ~ArchiveState()
    {
        if (handle) {
            zip_discard(handle);
            handle = nullptr;
        }
    }

    ArchiveState(const ArchiveState&) = delete;
    ArchiveState& operator=(const ArchiveState&) = delete;
};

ZipArchiveReader::ZipArchiveReader() = default;

ZipArchiveReader::ZipArchiveReader(const std::string& filePath)
{
    if (filePath.empty()) {
        return;
    }
    ZipError err;
    zip_source_t* src = createFileZipSource(filePath, 0, ZIP_LENGTH_TO_END, &err.err);
    if (!src) {
        return;
    }
    if (zip_t* handle = zip_open_from_source(src, ZIP_RDONLY, &err.err)) {
        archive = std::make_shared<ArchiveState>(handle);
    }
    else {
        zip_source_free(src);
    }
}

ZipArchiveReader::ZipArchiveReader(std::istream& stream)
{
    stream.clear();
    const std::streampos startPos = stream.tellg();
    if (startPos == std::streampos(-1)) {
        return;
    }
    stream.seekg(0, std::ios::end);
    const std::streampos endPos = stream.tellg();
    if (endPos == std::streampos(-1) || endPos < startPos) {
        return;
    }
    stream.seekg(startPos, std::ios::beg);

    ZipError err;
    auto* ctx = new IStreamSourceCtx(
        stream,
        static_cast<std::streamoff>(startPos),
        static_cast<zip_uint64_t>(endPos - startPos)
    );
    zip_source_t* src = zip_source_function_create(istreamSourceCallback, ctx, &err.err);
    if (!src) {
        delete ctx;
        return;
    }
    if (zip_t* handle = zip_open_from_source(src, ZIP_RDONLY, &err.err)) {
        archive = std::make_shared<ArchiveState>(handle);
    }
    else {
        zip_source_free(src);
    }
}

ZipArchiveReader::~ZipArchiveReader() = default;
ZipArchiveReader::ZipArchiveReader(ZipArchiveReader&&) noexcept = default;
ZipArchiveReader& ZipArchiveReader::operator=(ZipArchiveReader&&) noexcept = default;

bool ZipArchiveReader::isValid() const
{
    return archive != nullptr && archive->handle != nullptr;
}

std::size_t ZipArchiveReader::entryCount() const
{
    if (!isValid()) {
        return 0;
    }
    const zip_int64_t count = zip_get_num_entries(archive->handle, 0);
    return count > 0 ? static_cast<std::size_t>(count) : 0;
}

std::vector<ZipEntryInfo> ZipArchiveReader::entries() const
{
    std::vector<ZipEntryInfo> result;
    const std::size_t count = entryCount();
    result.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        if (auto info = getEntry(static_cast<std::uint64_t>(i))) {
            result.push_back(std::move(*info));
        }
    }
    return result;
}

std::optional<ZipEntryInfo> ZipArchiveReader::getEntry(std::uint64_t index) const
{
    if (!isValid()) {
        return std::nullopt;
    }
    zip_stat_t st {};
    zip_stat_init(&st);
    if (zip_stat_index(archive->handle, index, 0, &st) != 0) {
        return std::nullopt;
    }
    return makeEntryInfo(st);
}

std::optional<ZipEntryInfo> ZipArchiveReader::getEntry(const std::string& name) const
{
    if (!isValid()) {
        return std::nullopt;
    }
    const zip_int64_t idx = zip_name_locate(archive->handle, name.c_str(), 0);
    return idx >= 0 ? getEntry(static_cast<std::uint64_t>(idx)) : std::nullopt;
}

std::unique_ptr<std::istream> ZipArchiveReader::openEntry(std::uint64_t index) const
{
    if (!isValid()) {
        return nullptr;
    }
    zip_file_t* file = zip_fopen_index(archive->handle, index, 0);
    return file ? std::make_unique<ArchiveState::EntryStream>(archive, file) : nullptr;
}

std::unique_ptr<std::istream> ZipArchiveReader::openEntry(const std::string& name) const
{
    if (!isValid()) {
        return nullptr;
    }
    const zip_int64_t idx = zip_name_locate(archive->handle, name.c_str(), 0);
    return idx >= 0 ? openEntry(static_cast<std::uint64_t>(idx)) : nullptr;
}

void ZipArchiveReader::close()
{
    archive.reset();
}

// ===========================================================================
// ZipArchiveWriter (Option 2: Bounded-RAM + Single Spill File Staging)
// ===========================================================================

struct ZipArchiveWriter::Impl
{
    class EntryStreamBuf final: public std::streambuf
    {
    public:
        explicit EntryStreamBuf(Impl& parent)
            : owner(parent)
        {
            resetBuffer();
        }

        void resetBuffer()
        {
            setp(putBuf.data(), putBuf.data() + putBuf.size());
        }

        bool flushPutBuffer()
        {
            const auto pending = static_cast<std::size_t>(pptr() - pbase());
            if (pending == 0) {
                return true;
            }
            const bool ok = owner.appendActiveEntryData(pbase(), pending);
            resetBuffer();
            return ok;
        }

    protected:
        int_type overflow(int_type ch) override
        {
            if (!flushPutBuffer()) {
                return traits_type::eof();
            }
            if (!traits_type::eq_int_type(ch, traits_type::eof())) {
                *pptr() = traits_type::to_char_type(ch);
                pbump(1);
            }
            return traits_type::not_eof(ch);
        }

        int sync() override
        {
            return flushPutBuffer() ? 0 : -1;
        }

    private:
        Impl& owner;
        std::array<char, EntryWriteBufferSize> putBuf {};
    };

    zip_t* archive {nullptr};
    std::string targetPath;
    std::ostream* outputStream {nullptr};
    zip_source_t* outputBufferSource {nullptr};

    int compressionLevel {-1};
    std::size_t ramBudget {DefaultRamBudgetBytes};
    std::size_t ramUsed {0};
    bool finished {false};

    // Active streamed entry state
    bool entryActive {false};
    std::string activeEntryName;
    bool activeInSpill {false};
    bool activeWriteFailed {false};
    std::vector<char> activeRamBuffer;
    std::uint64_t activeSpillOffset {0};
    std::uint64_t activeSpillLength {0};

    // Single lazily-created temporary spill file
    std::string spillPath;
    Base::ofstream spillStream;
    std::uint64_t spillOffset {0};

    std::vector<std::shared_ptr<ZipArchiveReader::ArchiveState>> retainedReaders;

    EntryStreamBuf entryBuf;
    std::ostream entryStream;

    explicit Impl(std::size_t budget)
        : ramBudget(budget)
        , entryBuf(*this)
        , entryStream(&entryBuf)
    {}

    ~Impl()
    {
        entryStream.rdbuf(nullptr);
    }

    void openArchiveFromSource(zip_source_t* src)
    {
        ZipError err;
        archive = zip_open_from_source(src, ZIP_CREATE | ZIP_TRUNCATE, &err.err);
        if (!archive) {
            zip_source_free(src);
            throw FileException(err.format("Failed to create ZIP archive"), targetPath);
        }
        zip_set_archive_flag(archive, ZIP_AFL_CREATE_OR_KEEP_FILE_FOR_EMPTY_ARCHIVE, 1);
    }

    void ensureWritable() const
    {
        if (finished || !archive) {
            throw FileException("ZIP archive writer is already closed", targetPath);
        }
    }

    void ensureSpillFile()
    {
        if (spillStream.is_open()) {
            return;
        }
        spillPath = createTempSpillPath();
        spillStream.open(FileInfo(spillPath), std::ios::out | std::ios::binary | std::ios::trunc);
        if (!spillStream.is_open()) {
            FileInfo(spillPath).deleteFile();
            spillPath.clear();
            throw FileException("Failed to open temporary ZIP spill file", targetPath);
        }
        spillOffset = 0;
    }

    void applyCompression(zip_uint64_t index) const
    {
        if (compressionLevel == 0) {
            zip_set_file_compression(archive, index, ZIP_CM_STORE, 0);
        }
        else if (compressionLevel > 0) {
            const auto clamped = static_cast<zip_uint32_t>(std::min(compressionLevel, 9));
            zip_set_file_compression(archive, index, ZIP_CM_DEFLATE, clamped);
        }
        else {
            zip_set_file_compression(archive, index, ZIP_CM_DEFLATE, 0);
        }
    }

    bool writeToSpill(const char* data, std::size_t len)
    {
        if (len == 0) {
            return true;
        }
        spillStream.write(data, static_cast<std::streamsize>(len));
        if (!spillStream) {
            return false;
        }
        spillOffset += static_cast<std::uint64_t>(len);
        activeSpillLength += static_cast<std::uint64_t>(len);
        return true;
    }

    bool appendActiveEntryData(const char* data, std::size_t len)
    {
        if (!entryActive || finished || !archive || activeWriteFailed) {
            return false;
        }
        if (len == 0) {
            return true;
        }

        if (!activeInSpill) {
            const std::size_t cur = activeRamBuffer.size();
            const bool exceedsBudget = (ramUsed >= ramBudget) || (cur > ramBudget - ramUsed)
                || (len > (ramBudget - ramUsed) - cur);
            if (!exceedsBudget) {
                activeRamBuffer.insert(activeRamBuffer.end(), data, data + len);
                return true;
            }

            // Roll over this entry from RAM into the single shared temporary spill file.
            try {
                ensureSpillFile();
            }
            catch (...) {
                activeWriteFailed = true;
                return false;
            }

            activeSpillOffset = spillOffset;
            activeSpillLength = 0;
            if (!writeToSpill(activeRamBuffer.data(), activeRamBuffer.size())) {
                activeWriteFailed = true;
                return false;
            }
            std::vector<char>().swap(activeRamBuffer);  // Release staged RAM immediately.
            activeInSpill = true;
        }

        if (!writeToSpill(data, len)) {
            activeWriteFailed = true;
            return false;
        }
        return true;
    }

    void addSourceEntry(const std::string& entryName, zip_source_t* src, bool compress)
    {
        const zip_int64_t idx = zip_file_add(
            archive,
            entryName.c_str(),
            src,
            ZIP_FL_ENC_UTF_8 | ZIP_FL_OVERWRITE
        );
        if (idx < 0) {
            std::string msg = std::string("Failed to add ZIP entry: ") + zip_strerror(archive);
            zip_source_free(src);
            throw FileException(msg, targetPath);
        }
        if (compress) {
            applyCompression(static_cast<zip_uint64_t>(idx));
        }
    }

    void finalizeActiveEntry()
    {
        if (!entryActive) {
            return;
        }

        const bool flushed = entryBuf.flushPutBuffer();
        entryActive = false;

        if (!flushed || activeWriteFailed) {
            activeRamBuffer.clear();
            activeEntryName.clear();
            activeInSpill = false;
            activeWriteFailed = false;
            throw FileException("Failed to stage ZIP entry data", targetPath);
        }

        ZipError err;
        zip_source_t* src = nullptr;

        if (!activeInSpill) {
            const std::size_t n = activeRamBuffer.size();
            if (n == 0) {
                src = zip_source_buffer_create(nullptr, 0, 0, &err.err);
            }
            else {
                void* copy = std::malloc(n);
                if (!copy) {
                    throw FileException("Out of memory staging ZIP entry", targetPath);
                }
                std::memcpy(copy, activeRamBuffer.data(), n);
                src = zip_source_buffer_create(copy, n, /*freep=*/1, &err.err);
                if (!src) {
                    std::free(copy);
                }
            }
            activeRamBuffer.clear();
            if (!src) {
                throw FileException(err.format("Failed to create memory ZIP source"), targetPath);
            }
            ramUsed += n;
        }
        else if (activeSpillLength == 0) {
            // zip_source_file_create treats len == 0 as ZIP_LENGTH_TO_END (read to EOF).
            src = zip_source_buffer_create(nullptr, 0, 0, &err.err);
            if (!src) {
                throw FileException(err.format("Failed to create empty ZIP source"), targetPath);
            }
        }
        else {
            spillStream.flush();
            if (!spillStream) {
                throw FileException("Failed to flush temporary ZIP spill file", targetPath);
            }
            src = createFileZipSource(
                spillPath,
                activeSpillOffset,
                static_cast<zip_int64_t>(activeSpillLength),
                &err.err
            );
            if (!src) {
                throw FileException(err.format("Failed to create spill ZIP source"), targetPath);
            }
        }

        const std::string name = std::move(activeEntryName);
        activeEntryName.clear();
        activeInSpill = false;
        activeSpillOffset = 0;
        activeSpillLength = 0;
        addSourceEntry(name, src, /*compress=*/true);
    }

    void cleanupResources() noexcept
    {
        activeRamBuffer.clear();
        activeEntryName.clear();
        entryActive = false;
        activeInSpill = false;
        retainedReaders.clear();

        if (spillStream.is_open()) {
            spillStream.close();
        }
        if (!spillPath.empty()) {
            FileInfo(spillPath).deleteFile();
            spillPath.clear();
        }
        if (outputBufferSource) {
            zip_source_free(outputBufferSource);
            outputBufferSource = nullptr;
        }
    }
};

ZipArchiveWriter::ZipArchiveWriter(const std::string& filePath, std::size_t ramBudgetBytes)
    : d(std::make_unique<Impl>(ramBudgetBytes))
{
    if (filePath.empty()) {
        throw FileException("Empty ZIP output file path");
    }
    d->targetPath = filePath;

    ZipError err;
    zip_source_t* src = createFileZipSource(filePath, 0, ZIP_LENGTH_TO_END, &err.err);
    if (!src) {
        throw FileException(err.format("Failed to create file ZIP source"), filePath);
    }
    d->openArchiveFromSource(src);
}

ZipArchiveWriter::ZipArchiveWriter(std::ostream& outputStream, std::size_t ramBudgetBytes)
    : d(std::make_unique<Impl>(ramBudgetBytes))
{
    ZipError err;
    zip_source_t* bufSrc = zip_source_buffer_create(nullptr, 0, 0, &err.err);
    if (!bufSrc) {
        throw FileException(err.format("Failed to create buffer ZIP sink"));
    }
    zip_source_keep(bufSrc);
    d->outputStream = &outputStream;
    d->outputBufferSource = bufSrc;
    try {
        d->openArchiveFromSource(bufSrc);
    }
    catch (...) {
        zip_source_free(bufSrc);
        d->outputBufferSource = nullptr;
        throw;
    }
}

ZipArchiveWriter::~ZipArchiveWriter()
{
    if (!d || d->finished) {
        return;
    }
    if (std::uncaught_exceptions() > 0) {
        discard();
        return;
    }
    try {
        finish();
    }
    catch (...) {
        discard();
    }
}

void ZipArchiveWriter::setComment(const std::string& comment)
{
    d->ensureWritable();
    const auto len = static_cast<zip_uint16_t>(
        std::min<std::size_t>(comment.size(), std::numeric_limits<zip_uint16_t>::max())
    );
    if (zip_set_archive_comment(d->archive, comment.data(), len) != 0) {
        throw FileException(
            std::string("Failed to set ZIP comment: ") + zip_strerror(d->archive),
            d->targetPath
        );
    }
}

void ZipArchiveWriter::setCompressionLevel(int level)
{
    d->compressionLevel = level;
}

std::ostream& ZipArchiveWriter::beginEntry(const std::string& entryName)
{
    d->ensureWritable();
    d->finalizeActiveEntry();

    d->activeEntryName = entryName;
    d->activeRamBuffer.clear();
    d->activeInSpill = false;
    d->activeWriteFailed = false;
    d->activeSpillOffset = 0;
    d->activeSpillLength = 0;
    d->entryActive = true;
    d->entryBuf.resetBuffer();
    d->entryStream.clear();

    return d->entryStream;
}

void ZipArchiveWriter::endEntry()
{
    if (!d->finished) {
        d->finalizeActiveEntry();
    }
}

std::ostream& ZipArchiveWriter::stream()
{
    return d->entryStream;
}

const std::ostream& ZipArchiveWriter::stream() const
{
    return d->entryStream;
}

void ZipArchiveWriter::addFileFromPath(const std::string& entryName, const std::string& filePath)
{
    d->ensureWritable();
    d->finalizeActiveEntry();

    FileInfo fi(filePath);
    if (!fi.exists() || !fi.isFile() || !fi.isReadable()) {
        throw FileException("Cannot read source file for ZIP entry", filePath);
    }

    ZipError err;
    zip_source_t* src = createFileZipSource(filePath, 0, ZIP_LENGTH_TO_END, &err.err);
    if (!src) {
        throw FileException(err.format("Failed to create file source for ZIP entry"), filePath);
    }

    d->addSourceEntry(entryName, src, /*compress=*/true);
}

void ZipArchiveWriter::copyEntryFrom(
    const ZipArchiveReader& sourceReader,
    const std::string& sourceEntryName,
    const std::string& destEntryName
)
{
    d->ensureWritable();
    d->finalizeActiveEntry();

    const auto info = sourceReader.getEntry(sourceEntryName);
    if (!info) {
        throw FileException("Entry not found in source ZIP archive: " + sourceEntryName);
    }
    const std::string& targetName = destEntryName.empty() ? info->name : destEntryName;

    ZipError err;
    // ZIP_FL_COMPRESSED with start = 0, len = -1 raw-copies compressed bytes without recompressing.
    zip_source_t* src = zip_source_zip_file_create(
        sourceReader.archive->handle,
        info->index,
        ZIP_FL_COMPRESSED,
        0,
        -1,
        nullptr,
        &err.err
    );
    if (!src) {
        throw FileException(err.format("Failed to create raw-copy ZIP source"), d->targetPath);
    }

    d->addSourceEntry(targetName, src, /*compress=*/false);

    if (d->retainedReaders.empty() || d->retainedReaders.back() != sourceReader.archive) {
        d->retainedReaders.push_back(sourceReader.archive);
    }
}

void ZipArchiveWriter::finish()
{
    if (d->finished) {
        return;
    }

    try {
        d->finalizeActiveEntry();
    }
    catch (...) {
        discard();
        throw;
    }

    // Flush and close the spill file before zip_close() reads ranged slices from it.
    if (d->spillStream.is_open()) {
        d->spillStream.flush();
        const bool ok = d->spillStream.good();
        d->spillStream.close();
        if (!ok) {
            discard();
            throw FileException("Failed to flush temporary ZIP spill file", d->targetPath);
        }
    }

    if (d->archive) {
        if (zip_close(d->archive) != 0) {
            std::string msg = std::string("Failed to finalize ZIP archive: ")
                + zip_strerror(d->archive);
            zip_discard(d->archive);
            d->archive = nullptr;
            d->finished = true;
            d->cleanupResources();
            throw FileException(msg, d->targetPath);
        }
        d->archive = nullptr;
    }

    if (d->outputStream && d->outputBufferSource) {
        bool streamOk = (zip_source_open(d->outputBufferSource) == 0);
        if (streamOk) {
            std::array<char, EntryReadBufferSize> buf {};
            for (;;) {
                const zip_int64_t n = zip_source_read(
                    d->outputBufferSource,
                    buf.data(),
                    buf.size()
                );
                if (n <= 0) {
                    streamOk = (n == 0);
                    break;
                }
                d->outputStream->write(buf.data(), static_cast<std::streamsize>(n));
                if (!(*d->outputStream)) {
                    streamOk = false;
                    break;
                }
            }
            zip_source_close(d->outputBufferSource);
            d->outputStream->flush();
            streamOk = streamOk && static_cast<bool>(*d->outputStream);
        }
        d->finished = true;
        d->cleanupResources();
        if (!streamOk) {
            throw FileException("Failed to write ZIP archive to output stream", d->targetPath);
        }
        return;
    }

    d->finished = true;
    d->cleanupResources();
}

void ZipArchiveWriter::discard() noexcept
{
    if (!d || d->finished) {
        return;
    }
    if (d->archive) {
        zip_discard(d->archive);
        d->archive = nullptr;
    }
    d->finished = true;
    d->cleanupResources();
}

bool ZipArchiveWriter::hasSpilled() const
{
    return !d->spillPath.empty();
}
