#pragma once

namespace Fixes::BSLightingShaderForceAlphaTest
{
    namespace detail
    {
        inline SafetyHookInline g_hk_BSBatchRenderer_SetupAndDrawPass;

        // constants
        inline std::uint32_t RAW_FLAG_RIM_LIGHTING = 1 << 11;
        inline std::uint32_t RAW_FLAG_DO_ALPHA_TEST = 1 << 20;
        inline std::uint32_t RAW_TECHNIQUE_EYE = 16;
        inline std::uint32_t RAW_TECHNIQUE_MULTILAYERPARALLAX = 11;
        inline std::uint32_t RAW_TECHNIQUE_ENVMAP = 1;
        inline std::uint32_t RAW_TECHNIQUE_PARALLAX = 3;

        // Dovakarn: this runs once per draw call (12,000+ per frame). The original resolved the BSLightingShader
        // vtable through the Address Library (a binary search) on every call and called the original function
        // through SafetyHook's call(), which takes a recursive mutex every time. Both are fixed at install now:
        // the vtable address is cached, the cheap alpha-test flag is tested first, and the trampoline is called
        // directly (the hook is never removed or toggled, which is all the mutex guards against).
        inline std::uintptr_t g_vtableBSLightingShader = 0;
        inline void (*g_orig_SetupAndDrawPass)(RE::BSRenderPass*, std::uint32_t, bool, std::uint32_t) = nullptr;

        inline void BSBatchRenderer_SetupAndDrawPass(RE::BSRenderPass* a_self, std::uint32_t a_technique, bool a_alphaTest, std::uint32_t a_renderFlags)
        {
            if (a_alphaTest && *SKSE::stl::unrestricted_cast<std::uintptr_t*>(a_self->shader) == g_vtableBSLightingShader) {
                const auto rawTechnique = a_technique - 0x4800002D;
                const auto subIndex = (rawTechnique >> 24) & 0x3F;
                if (subIndex != RAW_TECHNIQUE_EYE && subIndex != RAW_TECHNIQUE_ENVMAP && subIndex != RAW_TECHNIQUE_MULTILAYERPARALLAX && subIndex != RAW_TECHNIQUE_PARALLAX) {
                    a_technique = a_technique | RAW_FLAG_DO_ALPHA_TEST;
                    a_self->passEnum = a_technique;
                }
            }

            g_orig_SetupAndDrawPass(a_self, a_technique, a_alphaTest, a_renderFlags);
        }
    }

    inline void Install()
    {
        REL::Relocation target{ RELOCATION_ID(100854, 107644) };
        detail::g_vtableBSLightingShader = RE::VTABLE_BSLightingShader[0].address();
        detail::g_hk_BSBatchRenderer_SetupAndDrawPass = safetyhook::create_inline(target.address(), detail::BSBatchRenderer_SetupAndDrawPass);
        detail::g_orig_SetupAndDrawPass = detail::g_hk_BSBatchRenderer_SetupAndDrawPass.original<decltype(detail::g_orig_SetupAndDrawPass)>();

        logger::info("installed bslightingshader force alpha test fix"sv);
    }
}