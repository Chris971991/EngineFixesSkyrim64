// The allocator guard (cmake/ports/tbb/dovakarn-heap-guard.diff) on damage made on purpose. Run: test\run.cmd
// With -DSTOCK it is the unpatched allocator: "link" must crash there, or this test proves nothing.
#include <tbb/scalable_allocator.h>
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
static bool distinct(size_t size, int n) // n live blocks, no two the same or overlapping
{
    std::set<uintptr_t> at; std::vector<void*> held; bool ok = true;
    for (int i = 0; i < n; i++) { void* p = scalable_malloc(size); if (!p) return false; memset(p, 0xAB, size); held.push_back(p);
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
    if (argc > 1) { printf("%.1f ns a malloc+free pair\n", [] { void* b[64]; auto t = std::chrono::steady_clock::now();
        for (int r = 0; r < 1500000; r++) { for (auto& p : b) p = scalable_malloc(64); for (auto p : b) scalable_free(p); }
        return std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t).count() / (1500000.0 * 64); }()); return 0; }
    { // the player's crash: minus infinity written over the top half of a freed 64-byte block's link
        void* keep = scalable_malloc(64); void* a = scalable_malloc(64); void* b = scalable_malloc(64); (void)keep;
        scalable_free(a); scalable_free(b); // b's link is a
        const float minusInfinity = -std::numeric_limits<float>::infinity(); memcpy((char*)b + 4, &minusInfinity, 4);
        is(distinct(64, 5000), "a damaged link: 5000 allocations after it are all sound");
        is(seen[0] == 1, "and it was reported once");
    }
    { // the same in a block another thread freed
        void* keep = scalable_malloc(128); void* a = scalable_malloc(128); void* b = scalable_malloc(128); (void)keep;
        std::thread([&] { scalable_free(a); scalable_free(b); }).join();
        const float minusInfinity = -std::numeric_limits<float>::infinity(); memcpy((char*)b + 4, &minusInfinity, 4);
        is(distinct(128, 5000), "a damaged link of a block freed on another thread");
        is(seen[1] == 1, "and it was reported once");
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
