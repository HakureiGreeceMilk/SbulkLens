// 程序入口：初始化 DPI 感知和各运行库，解析 --scan 启动参数后进入消息循环。
#include "main_window.h"
#include "commands.h"
#include <windows.h>
#include <commctrl.h>
#include <objidl.h>
#include <gdiplus.h>
#include <shellapi.h>
#include <objbase.h>
#include <string>
#include <vector>

// 下载来的 exe 会带 Zone.Identifier 备用流；用户点过“确定”运行后，顺手清掉自己的标记，
// 以后从桌面或其他目录启动不再重复弹 Windows 的 Internet 安全提示。
static void ClearOwnZoneIdentifier() {
    std::vector<wchar_t> buf(1024);
    for (;;) {
        DWORD n = GetModuleFileNameW(NULL, &buf[0], (DWORD)buf.size());
        if (n == 0) return;
        if (n < buf.size() - 1) {
            std::wstring path(&buf[0], n);
            DeleteFileW((path + L":Zone.Identifier").c_str());
            return;
        }
        buf.resize(buf.size() * 2);
    }
}

// 动态取 SetProcessDpiAwarenessContext，旧系统没有该导出时退回 SetProcessDPIAware。
static void EnableSystemDpiAwareness() {
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32) {
        typedef BOOL(WINAPI* SetProcessDpiAwarenessContextFn)(HANDLE);
        SetProcessDpiAwarenessContextFn fn = (SetProcessDpiAwarenessContextFn)GetProcAddress(user32, "SetProcessDpiAwarenessContext");
        if (fn) {
            if (fn((HANDLE)-2)) return; // DPI_AWARENESS_CONTEXT_SYSTEM_AWARE
        }
        typedef BOOL(WINAPI* SetProcessDPIAwareFn)();
        SetProcessDPIAwareFn fn2 = (SetProcessDPIAwareFn)GetProcAddress(user32, "SetProcessDPIAware");
        if (fn2) fn2();
    }
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int nCmdShow) {
    ClearOwnZoneIdentifier();
    // 初始化顺序：DPI 感知要在建窗前设好，COM 供文件对话框，Common Controls 供树控件，GDI+ 供自绘。
    EnableSystemDpiAwareness();
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    INITCOMMONCONTROLSEX icc;
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_TREEVIEW_CLASSES | ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES;
    InitCommonControlsEx(&icc);

    Gdiplus::GdiplusStartupInput gi;
    ULONG_PTR gdipToken = 0;
    if (Gdiplus::GdiplusStartup(&gdipToken, &gi, NULL) != Gdiplus::Ok) {
        MessageBoxW(NULL, L"GDI+ 初始化失败，SbulkLens 无法启动。", L"SbulkLens", MB_OK | MB_ICONERROR);
        CoUninitialize();
        return 1;
    }

    std::wstring autoScanPath;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv) {
        for (int i = 1; i + 1 < argc; ++i) {
            if (wcscmp(argv[i], L"--scan") == 0) {
                autoScanPath = argv[i + 1];
                break;
            }
        }
        LocalFree(argv);
    }

    int result = 0;
    {
        sr::MainWindow window(hInstance);
        if (!window.Create(nCmdShow)) {
            MessageBoxW(NULL, L"无法创建 SbulkLens 主窗口。", L"SbulkLens", MB_OK | MB_ICONERROR);
            result = 2;
        } else {
            if (!autoScanPath.empty()) window.AutoScanFolder(autoScanPath);
            // 快捷键复用菜单命令 ID，TranslateAcceleratorW 产生的 WM_COMMAND 走菜单同一套处理。
            ACCEL accels[] = {
                { FVIRTKEY, VK_F5, sr::MENU_SCAN_REFRESH },
                { FVIRTKEY | FCONTROL, 'F', sr::MENU_SCAN_FILTER },
                { FVIRTKEY, VK_ESCAPE, sr::MENU_SCAN_CANCEL },
                { FVIRTKEY, VK_BACK, sr::MENU_VIEW_UP },
                { FVIRTKEY | FALT, VK_LEFT, sr::MENU_VIEW_BACK },
                { FVIRTKEY | FCONTROL, 'O', sr::MENU_FILE_ADDFOLDER },
                { FVIRTKEY | FCONTROL, 'S', sr::MENU_FILE_SNAPSHOT_SAVE },
                { FVIRTKEY, VK_F1, sr::MENU_HELP_USAGE }
            };
            HACCEL accel = CreateAcceleratorTableW(accels, (int)(sizeof(accels) / sizeof(accels[0])));
            MSG msg;
            while (GetMessageW(&msg, NULL, 0, 0) > 0) {
                if (accel && TranslateAcceleratorW(window.hwnd(), accel, &msg)) continue;
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            if (accel) DestroyAcceleratorTable(accel);
        }
    }
    Gdiplus::GdiplusShutdown(gdipToken);
    CoUninitialize();
    return result;
}
