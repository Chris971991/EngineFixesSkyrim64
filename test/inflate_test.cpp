// Dovakarn: runs the plugin-record fast inflate (src/patches/dovakarn_inflate_core.h, the code the DLL uses) over every
// compressed record of the plugins given, and checks what the game relies on:
//  1. each record inflates to exactly the size its header declares; input after the stream's end is left unread, as
//     zlib leaves it (some plugins pad a record past its stream with zero bytes: The Great Town of Karthwasten.esp);
//  2. a too-small output buffer, damaged data, a started stream or a flush other than Z_NO_FLUSH leave the stream
//     untouched (the game's own inflate then gets it as if we were not there);
//  3. how fast: MB out per second over all records (compare with test/inflate_zlib.py, zlib on the same records).
// Usage: out\inflate.exe <plugin.esm> [<plugin.esp> ...]
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <vector>

#include "../src/patches/dovakarn_inflate_core.h"

#ifdef DOV_ZLIB_BENCH
// The game's own zlib version (1.2.7, inflate 1.2.7 Copyright 1995-2012 in SkyrimSE.exe), built from its source by
// inflate.cmd when ZLIB127 points at it: each record is inflated by both, alternately, so a busy machine slows both alike.
#    include <zlib.h>
static double zlibSeconds = 0;
static bool   ZlibOnce(const std::uint8_t* a_in, std::uint32_t a_inLen, std::uint8_t* a_out, std::uint32_t a_outLen, std::uint32_t* a_left)
{
    z_stream z{};
    if (inflateInit(&z) != Z_OK)
        return false;
    z.next_in = const_cast<Bytef*>(a_in); z.avail_in = a_inLen; z.next_out = a_out; z.avail_out = a_outLen;
    const auto t0 = std::chrono::steady_clock::now();
    const int  r = inflate(&z, Z_NO_FLUSH);
    zlibSeconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    inflateEnd(&z);
    *a_left = z.avail_in;
    return r == Z_STREAM_END && z.total_out == a_outLen;
}
#endif

using namespace Patches::DovakarnFastDecompress;

static int failures = 0;
#define CHECK(c, ...) do { if (!(c)) { std::printf("FAIL: " __VA_ARGS__); std::printf("\n"); ++failures; } } while (0)

