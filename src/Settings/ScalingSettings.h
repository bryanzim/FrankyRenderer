#pragma once

// A missing override means inherit, not a numeric zero. Keep this POD for the
// versioned COM settings interface and the versioned registry block.

#ifndef NOMINMAX
#define NOMINMAX
#endif

#ifdef _WIN32
#include <Windows.h>
#endif

#include <libplacebo/options.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>

template <std::size_t N> [[nodiscard]] constexpr std::array<char, N> FixedNarrow(const char* const text) noexcept
{
    std::array<char, N> result{};
    if (text)
    {
        for (std::size_t index{0U}; (text[index] != '\0') && ((index + 1U) < N); ++index)
        {
            result[index] = text[index];
        }
    }
    return result;
}

struct ScalerSettings
{
    std::array<char, 64U> filter{FixedNarrow<64U>("auto")}, preset{FixedNarrow<64U>("auto")},
        kernel{FixedNarrow<64U>("auto")}, window{FixedNarrow<64U>("auto")};
    std::array<float, 9U> values{};
    std::uint32_t overrides{0U};
    int polar{-1};
};

struct ScalingSettings
{
    std::array<ScalerSettings, 5U> filters;
    float antiringing{-1};
};

inline constexpr std::array<const char*, 5U> ScalingRoles{
    "upscaler", "downscaler", "plane_upscaler", "plane_downscaler", "frame_mixer"};
inline constexpr std::array<const wchar_t*, 5U> ScalingLabels{L"Image Upscaler",
                                                              L"Image Downscaler",
                                                              L"Plane Upscaler (Chroma / Alpha)",
                                                              L"Plane Downscaler (Chroma / Alpha)",
                                                              L"Frame Mixer"};
inline constexpr std::array<const char*, 9U> ScalingFields{
    "radius", "clamp", "blur", "taper", "antiring", "param1", "param2", "wparam1", "wparam2"};
inline constexpr std::array<const wchar_t*, 9U> ScalingFieldLabels{L"Radius",
                                                                   L"Clamp",
                                                                   L"Blur",
                                                                   L"Taper",
                                                                   L"Anti-Ringing",
                                                                   L"Kernel Parameter 1",
                                                                   L"Kernel Parameter 2",
                                                                   L"Window Parameter 1",
                                                                   L"Window Parameter 2"};

[[nodiscard]] inline bool ScalingName(const std::array<char, 64U>& name)
{
    if (!std::memchr(name.data(), 0, name.size()) || !name[0])
    {
        return false;
    }
    for (const char* p{name.data()}; *p; ++p)
    {
        if (!(((*p >= 'a') && (*p <= 'z')) || ((*p >= '0') && (*p <= '9')) || (*p == '_') || (*p == '-')))
        {
            return false;
        }
    }
    return true;
}

[[nodiscard]] inline std::string ScalingNumber(const float value)
{
    std::array<char, 64U> text{};
    const auto converted{std::to_chars(text.data(), text.data() + text.size(), value)};
    return converted.ec == std::errc{} ? std::string(text.data(), converted.ptr) : std::string{};
}

[[nodiscard]] inline const pl_filter_config* ScalingFilter(const pl_options o, const int role)
{
    switch (role)
    {
    case 0:
        return o->params.upscaler;
    case 1:
        return o->params.downscaler;
    case 2:
        return o->params.plane_upscaler;
    case 3:
        return o->params.plane_downscaler;
    default:
        return o->params.frame_mixer;
    }
}

// Filters the options of this runtime do not know by name: box, which it
// exports without registering it, and Lanczos with 4 taps instead of 3.
[[nodiscard]] inline const pl_filter_config* OwnScalingFilter(const char* const name, const int role)
{
    static const pl_filter_config lanczos4{[]
                                           {
                                               auto filter{pl_filter_lanczos};
                                               filter.name = "lanczos4";
                                               filter.description = "Lanczos (4 taps)";
                                               filter.radius = 4;
                                               return filter;
                                           }()};
    if (!std::strcmp(name, "box") && ((role == 1) || (role == 3)))
    {
        return &pl_filter_box;
    }
    return !std::strcmp(name, "lanczos4") && (role < 4) ? &lanczos4 : nullptr;
}

inline void SetScalingFilter(const pl_options o, const int role, const pl_filter_config* const filter)
{
    std::array<const pl_filter_config**, 5U> slots{&o->params.upscaler,
                                                   &o->params.downscaler,
                                                   &o->params.plane_upscaler,
                                                   &o->params.plane_downscaler,
                                                   &o->params.frame_mixer};
    *slots[role] = filter;
}

