#pragma once
// Parsing of the user shader chain and Adaptive Sharpen, shared by playback
// and the quality measurement so both run the same hooks.

// Sets a parameter named ANTIRING to the global anti-ringing strength.

#include "Renderer/SharpenShader.h"
#include "Renderer/Trace.h"
#include "Renderer/UserShaderSource.h"

#ifdef _WIN32
#include <Windows.h>
#endif

#include <libplacebo/shaders/custom.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cstring>
#include <string>

inline void ApplyGlobalAntiring(const pl_hook* const hook, const float strength)
{
    if ((!hook) || (strength < 0))
    {
        return;
    }
    for (int n{0}; n < hook->num_parameters; ++n)
    {
        const auto& par{hook->parameters[n]};
        if ((par.type == PL_VAR_FLOAT) && !std::strcmp(par.name, GlobalAntiringParameter))
        {
            par.data->f = std::clamp(strength, par.minimum.f, par.maximum.f);
        }
    }
}

// Catalogue shader `id` with the overridden parameter values of `c`; nullptr
// when the file is missing, does not parse or lacks a configured parameter.
// `antiring` >= 0 sets a parameter named ANTIRING (global anti-ringing).
[[nodiscard]] inline const pl_hook*
ParseUserShader(const pl_gpu gpu, const int id, const ShaderConfig& c, const float antiring = -1)
{
    const auto& info{ShaderCatalog[id]};
    bool custom{id >= ShaderBuiltinCount};
    auto source{info.usable ? LoadUserShaderSource(id) : std::string()};
    const pl_hook* hook{source.empty() ? nullptr : pl_mpv_user_shader_parse(gpu, source.data(), source.size())};
    if (hook)
    {
        for (int p{0}; p < info.count; ++p)
        {
            if (c.overrides & (1U << p))
            {
                const pl_hook_par* found{nullptr};
                for (int n{0}; n < hook->num_parameters; ++n)
                {
                    if (!std::strcmp(hook->parameters[n].name, info.parameters[p].name))
                    {
                        found = &hook->parameters[n];
                        break;
                    }
                }
                // An edited custom file may have dropped a parameter or changed its limits.
                if (!found && custom)
                {
                    continue;
                }
                if (!found)
                {
                    pl_mpv_user_shader_destroy(&hook);
                    break;
                }
                const float value{custom
                                      ? std::clamp(c.values[p], info.parameters[p].minimum, info.parameters[p].maximum)
                                      : c.values[p]};
                if (found->type == PL_VAR_FLOAT)
                {
                    found->data->f = value;
                }
                else if (found->type == PL_VAR_SINT)
                {
                    found->data->i = static_cast<int>(value);
                }
                else if (found->type == PL_VAR_UINT)
                {
                    found->data->u = static_cast<unsigned>(value);
                }
            }
        }
    }
    ApplyGlobalAntiring(hook, antiring);
    return hook;
}

// Adaptive Sharpen before output conversion, with the given strength.
[[nodiscard]] inline const pl_hook* ParseSharpenShader(const pl_gpu gpu, const float strength)
{
    std::string shaderText(AdaptiveSharpenSource);
    const auto stage{shaderText.find("//!HOOK OUTPUT")};
    if (stage == std::string::npos)
    {
        return nullptr;
    }
    shaderText.replace(stage, 14, "//!HOOK PREOUTPUT");
    const auto first{shaderText.find("#define curve_height")}, last{shaderText.find('\n', first)};
    if ((first == std::string::npos) || (last == std::string::npos))
    {
        return nullptr;
    }
    std::array<char, 32U> value{};
    const auto converted{std::to_chars(value.data(), value.data() + value.size(), strength)};
    if (converted.ec != std::errc{})
    {
        return nullptr;
    }
    shaderText.replace(
        first, last - first, std::string("#define curve_height ") + std::string(value.data(), converted.ptr));
    return pl_mpv_user_shader_parse(gpu, shaderText.data(), shaderText.size());
}
