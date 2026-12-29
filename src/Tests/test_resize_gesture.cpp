// Move/size gesture: start, client-size change, quiet period and end message.

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "Renderer/ResizeGesture.h"

#include <cstdio>
#include <stdexcept>

static int ended{0};

static void Check(const bool ok, const char* const text)
{
    if (!ok)
    {
        throw std::runtime_error(text);
    }
}

static LRESULT CALLBACK Video(const HWND hwnd, const UINT msg, const WPARAM w, const LPARAM l)
{
    if (msg == WM_CREATE)
    {
        ResizeGesture::Attach(hwnd);
    }
    if (msg == WM_NCDESTROY)
    {
        ResizeGesture::Detach(hwnd);
    }
    if (msg == ResizeGesture::EndMessage)
    {
        ++ended;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, w, l);
}

static void Pump()
{
    const auto end{::GetTickCount64() + 150};
    do
    {
        MSG msg;
        while (::PeekMessageW(&msg, nullptr, 0U, 0U, PM_REMOVE))
        {
            ::TranslateMessage(&msg);
            ::DispatchMessageW(&msg);
        }
        ::MsgWaitForMultipleObjects(0, nullptr, FALSE, 10, QS_ALLINPUT);
    } while (::GetTickCount64() < end);
}

template <class Ready> static void WaitUntil(Ready ready, const char* const text)
{
    const auto deadline{::GetTickCount64() + 1000};
    while (!ready())
    {
        Pump();
        Check(::GetTickCount64() < deadline, text);
    }
}

int main()
{
    try
    {
        WNDCLASSW cls{};
        cls.lpfnWndProc = Video;
        cls.hInstance = ::GetModuleHandleW(nullptr);
        cls.lpszClassName = L"FrankyResizeGestureTest";
        Check(::RegisterClassW(&cls) != 0, "register test video");
        const HWND host{::CreateWindowW(
            L"STATIC", L"host", WS_OVERLAPPEDWINDOW, 20, 20, 240, 200, nullptr, nullptr, cls.hInstance, nullptr)};
        const HWND video{::CreateWindowW(
            cls.lpszClassName, L"video", WS_CHILD | WS_VISIBLE, 0, 0, 120, 80, host, nullptr, cls.hInstance, nullptr)};
        Check(host && video && ResizeGesture::hook && (ResizeGesture::windows.size() == 1U), "hook attached");
        ResizeGesture::Attach(video);
        Check(ResizeGesture::windows.size() == 1U, "duplicate attachment ignored");
        ::ShowWindow(host, SW_SHOWNOACTIVATE);
        Pump();

        ::NotifyWinEvent(EVENT_SYSTEM_MOVESIZESTART, host, OBJID_WINDOW, CHILDID_SELF);
        Pump();
        Check(!ResizeGesture::Resizing(video), "a move with the same client size is not a resize");
        Check(::SetWindowPos(video, nullptr, 0, 0, 160, 90, SWP_NOMOVE | SWP_NOACTIVATE | SWP_NOZORDER),
              "resize video");
        WaitUntil([&] { return ResizeGesture::Resizing(video); }, "client-size change starts the gesture");
        Check(ResizeGesture::Remaining(video) <= ResizeGesture::QuietMilliseconds, "quiet period starts");
        Check(!ResizeGesture::Resizing(video), "the same size is reported once");
        ::Sleep(ResizeGesture::QuietMilliseconds + 20U);
        Check(ResizeGesture::Remaining(video) == 0U, "quiet period ends");

        ::NotifyWinEvent(EVENT_SYSTEM_MOVESIZEEND, host, OBJID_WINDOW, CHILDID_SELF);
        WaitUntil([&] { return ended == 1; }, "move/size end posts the renderer message");
        Check(!ResizeGesture::Resizing(video), "gesture ends");

        ::DestroyWindow(video);
        Check(!ResizeGesture::hook && ResizeGesture::windows.empty(), "destroy removes the hook");
        ::DestroyWindow(host);
        Check(::UnregisterClassW(cls.lpszClassName, cls.hInstance), "class unload");
        std::puts("PASS resize gesture: start, size change, quiet period, end message, teardown");
        return 0;
    }
    catch (std::exception& error)
    {
        std::printf("FAIL resize gesture: %s\n", error.what());
        return 1;
    }
}