[[nodiscard]] inline bool ApplyScaling(const pl_options o, const ScalingSettings& settings)
{
    // Auto follows the actual library defaults, independently of legacy UI
    // values and without resetting unrelated image/HDR parameters.
    o->params.upscaler = pl_render_default_params.upscaler;
    o->params.downscaler = pl_render_default_params.downscaler;
    o->params.plane_upscaler = pl_render_default_params.plane_upscaler;
    o->params.plane_downscaler = pl_render_default_params.plane_downscaler;
    o->params.frame_mixer = pl_render_default_params.frame_mixer;
    o->params.antiringing_strength =
        settings.antiringing < 0 ? pl_render_default_params.antiringing_strength : settings.antiringing;
    if (!std::isfinite(settings.antiringing) || ((settings.antiringing < 0) && (settings.antiringing != -1)) ||
        (settings.antiringing > 1))
    {
        return false;
    }
    for (int role{0}; role < 5; ++role)
    {
        const auto& s{settings.filters[role]};
        if (!ScalingName(s.filter) || !ScalingName(s.preset) || !ScalingName(s.kernel) || !ScalingName(s.window) ||
            s.overrides & ~511U || (s.polar < -1) || (s.polar > 1))
        {
            return false;
        }
        for (const float n : s.values)
        {
            if (!std::isfinite(n))
            {
                return false;
            }
        }
        const std::string key{ScalingRoles[role]};
        if (!std::strcmp(s.filter.data(), "auto"))
        {
            continue;
        }
        if (std::strcmp(s.filter.data(), "custom"))
        {
            if (auto* const own{OwnScalingFilter(s.filter.data(), role)})
            {
                SetScalingFilter(o, role, own);
            }
            else if (!pl_options_set_str(o, key.c_str(), s.filter.data()))
            {
                return false;
            }
            continue;
        }
        const auto* const ownPreset{OwnScalingFilter(s.preset.data(), role)};
        if (!std::strcmp(s.preset.data(), "auto") || ownPreset)
        {
            const auto* base{ownPreset ? ownPreset : ScalingFilter(o, role)};
            if (!base && (role == 2))
            {
                base = o->params.upscaler;
            }
            if (!base && (role == 3))
            {
                base = o->params.downscaler;
            }
            if (!pl_options_set_str(o, key.c_str(), "custom"))
            {
                return false;
            }
            auto* storage{const_cast<pl_filter_config*>(ScalingFilter(o, role))};
            const auto name{storage->name};
            const auto allowed{storage->allowed};
            *storage = base ? *base : pl_filter_bilinear;
            storage->name = name;
            storage->allowed = allowed;
        }
        else if (!pl_options_set_str(o, (key + "_preset").c_str(), s.preset.data()) ||
                 !pl_options_set_str(o, key.c_str(), "custom"))
        {
            return false;
        }
        if (std::strcmp(s.kernel.data(), "auto") && !pl_options_set_str(o, (key + "_kernel").c_str(), s.kernel.data()))
        {
            return false;
        }
        if (std::strcmp(s.window.data(), "auto") && !pl_options_set_str(o, (key + "_window").c_str(), s.window.data()))
        {
            return false;
        }
        auto* const config{const_cast<pl_filter_config*>(ScalingFilter(o, role))};
        if (!config || !config->kernel)
        {
            return false;
        }
        // A newly selected kernel/window has its own parameter defaults.
        if (std::strcmp(s.kernel.data(), "auto"))
        {
            std::copy_n(config->kernel->params, 2, config->params);
        }
        if (std::strcmp(s.window.data(), "auto") && config->window)
        {
            std::copy_n(config->window->params, 2, config->wparams);
        }
        for (int field{0}; field < 9; ++field)
        {
            if (s.overrides & (1U << field))
            {
                if (!pl_options_set_str(
                        o, (key + "_" + ScalingFields[field]).c_str(), ScalingNumber(s.values[field]).c_str()))
                {
                    return false;
                }
            }
        }
        if ((s.polar >= 0) && !pl_options_set_str(o, (key + "_polar").c_str(), s.polar ? "yes" : "no"))
        {
            return false;
        }
        if ((role == 4) && config->polar)
        {
            return false;
        } // temporal filters are one-dimensional
    }
    return true;
}

[[nodiscard]] inline float ScalingRadius(const pl_filter_config* const f)
{
    if (!f || !f->kernel || (f->kernel == &pl_filter_function_oversample))
    {
        return 0;
    }
    return (f->kernel->resizable && (f->radius > 0) ? f->radius : f->kernel->radius) * (f->blur > 0 ? f->blur : 1.f);
}

inline bool ValidScaling(const ScalingSettings& settings, float* radius = nullptr)
{
    auto o{pl_options_alloc(nullptr)};
    if (!o)
    {
        return false;
    }
    pl_options_reset(o, &pl_render_default_params);
    bool valid{ApplyScaling(o, settings)};
    const float r{valid ? ScalingRadius(o->params.frame_mixer) : 0};
    // A bounded temporal window prevents unbounded decoder lookahead/VRAM.
    valid = valid && std::isfinite(r) && (r <= 8);
    if (radius)
    {
        *radius = r;
    }
    pl_options_free(&o);
    return valid;
}
