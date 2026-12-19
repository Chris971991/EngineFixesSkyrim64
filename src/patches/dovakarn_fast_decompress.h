#pragma once

// Dovakarn: faster zlib inflate for plugin records, and decompression timing per loading screen.
// See dovakarn_fast_decompress.cpp.
namespace Patches::DovakarnFastDecompress
{
    void Install();          // at preload: hooks the call sites (1.6.1170 only)
    void OnDataLoaded();     // logs what was decompressed before the main menu, starts timing loading screens
}
