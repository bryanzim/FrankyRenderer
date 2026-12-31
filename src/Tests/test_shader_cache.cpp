// On-disk shader cache: load a saved object, reject a damaged file, keep a RAM cache.

#include "Renderer/ShaderCache.h"

#include <libplacebo/cache.h>

#ifdef _WIN32
#include <Windows.h>
#endif

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

static void Require(const bool ok, const char* const message)
{
    if (!ok)
    {
        std::printf("FAIL %s\n", message);
        std::exit(1);
    }
}

[[nodiscard]] static std::vector<std::uint8_t> ReadFile(const std::filesystem::path& path)
{
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

static void WriteFile(const std::filesystem::path& path, const std::vector<std::uint8_t>& data)
{
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
}

int wmain()
{
    const auto folder{std::filesystem::temp_directory_path() /
                      ("FrankyShaderCache_" + std::to_string(::GetCurrentProcessId()))};
    std::filesystem::create_directories(folder);
    Require(::SetEnvironmentVariableW(L"PLACEBO_RENDERER_CACHE_DIR", folder.c_str()) != FALSE, "cache folder");
    const auto file{folder / L"shader-cache-v1.bin"};

    {
        ShaderCache cache;
        std::array<char, 14U> payload{"cached-shader"};
        pl_cache_obj object{};
        object.key = 1U;
        object.data = payload.data();
        object.size = payload.size();
        pl_cache_set(cache.Handle(), &object);
        Require(cache.Objects() == 1, "object stored in RAM");
        cache.Save();
        Require(std::filesystem::exists(file), "cache file written");
    }

    {
        ShaderCache cache;
        Require((cache.Loaded() == 1) && (cache.Objects() == 1), "saved object loads again");
    }

    auto damaged{ReadFile(file)};
    Require(damaged.size() > 8U, "cache file has a header");
    damaged[0] ^= 0xFFU;
    WriteFile(file, damaged);
    {
        ShaderCache cache;
        Require((cache.Loaded() == 0) && (cache.Objects() == 0), "bad magic is ignored");
        Require(cache.Handle() != nullptr, "RAM cache still works");
    }

    {
        ShaderCache writer;
        std::array<char, 14U> payload{"cached-shader"};
        pl_cache_obj object{};
        object.key = 1U;
        object.data = payload.data();
        object.size = payload.size();
        pl_cache_set(writer.Handle(), &object);
        writer.Save();
    }
    damaged = ReadFile(file);
    damaged.back() ^= 0xFFU;
    WriteFile(file, damaged);
    {
        ShaderCache cache;
        Require((cache.Loaded() == 0) && (cache.Objects() == 0), "bad checksum is ignored");
    }

    WriteFile(file, {1, 2, 3, 4});
    {
        ShaderCache cache;
        Require(cache.Loaded() == 0, "truncated header is ignored");
    }

    std::filesystem::remove_all(folder);
    ::SetEnvironmentVariableW(L"PLACEBO_RENDERER_CACHE_DIR", nullptr);
    std::puts("PASS shader cache: save and load, bad magic, bad checksum, truncated header");
    return 0;
}
