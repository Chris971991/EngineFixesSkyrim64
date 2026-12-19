#pragma once

// Dovakarn: the whole-buffer inflate used for compressed plugin records, kept free of game headers so
// test/inflate_test.cpp runs the same code against real plugins.
#include <cstddef>
#include <cstdint>

#include <libdeflate.h>

namespace Patches::DovakarnFastDecompress
{
    // zlib 1.2.7's z_stream on Win64 (uLong is 32-bit), 0x58 bytes: the size the game passes to inflateInit_
    struct ZStream
    {
        const std::uint8_t* nextIn;    // 00
        std::uint32_t       availIn;   // 08
        std::uint32_t       totalIn;   // 0C
        std::uint8_t*       nextOut;   // 10
        std::uint32_t       availOut;  // 18
        std::uint32_t       totalOut;  // 1C
        const char*         msg;       // 20
        void*               state;     // 28
        void*               zalloc;    // 30
        void*               zfree;     // 38
        void*               opaque;    // 40
        std::int32_t        dataType;  // 48
        std::uint32_t       adler;     // 4C
        std::uint32_t       reserved;  // 50
    };
    static_assert(sizeof(ZStream) == 0x58);
    static_assert(offsetof(ZStream, nextOut) == 0x10 && offsetof(ZStream, availOut) == 0x18 && offsetof(ZStream, totalOut) == 0x1C);

    inline constexpr int kZNoFlush = 0;
    inline constexpr int kZStreamEnd = 1;

    // Whole-buffer inflate of a fresh stream, as zlib's inflate(strm, Z_NO_FLUSH) returning Z_STREAM_END would leave it.
    // false (anything libdeflate does not finish: output too small, bad data, a stream already started) leaves the
    // stream exactly as it was, for the game's own inflate.
    inline bool InflateWhole(libdeflate_decompressor* a_d, ZStream* a_s, int a_flush)
    {
        if (!a_d || a_flush != kZNoFlush || a_s->totalIn != 0 || a_s->totalOut != 0 || !a_s->nextIn || !a_s->nextOut)
            return false;
        std::size_t inUsed = 0, outUsed = 0;
        if (libdeflate_zlib_decompress_ex(a_d, a_s->nextIn, a_s->availIn, a_s->nextOut, a_s->availOut, &inUsed, &outUsed) != LIBDEFLATE_SUCCESS)
            return false;
        a_s->nextIn += inUsed;
        a_s->availIn -= static_cast<std::uint32_t>(inUsed);
        a_s->totalIn += static_cast<std::uint32_t>(inUsed);
        a_s->nextOut += outUsed;
        a_s->availOut -= static_cast<std::uint32_t>(outUsed);
        a_s->totalOut += static_cast<std::uint32_t>(outUsed);
        return true;
    }
}
