#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif

// Disk access is confined to construction, destruction and a background
// writer, never a render callback.
// A cache is an optional optimization: all I/O failures leave a working RAM cache.

#ifdef _WIN32
#include <Windows.h>
#endif

#include <libplacebo/cache.h>
#include <libplacebo/gpu.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

class ShaderCache
{
    static constexpr std::size_t Limit{64U * 1024U * 1024U};

    struct Header
    {
        std::uint64_t magic{0x3145484341434c50ull};
        std::uint32_t version{1U}, api{PL_API_VER};
        std::uint64_t library{0U}, size{0U}, checksum{0U};
    };

    pl_cache cache{nullptr};
    std::filesystem::path file;
    std::uint64_t saved{0U}, library{0U};
    int loaded{0};

    [[nodiscard]] static std::wstring Environment(const wchar_t* const name)
    {
        const DWORD size{::GetEnvironmentVariableW(name, nullptr, 0U)};
        if (!size)
        {
            return {};
        }
        std::wstring value(size, L'\0');
        const DWORD count{::GetEnvironmentVariableW(name, value.data(), size)};
        if (!count || (count >= size))
        {
            return {};
        }
        value.resize(count);
        return value;
    }

    [[nodiscard]] static std::uint64_t
    Hash(const void* const data, const std::size_t size, std::uint64_t value = 14695981039346656037ull)
    {
        const auto bytes{static_cast<const std::uint8_t*>(data)};
        for (std::size_t i{0U}; i < size; ++i)
        {
            value ^= bytes[i];
            value *= 1099511628211ull;
        }
        return value;
    }

