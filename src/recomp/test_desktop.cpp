// LM_DESKTOP=<n> (testing, Windows): the game's window is moved to virtual desktop n (1 = the first),
// so automated runs stay off the desktop the user is working on (2026-12-02: the user works on desktop
// 2 while tests run). Combine with LM_OFFSCREEN=1. The desktops' ids, in order, are in the registry
// (Explorer\VirtualDesktops\VirtualDesktopIDs, 16 bytes each); IVirtualDesktopManager moves a window
// the calling process owns.
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shobjidl.h>
#include <SDL3/SDL_properties.h>
#include <SDL3/SDL_video.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "advapi32.lib")

namespace recomp {

void moveToTestDesktop(SDL_Window* w) {
    const char* want = std::getenv("LM_DESKTOP");
    if (!want || !w) return;
    const int n = std::atoi(want);
    if (n < 1) return;
    BYTE ids[16 * 64];
    DWORD size = sizeof(ids);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\VirtualDesktops", L"VirtualDesktopIDs", RRF_RT_REG_BINARY, nullptr,
                     ids, &size) != ERROR_SUCCESS ||
        size < DWORD(16 * n)) {
        std::printf("[desktop] no virtual desktop %d\n", n);
        return;
    }
    GUID id;
    std::memcpy(&id, ids + 16 * (n - 1), sizeof(id));
    HWND hwnd = HWND(SDL_GetPointerProperty(SDL_GetWindowProperties(w), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
    if (!hwnd) return;
    const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    IVirtualDesktopManager* vdm = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_VirtualDesktopManager, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&vdm));
    if (SUCCEEDED(hr)) {
        hr = vdm->MoveWindowToDesktop(hwnd, id);
        vdm->Release();
    }
    std::printf("[desktop] window moved to virtual desktop %d: %s (0x%08lX)\n", n, SUCCEEDED(hr) ? "ok" : "failed", static_cast<unsigned long>(hr));
    if (SUCCEEDED(init)) CoUninitialize();
}
}  // namespace recomp
#else
struct SDL_Window;
namespace recomp {
void moveToTestDesktop(SDL_Window*) {}
}  // namespace recomp
#endif
