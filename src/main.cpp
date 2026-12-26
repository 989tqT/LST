#include "app.hpp"
#include <commctrl.h>
#include <cstring>

int WINAPI WinMain(HINSTANCE hInst, HINSTANCE, LPSTR lpCmdLine, int) {
    // prevent duplicate tray instances
    HANDLE mtx = CreateMutexW(nullptr, TRUE, L"Local\\LST_LiveScreenTranslate_SingleInstance");
    if (mtx && GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(mtx);
        return 0;
    }
    INITCOMMONCONTROLSEX icc{ sizeof(icc), ICC_BAR_CLASSES };
    InitCommonControlsEx(&icc);

    bool start_bubble = (lpCmdLine && strstr(lpCmdLine, "--bubble") != nullptr);

    lst::LstApp app;
    if (!app.Init(hInst, start_bubble)) {
        MessageBoxW(nullptr, L"Failed to initialize LST DirectComposition/D3D11 engine.", L"LST", MB_ICONERROR);
        if (mtx) CloseHandle(mtx);
        return 1;
    }
    int rc = app.Run();
    app.Shutdown();
    if (mtx) CloseHandle(mtx);
    return rc;
}