    [[nodiscard]] static std::uint64_t LibraryHash()
    {
        HMODULE module{nullptr};
        if (!::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                  reinterpret_cast<LPCWSTR>(&pl_cache_create),
                                  &module))
        {
            return 0;
        }
        std::wstring path(32768, L'\0');
        const DWORD length{::GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size()))};
        if (!length || (length >= path.size()))
        {
            return 0;
        }
        path.resize(length);
        const HANDLE input{::CreateFileW(path.c_str(),
                                         GENERIC_READ,
                                         FILE_SHARE_READ | FILE_SHARE_DELETE,
                                         nullptr,
                                         OPEN_EXISTING,
                                         FILE_ATTRIBUTE_NORMAL,
                                         nullptr)};
        if (input == INVALID_HANDLE_VALUE)
        {
            return 0;
        }
        LARGE_INTEGER size{};
        std::uint64_t hash{14695981039346656037ull};
        bool good{::GetFileSizeEx(input, &size) && (size.QuadPart > 0U) && (size.QuadPart < 512ll * 1024U * 1024U)};
        std::array<std::uint8_t, 65536U> buffer;
        LONGLONG left{size.QuadPart};
        while (good && left)
        {
            DWORD read{0U};
            good = (ReadFile(input,
                             buffer.data(),
                             static_cast<DWORD>(std::min<LONGLONG>(left, buffer.size())),
                             &read,
                             nullptr)) &&
                   (read > 0U);
            if (good)
            {
                hash = Hash(buffer.data(), read, hash);
                left -= read;
            }
        }
        ::CloseHandle(input);
        return good ? hash : 0U;
    }

    [[nodiscard]] static std::filesystem::path Directory()
    {
        auto custom{Environment(L"PLACEBO_RENDERER_CACHE_DIR")};
        if (!custom.empty())
        {
            return custom;
        }
        if (!Environment(L"PLACEBO_RENDERER_TEST_ROOT").empty())
        {
            return {};
        }
        const auto local{Environment(L"LOCALAPPDATA")};
        if (local.empty())
        {
            return {};
        }
        auto directory{std::filesystem::path(local) / L"FrankyRenderer" / L"Cache"};
        MoveEarlierCache(std::filesystem::path(local) / L"PlaceboRenderer", directory);
        return directory;
    }

    // Earlier versions kept the cache under %LOCALAPPDATA%\PlaceboRenderer\Cache.
    // Move it once, so an update does not compile every shader again.
    static void MoveEarlierCache(const std::filesystem::path& earlier, const std::filesystem::path& directory)
    {
        std::error_code error;
        const auto old{earlier / L"Cache" / L"shader-cache-v1.bin"};
        if (!std::filesystem::exists(old, error))
        {
            return;
        }
        std::filesystem::create_directories(directory, error);
        const auto now{directory / L"shader-cache-v1.bin"};
        if (!std::filesystem::exists(now, error))
        {
            MoveFileExW(old.c_str(), now.c_str(), MOVEFILE_COPY_ALLOWED);
        }
        else
        {
            ::DeleteFileW(old.c_str());
        }
        // Only empty folders go; anything else someone put there stays.
        ::RemoveDirectoryW((earlier / L"Cache").c_str());
        ::RemoveDirectoryW(earlier.c_str());
    }

    void Load()
    {
        const HANDLE input{::CreateFileW(file.c_str(),
                                         GENERIC_READ,
                                         FILE_SHARE_READ | FILE_SHARE_DELETE,
                                         nullptr,
                                         OPEN_EXISTING,
                                         FILE_ATTRIBUTE_NORMAL,
                                         nullptr)};
        if (input == INVALID_HANDLE_VALUE)
        {
            return;
        }
        Header header;
        LARGE_INTEGER size{};
        DWORD read{0U};
        const LONGLONG headerBytes{static_cast<LONGLONG>(sizeof(Header))};
        bool good{::GetFileSizeEx(input, &size) && (size.QuadPart >= headerBytes) &&
                  (size.QuadPart <= static_cast<LONGLONG>(Limit) + headerBytes) &&
                  ReadFile(input, &header, sizeof(header), &read, nullptr) && (read == sizeof(header))};
        Header expected;
        good = good && (header.magic == expected.magic) && (header.version == expected.version) &&
               (header.api == PL_API_VER) && (header.library == library) &&
               (header.size == static_cast<std::uint64_t>(size.QuadPart - headerBytes));
        std::vector<std::uint8_t> data;
        if (good)
        {
            data.resize(static_cast<std::size_t>(header.size));
            good = (ReadFile(input, data.data(), static_cast<DWORD>(data.size()), &read, nullptr)) &&
                   (read == data.size()) && (Hash(data.data(), data.size()) == header.checksum);
        }
        ::CloseHandle(input);
        if (good)
        {
            loaded = pl_cache_load(cache, data.data(), data.size());
            if (loaded < 0)
            {
                pl_cache_reset(cache);
                loaded = 0;
            }
        }
    }

    // A write on a worker thread: the data is copied before, so the thread
    // never touches the libplacebo cache.
    struct BackgroundSave
    {
        std::filesystem::path file;
        std::uint64_t library{0U}, signature{0U};
        std::vector<std::uint8_t> data;
        std::atomic<bool> good{false};
        HMODULE module{nullptr};
    };

    HANDLE writer{nullptr};
    std::unique_ptr<BackgroundSave> writing;

    static DWORD WINAPI BackgroundSaveThread(void* const parameter)
    {
        auto* const job{static_cast<BackgroundSave*>(parameter)};
        job->good = Write(job->file, job->library, job->data);
        // The renderer may already be gone; this thread keeps its DLL loaded.
        ::FreeLibraryAndExitThread(job->module, 0);
    }

    // Waits up to `wait` ms for a running write; true once none runs.
    [[nodiscard]] bool FinishBackgroundSave(const DWORD wait) noexcept
    {
        if (!writer)
        {
            return true;
        }
        if (::WaitForSingleObject(writer, wait) != WAIT_OBJECT_0)
        {
            return false;
        }
        ::CloseHandle(writer);
        writer = nullptr;
        if (writing && writing->good)
        {
            saved = writing->signature;
        }
        writing.reset();
        return true;
    }

    [[nodiscard]] bool Serialize(std::vector<std::uint8_t>& data) const
    {
        for (int attempt{0}; attempt < 3; ++attempt)
        {
            const std::size_t size{pl_cache_save(cache, nullptr, 0U)};
            if (size > Limit)
            {
                return false;
            }
            data.resize(size);
            if (pl_cache_save(cache, data.data(), data.size()) <= data.size())
            {
                return true;
            }
        }
        return false;
    }

    [[nodiscard]] static bool Write(const std::filesystem::path& file,
                                    const std::uint64_t library,
                                    const std::vector<std::uint8_t>& data) noexcept
    {
        try
        {
            Header header;
            header.library = library;
            header.size = data.size();
            header.checksum = Hash(data.data(), data.size());
            std::error_code error;
            std::filesystem::create_directories(file.parent_path(), error);
            if (error)
            {
                return false;
            }
            static std::atomic<unsigned> sequence{0U};
            auto temporary{file};
            temporary += L".tmp-" + std::to_wstring(::GetCurrentProcessId()) + L"-" + std::to_wstring(sequence++);
            const HANDLE output{::CreateFileW(
                temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr)};
            if (output == INVALID_HANDLE_VALUE)
            {
                return false;
            }
            DWORD written{0U};
            bool good{WriteFile(output, &header, sizeof(header), &written, nullptr) && (written == sizeof(header)) &&
                      (WriteFile(output, data.data(), static_cast<DWORD>(data.size()), &written, nullptr)) &&
                      (written == data.size()) && ::FlushFileBuffers(output)};
            ::CloseHandle(output);
            if (good)
            {
                good =
                    !!MoveFileExW(temporary.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
            }
            if (!good)
            {
                ::DeleteFileW(temporary.c_str());
            }
            return good;
        }
        catch (...)
        {
            return false;
        }
    }

  public:
    explicit ShaderCache()
    {
        auto params{pl_cache_default_params};
        params.max_object_size = 16 * 1024 * 1024;
        params.max_total_size = 48 * 1024 * 1024;
        cache = pl_cache_create(&params);
        try
        {
            const auto directory{Directory()};
            if (!directory.empty())
            {
                static const std::uint64_t fingerprint{LibraryHash()};
                library = fingerprint;
                if (library)
                {
                    file = directory / L"shader-cache-v1.bin";
                    Load();
                }
            }
        }
        catch (...)
        {
            file.clear();
        }
        saved = pl_cache_signature(cache);
    }

    ~ShaderCache()
    {
        Save();
        pl_cache_destroy(&cache);
    }

    ShaderCache(const ShaderCache&) = delete;
    ShaderCache& operator=(ShaderCache&) = delete;

    void Attach(const pl_gpu gpu)
    {
        pl_gpu_set_cache(gpu, cache);
    }

    [[nodiscard]] int Loaded() const
    {
        return loaded;
    }

    [[nodiscard]] int Objects() const
    {
        return pl_cache_objects(cache);
    }

    [[nodiscard]] pl_cache Handle() const
    {
        return cache;
    }

    // Writes the cache now, on this thread.
    void Save() noexcept
    {
        try
        {
            // A write still running after five seconds (a stalled disk) is
            // left to finish on its own, with its data, so closing the
            // player does not hang; this newer state is not written then.
            if (!FinishBackgroundSave(5000))
            {
                static_cast<void>(writing.release());
                ::CloseHandle(writer);
                writer = nullptr;
                return;
            }
            if (file.empty() || (pl_cache_signature(cache) == saved))
            {
                return;
            }
            const std::uint64_t signature{pl_cache_signature(cache)};
            std::vector<std::uint8_t> data;
            if (Serialize(data) && Write(file, library, data))
            {
                saved = signature;
            }
        }
        catch (...)
        { /* Cache failures must never prevent playback or teardown. */
        }
    }

    // Writes new shaders to disk on a worker thread, so a player that is
    // killed or crashes keeps what was compiled; does nothing while a write
    // is still running or nothing changed. Copying the cache takes
    // milliseconds, writing it more, so only the copy stays on this thread.
    void SaveInBackground() noexcept
    {
        try
        {
            if (!FinishBackgroundSave(0U) || file.empty() || (pl_cache_signature(cache) == saved))
            {
                return;
            }
            auto job{std::make_unique<BackgroundSave>()};
            job->signature = pl_cache_signature(cache);
            if (!Serialize(job->data))
            {
                return;
            }
            job->file = file;
            job->library = library;
            if (!::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                                      reinterpret_cast<LPCWSTR>(&BackgroundSaveThread),
                                      &job->module))
            {
                return;
            }
            BackgroundSave* const handed{job.get()};
            const HANDLE thread{::CreateThread(nullptr, 0, BackgroundSaveThread, handed, 0, nullptr)};
            if (!thread)
            {
                ::FreeLibrary(job->module);
                return;
            }
            writer = thread;
            writing = std::move(job);
        }
        catch (...)
        {
        }
    }
};
