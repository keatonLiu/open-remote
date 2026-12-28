#include "privacy_screen.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <condition_variable>
#include <mutex>
#include <thread>

#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x00000011
#endif

namespace openremote {

struct PrivacyScreenController::Impl {
    std::thread ui_thread;
    std::mutex mtx;
    std::condition_variable cv;
    HWND hwnd = nullptr;
    DWORD thread_id = 0;
    bool ready = false;
    bool affinity_ok = false;

    static LRESULT CALLBACK WndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
        if (msg == WM_PAINT) {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(h, &ps);
            RECT rc{};
            GetClientRect(h, &rc);
            HBRUSH bg = CreateSolidBrush(RGB(6, 9, 14));
            FillRect(hdc, &rc, bg);
            DeleteObject(bg);

            SetBkMode(hdc, TRANSPARENT);
            SetTextColor(hdc, RGB(90, 115, 140));
            HFONT font = CreateFontW(26, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                     DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                     CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei UI");
            HGDIOBJ old = SelectObject(hdc, font);
            const wchar_t* text = L"OpenRemote 隐私屏保护已开启\n物理屏幕已隐藏，远程控制不受影响";
            DrawTextW(hdc, text, -1, &rc, DT_CENTER | DT_VCENTER | DT_WORDBREAK);
            SelectObject(hdc, old);
            DeleteObject(font);
            EndPaint(h, &ps);
            return 0;
        }
        if (msg == WM_ERASEBKGND) {
            return 1;
        }
        if (msg == WM_DESTROY) {
            PostQuitMessage(0);
            return 0;
        }
        return DefWindowProcW(h, msg, wp, lp);
    }

    void StopWindow() {
        if (thread_id != 0) {
            if (hwnd) PostMessageW(hwnd, WM_CLOSE, 0, 0);
            else PostThreadMessageW(thread_id, WM_QUIT, 0, 0);
        }
        if (ui_thread.joinable()) {
            ui_thread.join();
        }
        hwnd = nullptr;
        thread_id = 0;
        ready = false;
        affinity_ok = false;
    }

    bool StartWindow() {
        StopWindow();
        ready = false;
        affinity_ok = false;

        ui_thread = std::thread([this]() {
            static const wchar_t* kClassName = L"OpenRemotePrivacyScreenOverlayWnd";
            WNDCLASSEXW wc{};
            wc.cbSize = sizeof(wc);
            wc.lpfnWndProc = &Impl::WndProc;
            wc.hInstance = GetModuleHandleW(nullptr);
            wc.lpszClassName = kClassName;
            RegisterClassExW(&wc);

            int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
            int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
            int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
            int vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
            if (vw <= 0 || vh <= 0) {
                vx = 0; vy = 0;
                vw = GetSystemMetrics(SM_CXSCREEN);
                vh = GetSystemMetrics(SM_CYSCREEN);
            }

            DWORD ex = WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT | WS_EX_LAYERED | WS_EX_NOACTIVATE;
            HWND h = CreateWindowExW(ex, kClassName, L"OpenRemotePrivacyScreen",
                                     WS_POPUP, vx, vy, vw, vh,
                                     nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
            bool aff = false;
            if (h) {
                SetLayeredWindowAttributes(h, 0, 255, LWA_ALPHA);
                // Exclude overlay from DXGI/WGC/GDI screen capture (Windows 10 2004+)
                aff = (SetWindowDisplayAffinity(h, WDA_EXCLUDEFROMCAPTURE) != FALSE);
                if (aff) {
                    ShowWindow(h, SW_SHOWNOACTIVATE);
                    SetWindowPos(h, HWND_TOPMOST, vx, vy, vw, vh,
                                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
                    UpdateWindow(h);
                } else {
                    DestroyWindow(h);
                    h = nullptr;
                }
            }

            {
                std::lock_guard<std::mutex> lk(mtx);
                hwnd = h;
                thread_id = GetCurrentThreadId();
                affinity_ok = aff;
                ready = true;
            }
            cv.notify_all();

            if (!h) return;

            MSG msg{};
            while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        });

        std::unique_lock<std::mutex> lk(mtx);
        cv.wait(lk, [this]() { return ready; });
        if (!affinity_ok) {
            lk.unlock();
            StopWindow();
            return false;
        }
        return true;
    }
};

PrivacyScreenController::PrivacyScreenController() : impl_(new Impl()) {}

PrivacyScreenController::~PrivacyScreenController() {
    SetEnabled(false);
    delete impl_;
}

bool PrivacyScreenController::SetEnabled(bool enable) {
    if (enable == enabled_.load()) return true;
    if (enable) {
        if (impl_->StartWindow()) {
            enabled_.store(true);
            supported_ = true;
            return true;
        }
        supported_ = false;
        enabled_.store(false);
        return false;
    } else {
        impl_->StopWindow();
        enabled_.store(false);
        return true;
    }
}

} // namespace openremote
