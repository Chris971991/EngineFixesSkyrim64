// The allocator guard (cmake/ports/tbb/dovakarn-heap-guard.diff) on damage made on purpose. Run: test\run.cmd
// With -DSTOCK it is the unpatched allocator: "link" must crash there, or this test proves nothing.
#include <tbb/scalable_allocator.h>
#include "../src/memory/last_freer.h"
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <set>
#include <thread>
#include <vector>
#ifndef STOCK
extern "C" std::atomic<void (*)(int, void*, void*, size_t)> dovHeapDamage;
#endif
static std::atomic<int> seen[3];
static void note(int kind, void*, void*, size_t) { seen[kind]++; }
static int fails = 0;
static void is(bool ok, const char* what) { printf("%s %s\n", ok ? "ok  " : "FAIL", what); fails += !ok; }
static bool distinct(size_t size, int n, void* never = nullptr) // `never`: a damaged block, not to be handed out // n live blocks, no two the same or overlapping
{
    std::set<uintptr_t> at; std::vector<void*> held; bool ok = true;
    for (int i = 0; i < n; i++) { void* p = scalable_malloc(size); if (!p || (never && p == never)) return false; memset(p, 0xAB, size); held.push_back(p);
        auto it = at.insert((uintptr_t)p); ok &= it.second; if (it.first != at.begin()) ok &= *std::prev(it.first) + size <= (uintptr_t)p; }
    for (void* p : held) scalable_free(p);
    return ok;
}
int main(int argc, char** argv)
{
    setvbuf(stdout, nullptr, _IONBF, 0);
#ifndef STOCK
    dovHeapDamage = &note;
#endif
    if (argc > 1) { // what noting the freer costs: the same few blocks over and over, and 400 MB of blocks freed all over the place
        auto few = [](bool note) { void* b[64]; auto t = std::chrono::steady_clock::now();
            for (int r = 0; r < 1500000; r++) { for (auto& p : b) p = scalable_malloc(64); for (auto p : b) { if (note) Memory::LastFreer::Note(p, &note); scalable_free(p); } }
            return std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t).count() / (1500000.0 * 64); };
        static std::vector<void*> live(4000000); for (auto& p : live) p = scalable_malloc(96);
        auto wide = [](bool note) { unsigned long long x = 88172645463325252ull; constexpr int n = 20000000; auto t = std::chrono::steady_clock::now();
            for (int i = 0; i < n; i++) { x ^= x << 13; x ^= x >> 7; x ^= x << 17; auto& p = live[x % live.size()];
                if (note) Memory::LastFreer::Note(p, &note); scalable_free(p); p = scalable_malloc(96); *(char*)p = 1; }
            return std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t).count() / n; };
        few(true); wide(true);
        for (int i = 0; i < 3; i++) printf("a malloc+free pair: few blocks %.1f ns, with the note %.1f; 4 million blocks %.1f ns, with the note %.1f\n", few(false), few(true), wide(false), wide(true));
        return 0; }
    { // who freed it last
        using namespace Memory::LastFreer; int by = 0, other = 0; auto* at = (char*)0x2B03F928580;
        is(Of(at) == 0, "never freed: not known");
        Note(at, &by); is(Of(at) == ((uintptr_t)&by & kCallerMask), "the freer is told");
        Note(at + 16, &other); is(Of(at) == ((uintptr_t)&by & kCallerMask), "its neighbour's is its own");
        is(Of(at + (1 << 24)) == 0, "a block 16 MB on that was never freed: not known");
        Note(at + (1 << 24), &other); is(Of(at) == 0 && Of(at + (1 << 24)) == ((uintptr_t)&other & kCallerMask), "freed there too: the old answer is gone, not wrong");
    }
    { // the player's crash: minus infinity written over the top half of a freed 64-byte block's link
        void* keep = scalable_malloc(64); void* a = scalable_malloc(64); void* b = scalable_malloc(64); (void)keep;
        scalable_free(a); scalable_free(b); // b's link is a
        const float minusInfinity = -std::numeric_limits<float>::infinity(); memcpy((char*)b + 4, &minusInfinity, 4);
        is(distinct(64, 5000, b), "a damaged link: 5000 allocations after it are all sound, the damaged block not among them");
        is(seen[0] == 1, "and it was reported once");
    }
    { // the same in a block another thread freed
        void* keep = scalable_malloc(128); void* a = scalable_malloc(128); void* b = scalable_malloc(128); (void)keep;
        std::thread([&] { scalable_free(a); scalable_free(b); }).join();
        const float minusInfinity = -std::numeric_limits<float>::infinity(); memcpy((char*)b + 4, &minusInfinity, 4);
        is(distinct(128, 5000, b), "a damaged link of a block freed on another thread, the damaged block not handed out");
        is(*(unsigned*)((char*)b + 4) == 0xFF800000, "and left as it was found, for the watch");
        is(seen[1] == 1, "and it was reported once");
    }
    { // the same with sound blocks before the damaged one: they are still used
        void* keep = scalable_malloc(192); void* a = scalable_malloc(192); void* b = scalable_malloc(192); void* c = scalable_malloc(192); (void)keep;
        std::thread([&] { scalable_free(a); scalable_free(b); scalable_free(c); }).join(); // c, b, a
        const float minusInfinity = -std::numeric_limits<float>::infinity(); memcpy((char*)b + 4, &minusInfinity, 4);
        bool again = false; std::vector<void*> held; for (int i = 0; i < 3000; i++) { held.push_back(scalable_malloc(192)); again |= held.back() == c; } for (void* p : held) scalable_free(p);
        is(again && distinct(192, 5000, b) && seen[1] == 2, "a damaged link in the middle: the block before it is used again, the damaged one is not");
    }
    { // freed twice in a row
        void* keep = scalable_malloc(320); void* a = scalable_malloc(320); (void)keep; scalable_free(a); scalable_free(a);
        is(distinct(320, 2000), "a block freed twice is handed out once");
        is(seen[2] == 1, "and it was reported once");
    }
    { // ordinary use on eight threads reports nothing
        const int before = seen[0] + seen[1] + seen[2]; std::atomic<bool> ok{ true }; std::vector<std::thread> t;
        for (int n = 0; n < 8; n++) t.emplace_back([&, n] { std::vector<std::pair<unsigned char*, size_t>> live; unsigned x = n * 7919 + 1;
            for (int i = 0; i < 400000; i++) { x = x * 1664525 + 1013904223;
                if (live.size() < 300 || (x >> 16 & 1)) { size_t s = 8 + (x >> 8) % 2000; auto* p = (unsigned char*)scalable_malloc(s); memset(p, n + 1, s); live.push_back({ p, s }); }
                else { size_t k = (x >> 4) % live.size(); auto [p, s] = live[k]; if (p[0] != n + 1 || p[s - 1] != n + 1) ok = false; scalable_free(p); live[k] = live.back(); live.pop_back(); }
                if (live.size() > 3000) { for (auto& l : live) scalable_free(l.first); live.clear(); } }
            for (auto& l : live) scalable_free(l.first); });
        for (auto& x : t) x.join();
        is(ok && seen[0] + seen[1] + seen[2] == before, "eight threads of ordinary use: nothing reported, nothing overwritten");
    }
    printf("%s\n", fails ? "FAILED" : "ALL OK"); return fails;
}
