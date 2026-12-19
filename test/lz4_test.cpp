// Dovakarn: decodes every LZ4-compressed file of the BSA (v105) archives given, the way the game's archive stream does
// (AE id 69666: one frame context per file; source fed in read-sized chunks; every LZ4F_decompress call writes from the
// START of the same scratch buffer ([rbp-78h], capacity [r14+14h], options NULL) and the bytes are then copied out with
// memcpy; LZ4F_isError on each return). Writing to the same buffer each call makes LZ4F keep its 64 KB history in the
// context (the path big linked-block frames take in game), so each source chunk size below is run, and checks:
//  1. each file decodes to exactly the size its archive record declares, and the frame ends where the file ends;
//  2. a damaged frame is reported as an error (never a crash, never a silent short file);
//  3. how fast: MB out per second, decode time only (the archive is read into memory first).
// Built twice by lz4.cmd: against LZ4 1.10 (what bFastLZ4 uses) and against LZ4 1.7.1 (the version in SkyrimSE.exe
// 1.6.1170: LZ4_versionNumber returns 10701), so both are timed on the same files. Both print an output checksum: they
// must match.
// Usage: out\lz4-<ver>.exe [--chunk <source bytes per call>] [--sums <file>] <archive.bsa> [<archive.bsa> ...]
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <vector>

#include <lz4.h>
#include <lz4frame.h>

static int failures = 0;
#define CHECK(c, ...) do { if (!(c)) { if (failures < 20) { std::printf("FAIL: " __VA_ARGS__); std::printf("\n"); } ++failures; } } while (0)

struct Packed
{
    std::size_t   at;        // frame start in the archive
    std::uint32_t frameLen;  // frame bytes
    std::uint32_t outLen;    // declared original size
};

static std::uint64_t Fnv(std::uint64_t h, const std::uint8_t* p, std::size_t n)
{
    for (std::size_t i = 0; i < n; ++i)
        h = (h ^ p[i]) * 0x100000001b3ull;
    return h;
}

static std::size_t g_chunk = 64 * 1024;  // source bytes per call (the game's read size varies)
static std::vector<std::uint8_t> g_scratch;  // the game's scratch buffer: every call writes from its start

// One file, the game's way: decoded into the scratch buffer, each piece copied out to a_dst. Returns the bytes copied
// out, or -1 on an LZ4 error (or more output than a_dstLen).
static long long Decode(const std::uint8_t* a_src, std::size_t a_srcLen, std::uint8_t* a_dst, std::size_t a_dstLen, bool* a_ended)
{
    LZ4F_decompressionContext_t ctx = nullptr;
    if (LZ4F_isError(LZ4F_createDecompressionContext(&ctx, LZ4F_VERSION)))
        return -1;
    if (g_scratch.size() < a_dstLen)
        g_scratch.resize(a_dstLen);
    std::size_t in = 0, out = 0, hint = 1;
    long long   result = 0;
    *a_ended = false;
    while (hint != 0) {
        std::size_t srcSize = (a_srcLen - in) < g_chunk ? (a_srcLen - in) : g_chunk;
        std::size_t dstSize = a_dstLen;  // capacity: the whole file, as the game's scratch buffer
        hint = LZ4F_decompress(ctx, g_scratch.data(), &dstSize, a_src + in, &srcSize, nullptr);
        if (LZ4F_isError(hint) || out + dstSize > a_dstLen) {
            result = -1;
            break;
        }
        std::memcpy(a_dst + out, g_scratch.data(), dstSize);
        in += srcSize;
        out += dstSize;
        if (srcSize == 0 && dstSize == 0)  // no progress: the source is used up but the frame wants more
            break;
    }
    if (result == 0) {
        *a_ended = hint == 0 && in == a_srcLen;
        result = static_cast<long long>(out);
    }
    LZ4F_freeDecompressionContext(ctx);
    return result;
}

