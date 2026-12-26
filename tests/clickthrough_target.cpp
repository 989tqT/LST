#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdio>

// separate-process target window to verify cross-process click-through delivery
static int g_clicks = 0;

static LRESULT CALLBACK Proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_LBUTTONDOWN) {
        ++g_clicks;
        printf("CLICK_RECEIVED=%d\n", g_clicks);
        fflush(stdout);
        return 0;
    }
    if (m == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        HBRUSH br = CreateSolidBrush(RGB(250, 250, 252));
        FillRect(dc, &ps.rcPaint, br);
        DeleteObject(br);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(20, 22, 26));
        const wchar_t* txt = L"Display Settings\nSelect target language and glass opacity.";
        RECT rc{ 24, 56, 460, 220 };
        DrawTextW(dc, txt, -1, &rc, DT_LEFT | DT_WORDBREAK);
        EndPaint(h, &ps);
        return 0;
    }
    if (m == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcW(h, m, w, l);
}

int main() {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    WNDCLASSW wc{}; wc.lpfnWndProc = Proc; wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"LSTClickTarget";
    RegisterClassW(&wc);
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"LST Click Target",
                                WS_POPUP | WS_VISIBLE, 150, 150, 480, 280,
                                nullptr, nullptr, wc.hInstance, nullptr);
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);
    printf("READY hwnd=0x%p\n", hwnd);
    fflush(stdout);

    SetTimer(hwnd, 1, 12000, [](HWND h, UINT, UINT_PTR, DWORD) { PostQuitMessage(0); });
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    printf("FINAL_CLICKS=%d\n", g_clicks);
    fflush(stdout);
    return 0;
}