int main(int argc, char** argv)
{
    auto* d = libdeflate_alloc_decompressor();
    std::size_t records = 0, inBytes = 0, outBytes = 0, padded = 0;
    double seconds = 0;
    std::uint32_t sum = 1;
    for (int a = 1; a < argc; ++a) {
        std::ifstream f(argv[a], std::ios::binary);
        std::vector<std::uint8_t> file((std::istreambuf_iterator<char>(f)), {});
        if (file.empty()) { std::printf("cannot read %s\n", argv[a]); return 2; }
        std::size_t p = 0, fileRecords = 0;
        std::vector<std::uint8_t> out;
        while (p + 24 <= file.size()) {
            const auto* h = file.data() + p;
            std::uint32_t size, flags;
            std::memcpy(&size, h + 4, 4);
            std::memcpy(&flags, h + 8, 4);
            if (std::memcmp(h, "GRUP", 4) == 0) { p += 24; continue; }  // a group's records follow its header
            const auto* data = h + 24;
            if ((flags & 0x40000) && size > 4) {
                std::uint32_t declared;
                std::memcpy(&declared, data, 4);
                out.assign(declared + 64, 0xAB);
                ZStream s{};
                s.nextIn = data + 4; s.availIn = size - 4; s.nextOut = out.data(); s.availOut = declared;
                const auto t0 = std::chrono::steady_clock::now();
                const bool ok = InflateWhole(d, &s, kZNoFlush);
                seconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                CHECK(ok, "%s record at %zu did not inflate", argv[a], p);
                CHECK(s.totalOut == declared && s.availOut == 0, "%s record at %zu: %u out, header says %u", argv[a], p, s.totalOut, declared);
                CHECK(s.nextIn + s.availIn == data + size && s.totalIn == size - 4 - s.availIn, "%s record at %zu: input counts do not add up", argv[a], p);
                if (s.availIn) {
                    ++padded;
                    std::printf("%s record at %zu: %u bytes after the stream's end left unread (as zlib does)\n", argv[a], p, s.availIn);
                }
                CHECK(out[declared] == 0xAB, "%s record at %zu: wrote past the declared size", argv[a], p);
                sum = libdeflate_adler32(sum, out.data(), declared);
#ifdef DOV_ZLIB_BENCH
                {
                    std::vector<std::uint8_t> z(declared);
                    std::uint32_t left = 0;
                    CHECK(ZlibOnce(data + 4, size - 4, z.data(), declared, &left) && std::memcmp(z.data(), out.data(), declared) == 0, "zlib 1.2.7 differs at %zu", p);
                    CHECK(left == s.availIn, "zlib 1.2.7 left %u input bytes at %zu, we left %u", left, p, s.availIn);
                }
#endif
                ++records; ++fileRecords; inBytes += size - 4; outBytes += declared;

                if (declared > 1) {  // 2. untouched on anything not finished
                    ZStream t{}, before{};
                    std::vector<std::uint8_t> scratch(declared);  // a refused stream may have written into its buffer
                    t.nextIn = data + 4; t.availIn = size - 4; t.nextOut = scratch.data(); t.availOut = declared - 1;
                    before = t;
                    CHECK(!InflateWhole(d, &t, kZNoFlush) && std::memcmp(&t, &before, sizeof t) == 0, "short output changed the stream");
                    t = before; t.availOut = declared; t.totalIn = 1; before = t;
                    CHECK(!InflateWhole(d, &t, kZNoFlush) && std::memcmp(&t, &before, sizeof t) == 0, "a started stream was taken");
                    t = before; t.totalIn = 0; before = t;
                    CHECK(!InflateWhole(d, &t, 4) && std::memcmp(&t, &before, sizeof t) == 0, "Z_FINISH was taken");
                    if (fileRecords % 97 == 1) {
                        std::vector<std::uint8_t> bad(data + 4, data + size);
                        bad[bad.size() / 2] ^= 0x5A;
                        std::vector<std::uint8_t> other(declared);
                        t = ZStream{}; t.nextIn = bad.data(); t.availIn = static_cast<std::uint32_t>(bad.size()); t.nextOut = other.data(); t.availOut = declared;
                        before = t;
                        // A flipped bit can land where deflate does not look (block padding, an unused code): zlib takes
                        // those too (Skyrim.esm CELL at 144634541, checked with zlib 1.3). Taken is only right with the
                        // record's own output, which the stream's adler32 guards.
                        if (InflateWhole(d, &t, kZNoFlush))
                            CHECK(std::memcmp(other.data(), out.data(), declared) == 0, "damaged data gave other output (record at %zu)", p);
                        else
                            CHECK(std::memcmp(&t, &before, sizeof t) == 0, "damaged data changed the stream (record at %zu)", p);
                    }
                }
            }
            p += 24 + size;
        }
        std::printf("%s: %zu compressed records\n", argv[a], fileRecords);
    }
    libdeflate_free_decompressor(d);
    std::printf("records %zu (%zu with bytes after the stream), in %.1f MB, out %.1f MB, inflate %.1f ms, %.0f MB/s out, adler32 of all output %08x\n", records,
        padded, inBytes / 1048576.0, outBytes / 1048576.0, seconds * 1000, outBytes / 1048576.0 / seconds, sum);
#ifdef DOV_ZLIB_BENCH
    std::printf("zlib %s on the same records: %.1f ms, %.0f MB/s out; libdeflate is %.2fx as fast\n", zlibVersion(), zlibSeconds * 1000,
        outBytes / 1048576.0 / zlibSeconds, zlibSeconds / seconds);
#endif
    std::printf(failures ? "FAILED: %d\n" : "PASS\n", failures);
    return failures ? 1 : 0;
}