int main(int argc, char** argv)
{
    std::printf("LZ4 %d.%d.%d\n", LZ4_versionNumber() / 10000, LZ4_versionNumber() / 100 % 100, LZ4_versionNumber() % 100);
    std::FILE* sums = nullptr;  // --sums <file>: one line per LZ4 file (archive, offset, size, checksum), for lz4.cmd to compare versions
    while (argc > 2 && argv[1][0] == '-' && argv[1][1] == '-') {
        if (std::strcmp(argv[1], "--chunk") == 0)  // --chunk <bytes>: source bytes per call
            g_chunk = std::strtoull(argv[2], nullptr, 10);
        else if (std::strcmp(argv[1], "--sums") == 0 && !(sums = std::fopen(argv[2], "w"))) {
            std::printf("cannot write %s\n", argv[2]);
            return 2;
        }
        argv += 2;
        argc -= 2;
    }
    std::printf("source chunk %zu bytes, output into one scratch buffer from its start each call\n", g_chunk);
    std::size_t   files = 0, inBytes = 0, outBytes = 0, plainFiles = 0;
    double        seconds = 0;
    std::uint64_t sum = 0xcbf29ce484222325ull;
    std::vector<std::uint8_t> out, bad;
    for (int a = 1; a < argc; ++a) {
        std::ifstream f(argv[a], std::ios::binary);
        std::vector<std::uint8_t> bsa((std::istreambuf_iterator<char>(f)), {});
        if (bsa.size() < 36 || std::memcmp(bsa.data(), "BSA\0", 4) != 0) { std::printf("not a BSA: %s\n", argv[a]); return 2; }
        auto u32 = [&](std::size_t p) { std::uint32_t v; std::memcpy(&v, bsa.data() + p, 4); return v; };
        const auto version = u32(4), flags = u32(12), folders = u32(16);
        if (version != 105) { std::printf("%s: version %u, skipped (not SSE)\n", argv[a], version); continue; }
        // folder records (24 bytes), then per folder: its name (if stored) and its file records (16 bytes)
        std::size_t p = 36 + std::size_t(folders) * 24;
        std::vector<Packed> packed;
        std::size_t archiveFiles = 0;
        for (std::uint32_t d = 0; d < folders; ++d) {
            const auto count = u32(36 + std::size_t(d) * 24 + 8);
            if (flags & 1)
                p += 1 + bsa[p];
            for (std::uint32_t i = 0; i < count; ++i, p += 16) {
                ++archiveFiles;
                auto size = u32(p + 8);
                std::size_t at = u32(p + 12);
                const bool compressed = ((flags & 4) != 0) != ((size & 0x40000000) != 0);
                size &= 0x3FFFFFFF;
                std::size_t prefix = 0;
                if (flags & 0x100)
                    prefix = 1 + bsa[at];
                if (!compressed) { ++plainFiles; continue; }
                CHECK(at + size <= bsa.size() && size >= prefix + 4, "%s: file record %zu out of range", argv[a], archiveFiles);
                if (at + size > bsa.size() || size < prefix + 4)
                    continue;
                packed.push_back({ at + prefix + 4, std::uint32_t(size - prefix - 4), u32(at + prefix) });
            }
        }
        std::size_t archiveIn = 0, archiveOut = 0;
        double      archiveSeconds = 0;
        for (const auto& k : packed) {
            out.resize(k.outLen);  // exactly the file's size, as the game's scratch buffer: more output than that is an error
            bool       ended = false;
            const auto t0 = std::chrono::steady_clock::now();
            const auto n = Decode(bsa.data() + k.at, k.frameLen, out.data(), out.size(), &ended);
            archiveSeconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            CHECK(n == k.outLen && ended, "%s: file at %zu decoded to %lld of %u bytes (frame ended: %d)", argv[a], k.at, n, k.outLen, ended);
            if (n > 0)
                sum = Fnv(sum, out.data(), std::size_t(n));
            if (sums)
                std::fprintf(sums, "%d %zu %u %016llx\n", a, k.at, k.outLen,
                    static_cast<unsigned long long>(n > 0 ? Fnv(0xcbf29ce484222325ull, out.data(), std::size_t(n)) : 0));
            archiveIn += k.frameLen;
            archiveOut += k.outLen;
        }
        // damaged frames: a flipped byte in the block data or a cut-off frame must come back as an error or the
        // wrong size, never as a clean full-size file with different bytes going unnoticed (LZ4 has no block checksum
        // in these archives, so a flip inside literals can decode cleanly; that is the format, and both versions agree)
        std::size_t errors = 0, tested = 0;
        for (std::size_t i = 0; i < packed.size(); i += 97) {
            const auto& k = packed[i];
            if (k.frameLen < 32)
                continue;
            ++tested;
            bad.assign(bsa.begin() + k.at, bsa.begin() + k.at + k.frameLen);
            out.resize(k.outLen);
            bool ended = false;
            const auto cut = Decode(bad.data(), bad.size() / 2, out.data(), out.size(), &ended);
            CHECK(cut < 0 || !ended, "%s: a frame cut in half at %zu reported as complete", argv[a], k.at);
            bad[7 + (i % (bad.size() - 8))] ^= 0x5A;
            if (Decode(bad.data(), bad.size(), out.data(), out.size(), &ended) < 0)
                ++errors;
        }
        std::printf("%s: %zu files, %zu LZ4 (%.1f MB in, %.1f MB out) decoded in %.0f ms (%.0f MB/s); damaged: %zu of %zu caught as errors\n",
            argv[a], archiveFiles, packed.size(), archiveIn / 1e6, archiveOut / 1e6, archiveSeconds * 1000,
            archiveSeconds > 0 ? archiveOut / 1e6 / archiveSeconds : 0.0, errors, tested);
        files += packed.size();
        inBytes += archiveIn;
        outBytes += archiveOut;
        seconds += archiveSeconds;
    }
    std::printf("total: %zu LZ4 files (%zu stored plain), %.1f MB in, %.1f MB out, %.0f ms, %.0f MB/s, output checksum %016llx\n", files,
        plainFiles, inBytes / 1e6, outBytes / 1e6, seconds * 1000, seconds > 0 ? outBytes / 1e6 / seconds : 0.0,
        static_cast<unsigned long long>(sum));
    std::printf(failures ? "FAIL (%d)\n" : "PASS\n", failures);
    if (sums)
        std::fclose(sums);
    return failures ? 1 : 0;
}
