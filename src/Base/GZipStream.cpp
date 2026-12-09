// SPDX-License-Identifier: LGPL-2.1-or-later

#include "GZipStream.h"

#include <algorithm>
#include <array>
#include <streambuf>

#include <zlib.h>

using namespace Base;

namespace
{
constexpr std::size_t GZipBufferSize = 16U * 1024U;
constexpr int GZipWindowBits = 15 + 16;  // Standard deflate window + GZIP header/trailer
}  // namespace

class GZipOutputStream::StreamBuf final: public std::streambuf
{
public:
    StreamBuf(std::ostream& output, int compressionLevel)
        : sink(output)
    {
        if (!sink) {
            failed = true;
            return;
        }
        const int level = compressionLevel < 0
            ? Z_DEFAULT_COMPRESSION
            : std::min(compressionLevel, Z_BEST_COMPRESSION);
        if (deflateInit2(&zstream, level, Z_DEFLATED, GZipWindowBits, 8, Z_DEFAULT_STRATEGY)
            != Z_OK) {
            failed = true;
            return;
        }
        initialized = true;
        setp(inBuf.data(), inBuf.data() + inBuf.size());
    }

    ~StreamBuf() override
    {
        close();
    }

    StreamBuf(const StreamBuf&) = delete;
    StreamBuf& operator=(const StreamBuf&) = delete;

    bool isFailed() const
    {
        return failed;
    }

    bool close()
    {
        if (closed) {
            return !failed;
        }
        closed = true;
        if (!initialized) {
            return !failed;
        }

        bool ok = !failed && flushInput(Z_FINISH);
        const int endRc = deflateEnd(&zstream);
        initialized = false;
        if (endRc != Z_OK || (ok && !sink.flush())) {
            ok = false;
        }
        failed = !ok;
        return ok;
    }

protected:
    int_type overflow(int_type ch) override
    {
        if (failed || closed || !initialized || !flushInput(Z_NO_FLUSH)) {
            failed = true;
            return traits_type::eof();
        }
        if (!traits_type::eq_int_type(ch, traits_type::eof())) {
            *pptr() = traits_type::to_char_type(ch);
            pbump(1);
        }
        return traits_type::not_eof(ch);
    }

private:
    bool flushInput(int flushMode)
    {
        const auto pending = static_cast<uInt>(pptr() - pbase());
        setp(inBuf.data(), inBuf.data() + inBuf.size());

        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
        zstream.next_in = reinterpret_cast<Bytef*>(inBuf.data());
        zstream.avail_in = pending;

        int rc = Z_OK;
        do {
            zstream.next_out = outBuf.data();
            zstream.avail_out = static_cast<uInt>(outBuf.size());
            rc = deflate(&zstream, flushMode);
            if (rc == Z_STREAM_ERROR) {
                return false;
            }
            const std::size_t produced = outBuf.size() - static_cast<std::size_t>(zstream.avail_out);
            if (produced > 0) {
                // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
                sink.write(
                    reinterpret_cast<const char*>(outBuf.data()),
                    static_cast<std::streamsize>(produced)
                );
                if (!sink) {
                    return false;
                }
            }
        } while (zstream.avail_out == 0 || (flushMode == Z_FINISH && rc == Z_OK));

        return flushMode != Z_FINISH || rc == Z_STREAM_END;
    }

    std::ostream& sink;
    z_stream zstream {};
    bool initialized {false};
    bool closed {false};
    bool failed {false};
    std::array<char, GZipBufferSize> inBuf {};
    std::array<Bytef, GZipBufferSize> outBuf {};
};

GZipOutputStream::GZipOutputStream(std::ostream& sink, int compressionLevel)
    : std::ostream(nullptr)
    , streamBuf(std::make_unique<StreamBuf>(sink, compressionLevel))
{
    rdbuf(streamBuf.get());
    if (streamBuf->isFailed()) {
        setstate(std::ios::badbit);
    }
}

GZipOutputStream::~GZipOutputStream()
{
    close();
    rdbuf(nullptr);
}

void GZipOutputStream::close()
{
    if (streamBuf && !streamBuf->close()) {
        setstate(std::ios::badbit);
    }
}
