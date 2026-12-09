// SPDX-License-Identifier: LGPL-2.1-or-later

#pragma once

#include <memory>
#include <ostream>

#include <FCGlobal.h>

namespace Base
{

/** Streaming RFC 1952 GZIP output stream backed directly by zlib. */
class BaseExport GZipOutputStream final: public std::ostream
{
public:
    explicit GZipOutputStream(std::ostream& sink, int compressionLevel = -1);
    ~GZipOutputStream() override;

    GZipOutputStream(const GZipOutputStream&) = delete;
    GZipOutputStream& operator=(const GZipOutputStream&) = delete;
    GZipOutputStream(GZipOutputStream&&) = delete;
    GZipOutputStream& operator=(GZipOutputStream&&) = delete;

    void close();

private:
    class StreamBuf;
    std::unique_ptr<StreamBuf> streamBuf;
};

}  // namespace Base
