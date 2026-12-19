#pragma once

// Dovakarn: caps the worker thread pools of two physics mods we serve, set before their own start-up code runs.
// See dovakarn_pool_caps.cpp.
namespace Patches::DovakarnPoolCaps
{
    // From the preload Initialize(), before SKSE loads any plugin
    void Install();
    // After SKSE has loaded every plugin (kPostLoad): logs what was capped, and stops watching DLL loads
    void Report();
}
