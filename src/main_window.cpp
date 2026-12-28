// 主窗口逻辑：扫描流程、范围与缩放、导出命令、Shell 打开与回收站操作。
#include "main_window.h"
#include "snapshot.h"
#include "export.h"
#include "theme.h"
#include "commands.h"

#include <shobjidl.h>
#include <shlobj.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <uxtheme.h>
#include <commdlg.h>
#include <windowsx.h>
#include <algorithm>
#include <cstdio>
#include <cwchar>
#include <vector>

// 旧版 SDK 头文件缺这些常量，补一下保证能编译。
#ifndef TVS_EX_DOUBLEBUFFER
#define TVS_EX_DOUBLEBUFFER 0x0004
#endif
#ifndef TVM_SETEXTENDEDSTYLE
#define TVM_SETEXTENDEDSTYLE (0x1100 + 44)
#endif

#ifndef FOFX_RECYCLEONDELETE
#define FOFX_RECYCLEONDELETE 0x00080000
#endif

namespace sr {

namespace {

const wchar_t* kMainClass = L"SbulkLensMainWindow";
const UINT_PTR kScanTimerId = 1;
const int kTreeControlId = 301;

std::wstring SanitizeFileName(const std::wstring& s) {
    std::wstring out;
    for (size_t i = 0; i < s.size(); ++i) {
        wchar_t c = s[i];
        if (c == L'\\' || c == L'/' || c == L':' || c == L'*' || c == L'?' || c == L'"' || c == L'<' || c == L'>' || c == L'|') c = L'_';
        else if (c == L'\r' || c == L'\n' || c == L'\t') c = L' ';
        out.push_back(c);
    }
    if (out.empty()) out = L"spacerap";
    if (out.size() > 40) out = out.substr(0, 40);
    return out;
}

std::wstring FormatHResult(HRESULT hr) {
    wchar_t buf[64];
    swprintf(buf, 64, L"0x%08lX", (unsigned long)hr);
    return buf;
}

// 回收站只对本地固定盘/可移动盘有效，网络映射路径不能安全回收。
bool IsLocalRecyclable(const std::wstring& path) {
    VolumeInfo v = QueryVolumeInfo(path);
    return v.driveType == DRIVE_FIXED || v.driveType == DRIVE_REMOVABLE;
}

bool RecycleToBin(const std::wstring& path, std::wstring* errorOut) {
    if (!IsLocalRecyclable(path)) {
        if (errorOut) *errorOut = L"仅支持将本地磁盘上的项目移到回收站；网络路径等项目不支持安全回收。";
        return false;
    }
    // 动态取 SHCreateItemFromParsingName，兼容没有该导出的旧系统。
    typedef HRESULT(WINAPI* SHCreateItemFromParsingNameFn)(PCWSTR, IBindCtx*, REFIID, void**);
    HMODULE shell = GetModuleHandleW(L"shell32.dll");
    SHCreateItemFromParsingNameFn createItem = shell ? (SHCreateItemFromParsingNameFn)GetProcAddress(shell, "SHCreateItemFromParsingName") : NULL;
    if (!createItem) {
        if (errorOut) *errorOut = L"当前系统的 Shell 不支持安全回收站操作，未执行删除。";
        return false;
    }
    IShellItem* item = NULL;
    HRESULT hr = createItem(path.c_str(), NULL, IID_IShellItem, (void**)&item);
    if (FAILED(hr) || !item) {
        if (errorOut) *errorOut = L"无法访问该项目（可能已被移动或删除）：" + FormatHResult(hr);
        return false;
    }
    IFileOperation* op = NULL;
    hr = CoCreateInstance(CLSID_FileOperation, NULL, CLSCTX_ALL, IID_IFileOperation, (void**)&op);
    if (FAILED(hr) || !op) {
        item->Release();
        if (errorOut) *errorOut = L"无法创建回收站操作：" + FormatHResult(hr);
        return false;
    }
    DWORD flags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI | FOFX_RECYCLEONDELETE;
    op->SetOperationFlags(flags);
    // DeleteItem 只是入队，PerformOperations 才真正执行。
    hr = op->DeleteItem(item, NULL);
    if (SUCCEEDED(hr)) hr = op->PerformOperations();
    BOOL aborted = FALSE;
    if (SUCCEEDED(hr)) op->GetAnyOperationsAborted(&aborted);
    op->Release();
    item->Release();
    if (FAILED(hr) || aborted) {
        if (errorOut) *errorOut = L"移到回收站失败。该项目可能已被占用、权限不足，或回收站不可用（不会永久删除）。 " + FormatHResult(hr);
        return false;
    }
    return true;
}

// 沙箱工作区里构建的 exe 可能继承 Low Mandatory Level，低完整性进程用 ShellExecute 激活会失败，
// 直接起 explorer.exe 还会在 DLL 初始化时崩（0xC0000142）。这里检测到就跳过外部打开，改走应用内回退。
bool IsProcessLowIntegrity() {
    static int cached = -1;
    if (cached >= 0) return cached == 1;
    cached = 0;
    HANDLE tok = NULL;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) {
        DWORD needed = 0;
        GetTokenInformation(tok, TokenIntegrityLevel, NULL, 0, &needed);
        if (needed > 0) {
            std::vector<unsigned char> buf((size_t)needed);
            if (GetTokenInformation(tok, TokenIntegrityLevel, &buf[0], needed, &needed)) {
                TOKEN_MANDATORY_LABEL* ml = (TOKEN_MANDATORY_LABEL*)&buf[0];
                DWORD cnt = *GetSidSubAuthorityCount(ml->Label.Sid);
                if (cnt > 0) {
                    DWORD rid = *GetSidSubAuthority(ml->Label.Sid, cnt - 1);
                    if (rid < SECURITY_MANDATORY_MEDIUM_RID) cached = 1;
                }
            }
        }
        CloseHandle(tok);
    }
    return cached == 1;
}

// 令牌受限时 Shell 激活可能被拒，直接起 explorer.exe 也可能 DLL 初始化失败（0xC0000142）。
// 这里只负责 explorer.exe 这条路径，失败后由调用方回退到应用内定位。
bool StartExplorerArgs(HWND owner, const std::wstring& args, DWORD* errorOut) {
    if (errorOut) *errorOut = 0;
    if (IsProcessLowIntegrity()) {
        if (errorOut) *errorOut = ERROR_ACCESS_DENIED;
        return false;
    }
    (void)owner;
    wchar_t winDir[MAX_PATH + 1];
    UINT n = GetWindowsDirectoryW(winDir, MAX_PATH);
    std::wstring exe;
    if (n > 0 && n <= MAX_PATH) exe = std::wstring(winDir) + L"\\explorer.exe";
    if (exe.empty()) return false;
    std::wstring cmd = L"\"" + exe + L"\" " + args;
    std::vector<wchar_t> buf(cmd.begin(), cmd.end());
    buf.push_back(L'\0');
    STARTUPINFOW si;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_SHOWNORMAL;
    PROCESS_INFORMATION pi;
    ZeroMemory(&pi, sizeof(pi));
    BOOL ok = CreateProcessW(exe.c_str(), &buf[0], NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi);
    if (!ok) {
        if (errorOut) *errorOut = GetLastError();
        return false;
    }
    // explorer.exe 把请求转交给已运行的 shell 后会很快以 0 退出；600ms 内非零退出
    // （如 0xC0000142）说明启动失败，交给调用方回退。
    DWORD wait = WaitForSingleObject(pi.hProcess, 600);
    DWORD exitCode = 0;
    if (wait == WAIT_OBJECT_0) GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    if (wait == WAIT_OBJECT_0 && exitCode != 0) {
        if (errorOut) *errorOut = exitCode;
        return false;
    }
    return true;
}

// 存在性检查用扩展路径，超长路径也能访问。
bool PathExistsForShell(const std::wstring& path) {
    return GetFileAttributesW(ToExtendedPath(path).c_str()) != INVALID_FILE_ATTRIBUTES;
}

std::wstring ExpandAssociationCommand(const std::wstring& tmpl, const std::wstring& path) {
    std::wstring dir = ParentPath(path);
    std::wstring quotedPath = L"\"" + path + L"\"";
    std::wstring quotedDir = L"\"" + dir + L"\"";
    std::wstring out;
    out.reserve(tmpl.size() + path.size() + 8);
    // 关联命令里的 %1/%L/%D/%* 自己展开；%2..%9 丢弃，避免把多余参数拼进命令行。
    for (size_t i = 0; i < tmpl.size(); ++i) {
        if (tmpl[i] == L'%' && i + 1 < tmpl.size()) {
            wchar_t c = tmpl[i + 1];
            bool alreadyQuoted = (i > 0 && tmpl[i - 1] == L'"' && i + 2 < tmpl.size() && tmpl[i + 2] == L'"');
            if (c == L'1' || c == L'L' || c == L'l' || c == L'*') {
                out += alreadyQuoted ? path : quotedPath;
                ++i;
                continue;
            }
            if (c == L'D' || c == L'd') {
                out += alreadyQuoted ? dir : quotedDir;
                ++i;
                continue;
            }
            if (c >= L'2' && c <= L'9') { ++i; continue; }
            if (c == L'%') { out += L'%'; ++i; continue; }
        }
        out += tmpl[i];
    }
    return out;
}

bool OpenFileWithAssociation(const std::wstring& path, DWORD* errorOut) {
    if (errorOut) *errorOut = 0;
    const wchar_t* ext = PathFindExtensionW(path.c_str());
    if (!ext || !*ext) return false;
    DWORD len = 0;
    HRESULT hr = AssocQueryStringW(ASSOCF_NOTRUNCATE | ASSOCF_INIT_IGNOREUNKNOWN, ASSOCSTR_COMMAND, ext, L"open", NULL, &len);
    if (FAILED(hr) || len == 0) return false;
    std::vector<wchar_t> cmdBuf((size_t)len + 1, L'\0');
    DWORD len2 = len + 1;
    hr = AssocQueryStringW(ASSOCF_NOTRUNCATE | ASSOCF_INIT_IGNOREUNKNOWN, ASSOCSTR_COMMAND, ext, L"open", &cmdBuf[0], &len2);
    if (FAILED(hr) || cmdBuf[0] == L'\0') return false;
    std::wstring commandLine = ExpandAssociationCommand(std::wstring(&cmdBuf[0]), path);
    if (commandLine.empty()) return false;
    std::vector<wchar_t> buf(commandLine.begin(), commandLine.end());
    buf.push_back(L'\0');
    STARTUPINFOW si;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_SHOWNORMAL;
    PROCESS_INFORMATION pi;
    ZeroMemory(&pi, sizeof(pi));
    std::wstring workDir = ParentPath(path);
    BOOL ok = CreateProcessW(NULL, &buf[0], NULL, NULL, FALSE, 0, NULL, workDir.empty() ? NULL : workDir.c_str(), &si, &pi);
    if (!ok) {
        if (errorOut) *errorOut = GetLastError();
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

bool OpenPathRobust(HWND owner, const std::wstring& path, bool isDir, DWORD* errorOut) {
    if (errorOut) *errorOut = 0;
    bool lowIntegrity = IsProcessLowIntegrity();
    DWORD shellErr = ERROR_ACCESS_DENIED;
    // 低完整性进程走 Shell 激活必失败，跳过以免触发 explorer.exe 启动崩溃。
    if (!lowIntegrity) {
        // 常规路径：交给 shell 用关联程序打开文件，或用资源管理器打开目录。
        SHELLEXECUTEINFOW sei;
        ZeroMemory(&sei, sizeof(sei));
        sei.cbSize = sizeof(sei);
        sei.fMask = SEE_MASK_FLAG_NO_UI | SEE_MASK_NOASYNC;
        sei.hwnd = owner;
        sei.lpVerb = L"open";
        sei.lpFile = path.c_str();
        sei.nShow = SW_SHOWNORMAL;
        if (ShellExecuteExW(&sei)) return true;
        shellErr = GetLastError();
    }
    // Shell 激活被令牌拒绝时，直接解析注册的 "open" 命令启动。
    DWORD assocErr = 0;
    if (!isDir && OpenFileWithAssociation(path, &assocErr)) return true;
    // 目录，或前面都失败时，让 Explorer 直接打开路径。
    std::wstring args = IsDriveRoot(path) ? path : (L"\"" + path + L"\"");
    DWORD explorerErr = 0;
    if (StartExplorerArgs(owner, args, &explorerErr)) return true;
    if (errorOut) *errorOut = explorerErr ? explorerErr : (assocErr ? assocErr : shellErr);
    return false;
}

bool RevealWithShell(HWND owner, const std::wstring& path, DWORD* errorOut) {
    if (errorOut) *errorOut = 0;
    if (IsProcessLowIntegrity()) {
        if (errorOut) *errorOut = ERROR_ACCESS_DENIED;
        return false;
    }
    if (IsDriveRoot(path)) {
        DWORD err = 0;
        if (StartExplorerArgs(owner, path, &err)) return true;
        if (errorOut) *errorOut = err;
        return false;
    }
    // 首选让 shell 打开父目录并选中该项。
    typedef HRESULT(WINAPI* SHParseDisplayNameFn)(PCWSTR, IBindCtx*, PIDLIST_ABSOLUTE*, SFGAOF, SFGAOF*);
    typedef HRESULT(WINAPI* SHOpenFolderAndSelectItemsFn)(PCIDLIST_ABSOLUTE, UINT, PCUITEMID_CHILD_ARRAY, DWORD);
    HMODULE shell = GetModuleHandleW(L"shell32.dll");
    SHParseDisplayNameFn parseFn = shell ? (SHParseDisplayNameFn)GetProcAddress(shell, "SHParseDisplayName") : NULL;
    SHOpenFolderAndSelectItemsFn openFn = shell ? (SHOpenFolderAndSelectItemsFn)GetProcAddress(shell, "SHOpenFolderAndSelectItems") : NULL;
    if (parseFn && openFn) {
        PIDLIST_ABSOLUTE pidl = NULL;
        if (SUCCEEDED(parseFn(path.c_str(), NULL, &pidl, 0, NULL)) && pidl) {
            HRESULT hr = openFn(pidl, 0, NULL, 0);
            CoTaskMemFree(pidl);
            if (SUCCEEDED(hr)) return true;
        }
    }
    // shell API 不可用时回退到 explorer.exe /select。
    std::wstring args = L"/select,\"" + path + L"\"";
    DWORD err = 0;
    if (StartExplorerArgs(owner, args, &err)) return true;
    if (errorOut) *errorOut = err;
    return false;
}

bool ShowShellProperties(HWND owner, const std::wstring& path) {
    // SHObjectProperties 走独立的属性表路径，ShellExecuteEx 的 "properties"
    // 被策略或令牌拒绝时仍然可用。
    typedef BOOL(WINAPI* SHObjectPropertiesFn)(HWND, DWORD, PCWSTR, PCWSTR);
    HMODULE shell = GetModuleHandleW(L"shell32.dll");
    SHObjectPropertiesFn fn = shell ? (SHObjectPropertiesFn)GetProcAddress(shell, "SHObjectProperties") : NULL;
    const DWORD kShopFilePath = 2; // SHOP_FILEPATH
    if (fn && fn(owner, kShopFilePath, path.c_str(), NULL)) return true;
    SHELLEXECUTEINFOW sei;
    ZeroMemory(&sei, sizeof(sei));
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_INVOKEIDLIST;
    sei.hwnd = owner;
    sei.lpVerb = L"properties";
    sei.lpFile = path.c_str();
    sei.nShow = SW_SHOWNORMAL;
    return ShellExecuteExW(&sei) != FALSE;
}

HFONT CreateControlFont(float px, bool bold) {
    LOGFONTW lf;
    ZeroMemory(&lf, sizeof(lf));
    lf.lfHeight = -(int)px;
    lf.lfWeight = bold ? FW_SEMIBOLD : FW_NORMAL;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfQuality = CLEARTYPE_QUALITY;
    wcscpy(lf.lfFaceName, L"Microsoft YaHei UI");
    return CreateFontIndirectW(&lf);
}

} // namespace

MainWindow::MainWindow(HINSTANCE instance)
    : m_instance(instance), m_hwnd(NULL), m_tree(NULL), m_screenDC(NULL), m_scale(1.0f), m_fontTree(NULL),
      m_dpi(96), m_phase(PHASE_IDLE), m_useLogical(true), m_threadCount(4), m_maxNodes(0), m_displayMaxChildren(0),
      m_zoomRoot(0), m_hoverScene(-1), m_selectedScene(-1), m_selectedView(-1), m_sourceForceVirtual(false),
      m_rangeKind(RANGE_DRIVE), m_treeSyncing(false), m_treeHoverTracking(false),
      m_toolbarH(62), m_statusH(34), m_treeHeaderH(32), m_topHeaderH(32), m_topRows(0),
      m_mainTracking(false), m_clientW(0), m_clientH(0), m_menu(NULL), m_iconBig(NULL), m_iconSmall(NULL) {
    HDC screen = GetDC(NULL);
    int dpi = screen ? GetDeviceCaps(screen, LOGPIXELSX) : 96;
    if (screen) ReleaseDC(NULL, screen);
    if (dpi < 96) dpi = 96;
    if (dpi > 288) dpi = 288;
    m_dpi = (UINT)dpi;
    m_scale = (float)dpi / 96.0f;
    ZeroMemory(&m_rcNav, sizeof(m_rcNav));
    ZeroMemory(&m_rcTreeCard, sizeof(m_rcTreeCard));
    ZeroMemory(&m_rcTree, sizeof(m_rcTree));
    ZeroMemory(&m_rcTopCard, sizeof(m_rcTopCard));
    ZeroMemory(&m_rcTreemapCard, sizeof(m_rcTreemapCard));
    ZeroMemory(&m_rcSummary, sizeof(m_rcSummary));
    ZeroMemory(&m_rcDetails, sizeof(m_rcDetails));
    ZeroMemory(&m_rcLegend, sizeof(m_rcLegend));
    ZeroMemory(&m_rcBackBtn, sizeof(m_rcBackBtn));
    ZeroMemory(&m_rcUpBtn, sizeof(m_rcUpBtn));
    m_scanner.reset(new Scanner());
}

MainWindow::~MainWindow() {
    if (m_hwnd && IsWindow(m_hwnd)) DestroyWindow(m_hwnd);
    if (m_iconBig) DestroyIcon(m_iconBig);
    if (m_iconSmall) DestroyIcon(m_iconSmall);
    if (m_fontTree) DeleteObject(m_fontTree);
    m_treemap.reset();
    if (m_scanner) {
        m_scanner->Cancel();
        m_scanner->Wait();
        m_scanner.reset();
    }
}

bool MainWindow::Create(int nCmdShow) {
    WNDCLASSEXW wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = &MainWindow::WndProc;
    wc.hInstance = m_instance;
    wc.hIcon = LoadIconW(m_instance, MAKEINTRESOURCEW(101));
    wc.hIconSm = (HICON)LoadImageW(m_instance, MAKEINTRESOURCEW(101), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = NULL;
    wc.lpszClassName = kMainClass;
    if (!RegisterClassExW(&wc)) return false;

    RECT wa;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    RECT rc;
    rc.left = 0; rc.top = 0; rc.right = (LONG)(1440.0f * m_scale + 0.5f); rc.bottom = (LONG)(900.0f * m_scale + 0.5f);
    DWORD style = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;
    AdjustWindowRectEx(&rc, style, TRUE, WS_EX_APPWINDOW);
    int ww = rc.right - rc.left, wh = rc.bottom - rc.top;
    int workW = wa.right - wa.left, workH = wa.bottom - wa.top;
    if (ww > workW) ww = workW;
    if (wh > workH) wh = workH;
    int wx = wa.left + (workW - ww) / 2;
    int wy = wa.top + (workH - wh) / 2;
    m_hwnd = CreateWindowExW(WS_EX_APPWINDOW, kMainClass, L"SbulkLens — 可视化磁盘分析", style,
                             wx, wy, ww, wh, NULL, NULL, m_instance, this);
    if (!m_hwnd) return false;
    ShowWindow(m_hwnd, nCmdShow);
    UpdateWindow(m_hwnd);
    return true;
}

LRESULT CALLBACK MainWindow::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    MainWindow* self = NULL;
    // WM_NCCREATE 时先把 this 存进 GWLP_USERDATA，后面的消息才能分发到 HandleMessage。
    if (msg == WM_NCCREATE) {
        CREATESTRUCTW* cs = (CREATESTRUCTW*)lp;
        self = (MainWindow*)cs->lpCreateParams;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)self);
        if (self) self->m_hwnd = hwnd;
    } else {
        self = (MainWindow*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    }
    if (self) return self->HandleMessage(hwnd, msg, wp, lp);
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void MainWindow::OnCreate() {
    m_iconBig = (HICON)LoadImageW(m_instance, MAKEINTRESOURCEW(101), IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR);
    m_iconSmall = (HICON)LoadImageW(m_instance, MAKEINTRESOURCEW(101), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR);
    m_toolbar.Create(m_hwnd, m_instance, m_scale);
    m_treemap.reset(new TreemapWindow(this));
    m_treemap->Create(m_hwnd, m_instance, m_scale);
    m_tree = CreateWindowExW(0, WC_TREEVIEWW, L"",
                             WS_CHILD | WS_VISIBLE | TVS_HASBUTTONS | TVS_SHOWSELALWAYS | TVS_FULLROWSELECT | TVS_INFOTIP | TVS_NOHSCROLL,
                             0, 0, 10, 10, m_hwnd, (HMENU)(INT_PTR)kTreeControlId, m_instance, NULL);
    if (m_tree) {
        SetWindowTheme(m_tree, L"Explorer", NULL);
        SendMessageW(m_tree, TVM_SETEXTENDEDSTYLE, TVS_EX_DOUBLEBUFFER, TVS_EX_DOUBLEBUFFER);
        m_fontTree = CreateControlFont(13.0f * m_scale, false);
        SendMessageW(m_tree, WM_SETFONT, (WPARAM)m_fontTree, TRUE);
        SendMessageW(m_tree, TVM_SETITEMHEIGHT, (WPARAM)Px(25.0f), 0);
        SendMessageW(m_tree, TVM_SETBKCOLOR, 0, (LPARAM)RGB(255, 255, 255));
        SendMessageW(m_tree, TVM_SETTEXTCOLOR, 0, (LPARAM)RGB(31, 41, 55));
    }
    BuildMenu();
    m_toolbarH = Px(62.0f);
    m_statusH = Px(34.0f);
    m_treeHeaderH = Px(32.0f);
    m_topHeaderH = Px(32.0f);
    m_filter = FilterOptions();
    m_useLogical = true;
    m_threadCount = 4;
    m_maxNodes = 0;
    m_displayMaxChildren = 0;
    RefreshDrives();
    InitDefaultRange();
    m_phase = PHASE_IDLE;
    m_zoomRoot = 0;
    UpdateChrome();
}

void MainWindow::OnDestroy() {
    KillTimer(m_hwnd, kScanTimerId);
    // 先等扫描线程退出再销毁窗口，避免退出过程中还有后台线程在跑。
    if (m_scanner) {
        m_scanner->Cancel();
        m_scanner->Wait();
    }
    m_hwnd = NULL;
    PostQuitMessage(0);
}

LRESULT MainWindow::HandleMessage(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_CREATE:
            OnCreate();
            return 0;
        case WM_DESTROY:
            OnDestroy();
            return 0;
        case WM_SIZE:
            OnSize(LOWORD(lp), HIWORD(lp));
            return 0;
        case WM_GETMINMAXINFO: {
            MINMAXINFO* mmi = (MINMAXINFO*)lp;
            if (mmi) OnGetMinMaxInfo(mmi);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc;
            GetClientRect(hwnd, &rc);
            int w = rc.right - rc.left, h = rc.bottom - rc.top;
            if (w > 0 && h > 0) {
                HDC mem = CreateCompatibleDC(hdc);
                HBITMAP bmp = CreateCompatibleBitmap(hdc, w, h);
                HBITMAP old = (HBITMAP)SelectObject(mem, bmp);
                PaintMain(mem, w, h);
                // 双缓冲画整窗，再把子控件区域排除出裁剪区，避免 BitBlt 盖住 toolbar/treemap/tree。
                int saved = SaveDC(hdc);
                HWND children[3];
                children[0] = m_toolbar.hwnd();
                children[1] = m_treemap ? m_treemap->hwnd() : NULL;
                children[2] = m_tree;
                for (int i = 0; i < 3; ++i) {
                    if (children[i] && IsWindow(children[i]) && IsWindowVisible(children[i])) {
                        RECT cr;
                        GetWindowRect(children[i], &cr);
                        MapWindowPoints(NULL, hwnd, (POINT*)&cr, 2);
                        ExcludeClipRect(hdc, cr.left, cr.top, cr.right, cr.bottom);
                    }
                }
                BitBlt(hdc, 0, 0, w, h, mem, 0, 0, SRCCOPY);
                RestoreDC(hdc, saved);
                SelectObject(mem, old);
                DeleteObject(bmp);
                DeleteDC(mem);
            }
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_TIMER:
            if (wp == kScanTimerId) PollScan();
            return 0;
        case WM_COMMAND:
            OnCommand((int)LOWORD(wp));
            return 0;
        case WM_NOTIFY: {
            NMHDR* hdr = (NMHDR*)lp;
            if (hdr && hdr->hwndFrom == m_tree) {
                if (hdr->code == TVN_SELCHANGEDW) {
                    NMTREEVIEWW* nm = (NMTREEVIEWW*)lp;
                    // 程序内同步选中也会触发 SELCHANGED，用 m_treeSyncing 屏蔽；只响应用户点击/键盘。
                    if (!m_treeSyncing) {
                        int v = (int)nm->itemNew.lParam;
                        if (v >= 0 && v < (int)m_view.nodes.size() && v != m_zoomRoot &&
                            (nm->action & (TVC_BYMOUSE | TVC_BYKEYBOARD))) {
                            SetZoom(v, true);
                        }
                    }
                } else if (hdr->code == TVN_ITEMEXPANDINGW) {
                    NMTREEVIEWW* nm = (NMTREEVIEWW*)lp;
                    if (nm->action == TVE_EXPAND) {
                        int v = (int)nm->itemNew.lParam;
                        if (v >= 0 && v < (int)m_view.nodes.size()) EnsureTreeChildren(v);
                    }
                } else if (hdr->code == TVN_GETINFOTIPW) {
                    NMTVGETINFOTIPW* tip = (NMTVGETINFOTIPW*)lp;
                    if (tip && tip->pszText && tip->cchTextMax > 0) {
                        int v = (int)tip->lParam;
                        std::wstring text;
                        if (m_scan && v >= 0 && v < (int)m_view.nodes.size()) {
                            const Node* n = ViewSourceNode(m_view, *m_scan, v);
                            if (n) {
                                text = n->name + L"\r\n" + n->path + L"\r\n大小: " + FormatBytes(ViewNodeSize(m_view.nodes[(size_t)v], m_useLogical)) +
                                       L"  ·  文件 " + FormatCount(m_view.nodes[(size_t)v].fileCount) + L" 个";
                            }
                        }
                        wcsncpy(tip->pszText, text.c_str(), (size_t)tip->cchTextMax - 1);
                        tip->pszText[tip->cchTextMax - 1] = 0;
                    }
                }
            }
            return 0;
        }
        case WM_MOUSEMOVE:
            OnMainMouseMove(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
            return 0;
        case WM_MOUSELEAVE:
            OnMainMouseLeave();
            return 0;
        case WM_LBUTTONDOWN:
            OnMainLButtonDown(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
            return 0;
        case WM_CLOSE:
            if (IsBusy()) {
                if (!ShowConfirm(L"扫描仍在进行中。确定要取消扫描并退出 SbulkLens 吗？", L"退出 SbulkLens")) return 0;
            }
            DestroyWindow(hwnd);
            return 0;
        case WM_APP_QUERY_STATE:
            switch (m_phase) {
                case PHASE_SCANNING: return 1;
                case PHASE_PAUSED: return 2;
                case PHASE_CANCELLING: return 3;
                default: return 0;
            }
        case WM_APP_AUTOSCAN: {
            if (lp) {
                std::wstring* p = (std::wstring*)lp;
                AutoScanFolder(*p);
                delete p;
            }
            return 0;
        }
        case WM_NCDESTROY:
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

// ------------------------- menu & commands -------------------------

void MainWindow::BuildMenu() {
    m_menu = CreateMenu();
    HMENU file = CreatePopupMenu();
    AppendMenuW(file, MF_STRING, MENU_FILE_ADDFOLDER, L"添加文件夹作为扫描根(&O)...\tCtrl+O");
    AppendMenuW(file, MF_STRING, MENU_FILE_CLEAR_CUSTOM, L"清除自定义扫描根");
    AppendMenuW(file, MF_SEPARATOR, 0, NULL);
    AppendMenuW(file, MF_STRING, MENU_FILE_VIEW_CSV, L"导出当前视图为 CSV...");
    AppendMenuW(file, MF_STRING, MENU_FILE_VIEW_JSON, L"导出当前视图为 JSON...");
    AppendMenuW(file, MF_STRING, MENU_FILE_FULL_CSV, L"导出完整扫描为 CSV...");
    AppendMenuW(file, MF_STRING, MENU_FILE_FULL_JSON, L"导出完整扫描为 JSON...");
    AppendMenuW(file, MF_STRING, MENU_FILE_PNG, L"导出当前 Treemap 为 PNG...");
    AppendMenuW(file, MF_SEPARATOR, 0, NULL);
    AppendMenuW(file, MF_STRING, MENU_FILE_SNAPSHOT_SAVE, L"保存扫描快照...\tCtrl+S");
    AppendMenuW(file, MF_STRING, MENU_FILE_SNAPSHOT_LOAD, L"打开扫描快照...");
    AppendMenuW(file, MF_SEPARATOR, 0, NULL);
    AppendMenuW(file, MF_STRING, MENU_FILE_OPEN_LOGS, L"打开日志文件夹");
    AppendMenuW(file, MF_STRING, MENU_FILE_EXIT, L"退出(&X)");
    AppendMenuW(m_menu, MF_POPUP, (UINT_PTR)file, L"文件(&F)");

    HMENU scan = CreatePopupMenu();
    AppendMenuW(scan, MF_STRING, MENU_SCAN_START, L"开始扫描(&S)");
    AppendMenuW(scan, MF_STRING, MENU_SCAN_PAUSE, L"暂停扫描(&P)");
    AppendMenuW(scan, MF_STRING, MENU_SCAN_CANCEL, L"取消扫描(&C)\tEsc");
    AppendMenuW(scan, MF_STRING, MENU_SCAN_REFRESH, L"刷新 / 重新扫描\tF5");
    AppendMenuW(scan, MF_SEPARATOR, 0, NULL);
    AppendMenuW(scan, MF_STRING, MENU_SCAN_ALL, L"选择所有本地磁盘（汇总）");
    AppendMenuW(scan, MF_STRING, MENU_SCAN_SYSTEM, L"选择系统盘");
    AppendMenuW(scan, MF_SEPARATOR, 0, NULL);
    AppendMenuW(scan, MF_STRING, MENU_SCAN_FILTER, L"过滤与设置...\tCtrl+F");
    AppendMenuW(scan, MF_STRING, MENU_SCAN_CLEAR_FILTER, L"清除过滤");
    AppendMenuW(scan, MF_STRING, MENU_SCAN_TOGGLE_METRIC, L"切换大小口径（逻辑 / 占用空间）");
    AppendMenuW(m_menu, MF_POPUP, (UINT_PTR)scan, L"扫描(&S)");

    HMENU view = CreatePopupMenu();
    AppendMenuW(view, MF_STRING, MENU_VIEW_BACK, L"后退\tAlt+Left");
    AppendMenuW(view, MF_STRING, MENU_VIEW_UP, L"向上一级\tBackspace");
    AppendMenuW(m_menu, MF_POPUP, (UINT_PTR)view, L"视图(&V)");

    HMENU help = CreatePopupMenu();
    AppendMenuW(help, MF_STRING, MENU_HELP_USAGE, L"使用说明\tF1");
    AppendMenuW(help, MF_STRING, MENU_HELP_USAGE + 1000, L"快捷键与过滤语法");
    AppendMenuW(help, MF_STRING, MENU_HELP_ABOUT, L"关于 SbulkLens");
    AppendMenuW(m_menu, MF_POPUP, (UINT_PTR)help, L"帮助(&H)");

    SetMenu(m_hwnd, m_menu);
}

int MainWindow::TranslateMenuCommand(int id) const {
    // 静态菜单项映射到统一命令 ID；动态盘符菜单的 ID 原样返回，由 OnCommand 按偏移处理。
    switch (id) {
        case MENU_FILE_ADDFOLDER: return CMD_ADD_FOLDER;
        case MENU_FILE_CLEAR_CUSTOM: return CMD_CLEAR_CUSTOM;
        case MENU_FILE_VIEW_CSV: return CMD_EXPORT_VIEW_CSV;
        case MENU_FILE_VIEW_JSON: return CMD_EXPORT_VIEW_JSON;
        case MENU_FILE_FULL_CSV: return CMD_EXPORT_FULL_CSV;
        case MENU_FILE_FULL_JSON: return CMD_EXPORT_FULL_JSON;
        case MENU_FILE_PNG: return CMD_EXPORT_PNG;
        case MENU_FILE_SNAPSHOT_SAVE: return CMD_SNAPSHOT_SAVE;
        case MENU_FILE_SNAPSHOT_LOAD: return CMD_SNAPSHOT_LOAD;
        case MENU_FILE_OPEN_LOGS: return CMD_OPEN_LOGS;
        case MENU_FILE_EXIT: return CMD_EXIT;
        case MENU_SCAN_START: return CMD_SCAN;
        case MENU_SCAN_PAUSE: return CMD_PAUSE_TOGGLE;
        case MENU_SCAN_CANCEL: return CMD_CANCEL_SCAN;
        case MENU_SCAN_REFRESH: return CMD_REFRESH;
        case MENU_SCAN_ALL: return CMD_SELECT_ALL;
        case MENU_SCAN_SYSTEM: return CMD_SELECT_SYSTEM;
        case MENU_SCAN_FILTER: return CMD_FILTER_DIALOG;
        case MENU_SCAN_CLEAR_FILTER: return CMD_CLEAR_FILTER;
        case MENU_SCAN_TOGGLE_METRIC: return CMD_TOGGLE_METRIC;
        case MENU_VIEW_BACK: return CMD_ZOOM_BACK;
        case MENU_VIEW_UP: return CMD_ZOOM_UP;
        case MENU_HELP_USAGE: return CMD_HELP;
        case MENU_HELP_ABOUT: return CMD_ABOUT;
        default: return id;
    }
}

void MainWindow::OnCommand(int id) {
    int cmd = TranslateMenuCommand(id);
    if (cmd >= CMD_RANGE_DRIVE_BASE && cmd < CMD_RANGE_DRIVE_BASE + 100) {
        SelectDriveByIndex((size_t)(cmd - CMD_RANGE_DRIVE_BASE));
        return;
    }
    if (id == MENU_HELP_USAGE + 1000) {
        ShowHelp();
        return;
    }
    switch (cmd) {
        case CMD_SCAN: StartScan(false); break;
        case CMD_PAUSE_TOGGLE: TogglePause(); break;
        case CMD_CANCEL_SCAN: CancelScan(); break;
        case CMD_REFRESH: StartScan(true); break;
        case CMD_ADD_FOLDER: AddFolderRoot(); break;
        case CMD_FILTER_DIALOG: ShowFilterSettings(); break;
        case CMD_EXPORT_MENU: ShowExportMenu(); break;
        case CMD_RANGE_SELECT: ShowRangeMenu(); break;
        case CMD_ZOOM_BACK: DoBack(); break;
        case CMD_ZOOM_UP: DoUp(); break;
        case CMD_CLEAR_FILTER: ClearViewFilter(); break;
        case CMD_TOGGLE_METRIC: ToggleMetric(); break;
        case CMD_EXPORT_VIEW_CSV: DoExportView(false); break;
        case CMD_EXPORT_VIEW_JSON: DoExportView(true); break;
        case CMD_EXPORT_FULL_CSV: DoExportFull(false); break;
        case CMD_EXPORT_FULL_JSON: DoExportFull(true); break;
        case CMD_EXPORT_PNG: DoExportPng(); break;
        case CMD_SNAPSHOT_SAVE: DoSnapshotSave(); break;
        case CMD_SNAPSHOT_LOAD: DoSnapshotLoad(); break;
        case CMD_OPEN_LOGS: OpenLogsFolder(); break;
        case CMD_EXIT: PostMessageW(m_hwnd, WM_CLOSE, 0, 0); break;
        case CMD_HELP: ShowHelp(); break;
        case CMD_ABOUT: ShowAbout(); break;
        case CMD_CLEAR_CUSTOM: ClearCustomRoots(); break;
        case CMD_SELECT_ALL: SelectAllDisks(); break;
        case CMD_SELECT_SYSTEM: SelectSystemDrive(); break;
        case CMD_SELECT_CUSTOM: SelectCustomRoots(); break;
        case CMD_OPEN_FILE:
        case CMD_OPEN_IN_EXPLORER:
        case CMD_COPY_PATH:
        case CMD_PROPERTIES:
        case CMD_DELETE_RECYCLE: HandleContextCommand(cmd); break;
        default: break;
    }
}

void MainWindow::ShowInfo(const std::wstring& text, const std::wstring& title, UINT flags) {
    MessageBoxW(m_hwnd, text.c_str(), title.c_str(), flags);
}

bool MainWindow::ShowConfirm(const std::wstring& text, const std::wstring& title) {
    return MessageBoxW(m_hwnd, text.c_str(), title.c_str(), MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES;
}

// ------------------------- ranges -------------------------

void MainWindow::RefreshDrives() {
    m_drives = EnumerateDrives();
    // 盘符变化后如果当前选中的盘不可用，回退到默认范围。
    if (m_rangeKind == RANGE_DRIVE) {
        const DriveInfo* d = FindDrive(m_selectedDrive);
        if (!d || !d->ready) {
            bool anyReady = false;
            for (size_t i = 0; i < m_drives.size(); ++i) if (m_drives[i].ready) { anyReady = true; break; }
            if (anyReady) InitDefaultRange();
        }
    }
}

void MainWindow::InitDefaultRange() {
    // 默认优先系统盘，没有就取第一个就绪盘；已配置的自定义根不覆盖。
    if (m_rangeKind == RANGE_CUSTOM && !m_customRoots.empty()) return;
    std::wstring sys = SystemDrive();
    for (size_t i = 0; i < m_drives.size(); ++i) {
        if (m_drives[i].ready && ToLower(m_drives[i].root) == ToLower(sys)) {
            m_rangeKind = RANGE_DRIVE;
            m_selectedDrive = m_drives[i].root;
            return;
        }
    }
    for (size_t i = 0; i < m_drives.size(); ++i) {
        if (m_drives[i].ready) {
            m_rangeKind = RANGE_DRIVE;
            m_selectedDrive = m_drives[i].root;
            return;
        }
    }
    if (!m_customRoots.empty()) {
        m_rangeKind = RANGE_CUSTOM;
        return;
    }
    m_rangeKind = RANGE_DRIVE;
    m_selectedDrive = sys;
}

const DriveInfo* MainWindow::FindDrive(const std::wstring& root) const {
    std::wstring r = ToLower(TrimTrailingSlash(root));
    for (size_t i = 0; i < m_drives.size(); ++i) {
        if (ToLower(TrimTrailingSlash(m_drives[i].root)) == r) return &m_drives[i];
    }
    return NULL;
}

bool MainWindow::BuildRootsForSelection(std::vector<RootSpec>& roots, std::wstring& virtualName, bool& forceVirtual, std::wstring& desc) const {
    roots.clear();
    virtualName.clear();
    forceVirtual = false;
    desc.clear();
    if (m_rangeKind == RANGE_DRIVE) {
        const DriveInfo* d = FindDrive(m_selectedDrive);
        if (!d || !d->ready) return false;
        roots.push_back(RootSpec(d->root, true));
        desc = d->root;
        return true;
    }
    if (m_rangeKind == RANGE_ALL) {
        for (size_t i = 0; i < m_drives.size(); ++i) {
            if (m_drives[i].ready) roots.push_back(RootSpec(m_drives[i].root, true));
        }
        if (roots.empty()) return false;
        virtualName = L"所有本地磁盘（汇总）";
        forceVirtual = true;
        desc = virtualName;
        return true;
    }
    // custom roots
    for (size_t i = 0; i < m_customRoots.size(); ++i) roots.push_back(m_customRoots[i]);
    if (roots.empty()) return false;
    if (roots.size() > 1) {
        virtualName = L"自定义扫描根（" + UIntStr((unsigned)roots.size()) + L" 个）";
        forceVirtual = true;
        desc = virtualName;
    } else {
        desc = roots[0].path;
    }
    return true;
}

void MainWindow::SelectDriveByIndex(size_t idx) {
    if (IsBusy()) return;
    if (idx >= m_drives.size()) return;
    if (!m_drives[idx].ready) return;
    m_rangeKind = RANGE_DRIVE;
    m_selectedDrive = m_drives[idx].root;
    m_notice.clear();
    UpdateChrome();
}

void MainWindow::SelectAllDisks() {
    if (IsBusy()) return;
    RefreshDrives();
    bool any = false;
    for (size_t i = 0; i < m_drives.size(); ++i) if (m_drives[i].ready) { any = true; break; }
    if (!any) { ShowInfo(L"当前没有检测到可用的本地磁盘或可移动磁盘。", L"扫描范围"); return; }
    m_rangeKind = RANGE_ALL;
    m_notice.clear();
    UpdateChrome();
}

void MainWindow::SelectSystemDrive() {
    if (IsBusy()) return;
    RefreshDrives();
    std::wstring sys = SystemDrive();
    const DriveInfo* d = FindDrive(sys);
    if (!d || !d->ready) {
        ShowInfo(L"未找到可用的系统盘。", L"扫描范围");
        return;
    }
    m_rangeKind = RANGE_DRIVE;
    m_selectedDrive = d->root;
    m_notice.clear();
    UpdateChrome();
}

void MainWindow::SelectCustomRoots() {
    if (IsBusy()) return;
    if (m_customRoots.empty()) return;
    m_rangeKind = RANGE_CUSTOM;
    m_notice.clear();
    UpdateChrome();
}

void MainWindow::AddFolderRoot() {
    if (IsBusy()) return;
    std::wstring path;
    if (!PickFolderPath(path, L"添加文件夹作为扫描根")) return;
    AddCustomRoot(path, false);
}

void MainWindow::AddCustomRoot(const std::wstring& path, bool startScanAfter) {
    std::wstring p = NormalizePath(path);
    if (p.empty()) return;
    std::wstring extp = ToExtendedPath(p);
    DWORD attrs = GetFileAttributesW(extp.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY)) {
        ShowInfo(L"无法添加扫描根：\n" + p + L"\n\n请确认文件夹存在并且可以访问。", L"添加扫描根", MB_OK | MB_ICONWARNING);
        return;
    }
    // 新根已被现有根覆盖就跳过；新根若包含现有根，则去掉被包含的子根。
    bool covered = false;
    for (size_t i = 0; i < m_customRoots.size(); ++i) {
        if (ToLower(m_customRoots[i].path) == ToLower(p) || IsPathUnder(p, m_customRoots[i].path)) { covered = true; break; }
    }
    if (!covered) {
        std::vector<RootSpec> kept;
        for (size_t i = 0; i < m_customRoots.size(); ++i) {
            if (IsPathUnder(m_customRoots[i].path, p) && ToLower(m_customRoots[i].path) != ToLower(p)) continue;
            kept.push_back(m_customRoots[i]);
        }
        kept.push_back(RootSpec(p, IsDriveRoot(p)));
        m_customRoots.swap(kept);
    }
    m_rangeKind = RANGE_CUSTOM;
    if (startScanAfter && !IsBusy()) {
        StartScan(false);
    } else {
        m_notice = L"已添加扫描根：" + p + L"（点击“扫描”开始）";
        UpdateChrome();
    }
}

void MainWindow::ClearCustomRoots() {
    if (IsBusy()) return;
    m_customRoots.clear();
    if (m_rangeKind == RANGE_CUSTOM) {
        InitDefaultRange();
    }
    m_notice = L"已清除自定义扫描根";
    UpdateChrome();
}

void MainWindow::ShowRangeMenu() {
    if (IsBusy()) return;
    RefreshDrives();
    UpdateChrome();
    RECT r = m_toolbar.GetButtonRect(CMD_RANGE_SELECT);
    POINT pt;
    pt.x = r.left; pt.y = r.bottom + (LONG)(3 * m_scale);
    MapWindowPoints(m_toolbar.hwnd(), NULL, &pt, 1);
    HMENU menu = CreatePopupMenu();
    for (size_t i = 0; i < m_drives.size(); ++i) {
        const DriveInfo& d = m_drives[i];
        std::wstring label;
        wchar_t letter[4] = { d.letter, L':', L' ', 0 };
        label = letter;
        if (d.system) label += L"系统盘 · ";
        label += d.volume.label.empty() ? d.volume.typeName : (d.volume.typeName + L" · " + d.volume.label);
        if (d.ready) {
            label += L"  ·  " + FormatBytes(d.volume.freeBytes) + L" 可用 / " + FormatBytes(d.volume.totalBytes);
        } else {
            label += L"  ·  （无媒体）";
        }
        UINT flags = MF_STRING;
        if (!d.ready) flags |= MF_GRAYED;
        if (m_rangeKind == RANGE_DRIVE && ToLower(m_selectedDrive) == ToLower(d.root)) flags |= MF_CHECKED;
        AppendMenuW(menu, flags, CMD_RANGE_DRIVE_BASE + (UINT)i, label.c_str());
    }
    if (!m_drives.empty()) AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING | (m_rangeKind == RANGE_ALL ? MF_CHECKED : 0), CMD_SELECT_ALL, L"所有本地磁盘（汇总）");
    if (!m_customRoots.empty()) {
        std::wstring label = L"自定义扫描根（" + UIntStr((unsigned)m_customRoots.size()) + L" 个）";
        AppendMenuW(menu, MF_STRING | (m_rangeKind == RANGE_CUSTOM ? MF_CHECKED : 0), CMD_SELECT_CUSTOM, label.c_str());
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING, CMD_ADD_FOLDER, L"添加文件夹作为扫描根...");
    AppendMenuW(menu, MF_STRING | (m_customRoots.empty() ? MF_GRAYED : 0), CMD_CLEAR_CUSTOM, L"清除自定义扫描根");
    UINT cmd = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, pt.x, pt.y, m_hwnd, NULL);
    DestroyMenu(menu);
    if (cmd != 0) OnCommand((int)cmd);
}

void MainWindow::ShowExportMenu() {
    if (IsBusy()) return;
    RECT r = m_toolbar.GetButtonRect(CMD_EXPORT_MENU);
    POINT pt;
    pt.x = r.left; pt.y = r.bottom + (LONG)(3 * m_scale);
    MapWindowPoints(m_toolbar.hwnd(), NULL, &pt, 1);
    HMENU menu = CreatePopupMenu();
    bool hasRes = HasResult();
    UINT en = hasRes ? MF_ENABLED : MF_GRAYED;
    AppendMenuW(menu, MF_STRING | en, CMD_EXPORT_VIEW_CSV, L"导出当前视图为 CSV...");
    AppendMenuW(menu, MF_STRING | en, CMD_EXPORT_VIEW_JSON, L"导出当前视图为 JSON...");
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING | en, CMD_EXPORT_FULL_CSV, L"导出完整扫描为 CSV...");
    AppendMenuW(menu, MF_STRING | en, CMD_EXPORT_FULL_JSON, L"导出完整扫描为 JSON...");
    AppendMenuW(menu, MF_STRING | en, CMD_EXPORT_PNG, L"导出当前 Treemap 为 PNG...");
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING | en, CMD_SNAPSHOT_SAVE, L"保存扫描快照...");
    AppendMenuW(menu, MF_STRING, CMD_SNAPSHOT_LOAD, L"打开扫描快照...");
    UINT cmd = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, pt.x, pt.y, m_hwnd, NULL);
    DestroyMenu(menu);
    if (cmd != 0) OnCommand((int)cmd);
}

// ------------------------- scanning -------------------------

std::wstring MainWindow::PhaseScanTitle() const {
    switch (m_phase) {
        case PHASE_SCANNING: return L"正在扫描…";
        case PHASE_PAUSED: return L"已暂停扫描";
        case PHASE_CANCELLING: return L"正在取消扫描…";
        default: return L"正在扫描…";
    }
}

std::wstring MainWindow::TmScanTitle() const {
    return PhaseScanTitle();
}

void MainWindow::StartScan(bool useLastSource) {
    if (IsBusy() || !m_scanner) return;
    std::vector<RootSpec> roots;
    std::wstring virtualName, desc;
    bool forceVirtual = false;
    // F5 刷新沿用上次的扫描根；换了范围再点扫描才走当前选择。
    bool reuse = useLastSource && HasResult() && !m_sourceRoots.empty();
    if (reuse) {
        roots = m_sourceRoots;
        virtualName = m_sourceVirtualName;
        forceVirtual = m_sourceForceVirtual;
        desc = m_sourceDesc;
    } else {
        RefreshDrives();
        if (!BuildRootsForSelection(roots, virtualName, forceVirtual, desc)) {
            std::wstring stat;
            if (m_rangeKind == RANGE_CUSTOM) stat = L"请先添加至少一个可访问的文件夹作为扫描根。";
            else if (m_rangeKind == RANGE_ALL) stat = L"未检测到可用的本地磁盘。";
            else stat = L"请选择一个可用的盘符。";
            ShowInfo(stat, L"无法开始扫描", MB_OK | MB_ICONWARNING);
            UpdateChrome();
            return;
        }
    }
    ScanRequest req;
    req.roots = roots;
    req.options.threads = m_threadCount;
    req.options.maxNodes = m_maxNodes;
    req.options.excludeDirPatterns = m_excludeDirs;
    req.options.collectAllocated = true;
    req.virtualName = virtualName;
    req.forceVirtualRoot = forceVirtual;
    req.logDirectory = EnsureLogDirectory();
    std::wstring err;
    if (!m_scanner->Start(req, &err)) {
        ShowInfo(L"无法开始扫描：" + (err.empty() ? std::wstring(L"未知错误") : err), L"SbulkLens", MB_OK | MB_ICONERROR);
        return;
    }
    m_sourceRoots = roots;
    m_sourceVirtualName = virtualName;
    m_sourceForceVirtual = forceVirtual;
    m_sourceDesc = desc;
    m_phase = PHASE_SCANNING;
    m_scan.reset();
    m_view.nodes.clear();
    m_view.sourceToView.clear();
    m_zoomRoot = 0;
    m_backStack.clear();
    m_hoverScene = -1;
    m_selectedScene = -1;
    m_selectedView = -1;
    m_topItems.clear();
    m_liveTop.clear();
    m_progress = ScanProgress();
    m_snapshotLabel.clear();
    m_notice.clear();
    m_treemap->ReloadScene();
    RebuildTreeView();
    // 扫描线程在后台跑，用 200ms 定时器轮询进度和结果，避免工作线程直接碰 UI。
    SetTimer(m_hwnd, kScanTimerId, 200, NULL);
    UpdateChrome();
}

void MainWindow::FinishCancelled() {
    KillTimer(m_hwnd, kScanTimerId);
    m_phase = PHASE_CANCELLED;
    m_scan.reset();
    m_view.nodes.clear();
    m_view.sourceToView.clear();
    m_zoomRoot = 0;
    m_backStack.clear();
    m_hoverScene = -1;
    m_selectedScene = -1;
    m_selectedView = -1;
    m_topItems.clear();
    m_liveTop.clear();
    m_progress = ScanProgress();
    m_notice = L"扫描已取消";
    if (m_treemap) m_treemap->ClearScene();
    RebuildTreeView();
    UpdateChrome();
    if (m_treemap) m_treemap->Invalidate();
}

void MainWindow::PollScan() {
    if (!m_scanner) return;
    ScanState st = m_scanner->State();
    ScanProgress p = m_scanner->Progress();
    if (m_phase != PHASE_SCANNING && m_phase != PHASE_PAUSED && m_phase != PHASE_CANCELLING) {
        KillTimer(m_hwnd, kScanTimerId);
        return;
    }
    m_progress = p;
    m_liveTop = p.topFiles;
    if (st == ScanState::Completed) {
        // 取消请求发出后扫描仍可能刚好完成，这种情况直接丢弃结果，不进入完成态。
        if (m_phase == PHASE_CANCELLING) {
            std::unique_ptr<ScanResult> discarded = m_scanner->TakeResult();
            FinishCancelled();
            return;
        }
        std::unique_ptr<ScanResult> res = m_scanner->TakeResult();
        KillTimer(m_hwnd, kScanTimerId);
        if (!res) {
            m_phase = PHASE_FAILED;
            m_notice = L"扫描失败：无法取得结果";
            UpdateChrome();
            return;
        }
        m_scan = std::move(res);
        m_phase = PHASE_COMPLETED;
        m_liveTop.clear();
        m_backStack.clear();
        m_zoomRoot = 0;
        m_hoverScene = -1;
        m_selectedScene = -1;
        m_selectedView = -1;
        m_snapshotLabel.clear();
        RebuildViewAndUi(0, false, true);
        m_notice.clear();
        if (m_scan && m_scan->summary.errorCount > 0) {
            m_notice = L"扫描完成，有 " + FormatCount(m_scan->summary.errorCount) + L" 个读取错误（详见日志）";
        } else if (m_scan && m_scan->summary.nodeCapReached) {
            m_notice = L"扫描完成：达到节点上限，部分小文件已聚合为“其他”";
        } else if (m_scan && m_scan->summary.aggregatedFiles > 0) {
            m_notice = L"扫描完成：部分小文件已聚合为“其他”";
        }
        UpdateChrome();
    } else if (st == ScanState::Cancelled) {
        FinishCancelled();
    } else if (st == ScanState::Failed) {
        KillTimer(m_hwnd, kScanTimerId);
        std::wstring msg = m_scanner->FailureMessage();
        if (msg.empty()) msg = L"扫描失败（未知错误）";
        m_phase = PHASE_FAILED;
        m_scan.reset();
        m_view.nodes.clear();
        m_view.sourceToView.clear();
        m_zoomRoot = 0;
        m_backStack.clear();
        m_hoverScene = -1;
        m_selectedScene = -1;
        m_selectedView = -1;
        m_topItems.clear();
        m_liveTop.clear();
        m_notice = msg;
        if (m_treemap) m_treemap->ClearScene();
        RebuildTreeView();
        UpdateChrome();
        ShowInfo(msg, L"扫描失败", MB_OK | MB_ICONERROR);
    } else {
        if (st == ScanState::Paused && m_phase == PHASE_SCANNING) { m_phase = PHASE_PAUSED; UpdateChrome(); }
        else if (st == ScanState::Scanning && m_phase == PHASE_PAUSED) { m_phase = PHASE_SCANNING; UpdateChrome(); }
        else if (st == ScanState::Cancelling && m_phase != PHASE_CANCELLING) { m_phase = PHASE_CANCELLING; UpdateChrome(); }
        InvalidateRect(m_hwnd, NULL, FALSE);
        if (m_treemap) m_treemap->Invalidate();
    }
}

void MainWindow::TogglePause() {
    if (!m_scanner) return;
    if (m_phase == PHASE_SCANNING) {
        m_scanner->Pause();
        m_phase = PHASE_PAUSED;
        m_progress.state = ScanState::Paused;
        UpdateChrome();
        if (m_treemap) m_treemap->Invalidate();
    } else if (m_phase == PHASE_PAUSED) {
        m_scanner->Resume();
        m_phase = PHASE_SCANNING;
        m_progress.state = ScanState::Scanning;
        UpdateChrome();
        if (m_treemap) m_treemap->Invalidate();
    }
}

void MainWindow::CancelScan() {
    if (!m_scanner) return;
    if (m_phase != PHASE_SCANNING && m_phase != PHASE_PAUSED) return;
    // 界面先切到取消中，扫描线程真正停下后由 PollScan 收尾。
    m_scanner->Cancel();
    m_phase = PHASE_CANCELLING;
    m_progress.state = ScanState::Cancelling;
    UpdateChrome();
    if (m_treemap) m_treemap->Invalidate();
}

// ------------------------- filters / settings -------------------------

void MainWindow::ShowFilterSettings() {
    if (IsBusy()) return;
    FilterDialogData data;
    data.filter = m_filter;
    data.useLogical = m_useLogical;
    data.threadCount = m_threadCount;
    data.excludeDirPatterns = m_excludeDirs;
    data.maxNodes = m_maxNodes;
    data.displayMaxChildren = m_displayMaxChildren;
    if (!ShowFilterDialog(m_hwnd, m_instance, m_scale, data)) return;
    if (!data.accepted) return;
    int oldSource = CurrentZoomSource();
    m_filter = data.filter;
    m_useLogical = data.useLogical;
    m_threadCount = data.threadCount;
    m_excludeDirs = data.excludeDirPatterns;
    m_maxNodes = data.maxNodes;
    m_displayMaxChildren = data.displayMaxChildren;
    if (HasResult()) {
        RebuildViewAndUi(oldSource, true, true);
        m_notice = L"设置已应用";
        UpdateChrome();
    } else {
        m_notice = L"设置已保存（过滤将在有扫描结果时生效，扫描设置将在下次扫描时生效）";
        UpdateChrome();
    }
}

void MainWindow::ClearViewFilter() {
    if (IsBusy()) return;
    FilterOptions f;
    m_filter = f;
    if (HasResult()) {
        int oldSource = CurrentZoomSource();
        RebuildViewAndUi(oldSource, true, true);
    }
    m_notice = L"已清除过滤条件";
    UpdateChrome();
}

void MainWindow::ToggleMetric() {
    if (IsBusy()) return;
    m_useLogical = !m_useLogical;
    if (HasResult()) {
        int oldSource = CurrentZoomSource();
        RebuildViewAndUi(oldSource, true, true);
    }
    m_notice = m_useLogical ? L"大小口径：逻辑大小" : L"大小口径：占用空间";
    UpdateChrome();
}

// ------------------------- view / zoom -------------------------

int MainWindow::CurrentZoomSource() const {
    if (!m_view.nodes.empty() && m_zoomRoot >= 0 && m_zoomRoot < (int)m_view.nodes.size()) return m_view.nodes[(size_t)m_zoomRoot].source;
    return -1;
}

void MainWindow::RebuildViewAndUi(int preferredZoomSource, bool locateBySource, bool resetBackStack) {
    (void)resetBackStack;
    m_hoverScene = -1;
    m_selectedScene = -1;
    m_selectedView = -1;
    m_backStack.clear();
    if (!m_scan) {
        m_view.nodes.clear();
        m_view.sourceToView.clear();
        m_zoomRoot = 0;
        m_topItems.clear();
        if (m_treemap) m_treemap->ReloadScene();
        RebuildTreeView();
        UpdateChrome();
        return;
    }
    BuildViewTree(*m_scan, m_filter, m_useLogical, m_view);
    int target = 0;
    // 过滤后原节点可能不在视图里了，沿 source 父链向上找最近的还能映射的节点。
    if (!m_view.nodes.empty() && locateBySource && preferredZoomSource >= 0) {
        int s = preferredZoomSource;
        while (s >= 0 && s < (int)m_scan->nodes.size()) {
            int v = (s < (int)m_view.sourceToView.size()) ? m_view.sourceToView[(size_t)s] : -1;
            if (v >= 0) { target = v; break; }
            s = m_scan->nodes[(size_t)s].parent;
        }
    }
    if (target < 0 || target >= (int)m_view.nodes.size()) target = 0;
    m_zoomRoot = target;
    RecomputeTopItems();
    RebuildTreeView();
    if (m_treemap) m_treemap->ReloadScene();
    UpdateChrome();
}

void MainWindow::ResetToRootAndRebuild() {
    RebuildViewAndUi(-1, false, true);
}

void MainWindow::RecomputeTopItems() {
    m_topItems.clear();
    if (!m_scan || m_view.nodes.empty()) return;
    m_topItems = TopViewItems(m_view, *m_scan, m_zoomRoot, m_useLogical, 12);
}

void MainWindow::RebuildTreeView() {
    if (!m_tree) return;
    m_treeSyncing = true;
    TreeView_DeleteAllItems(m_tree);
    bool show = m_scan && !m_view.nodes.empty() && !IsBusy();
    if (!show) {
        m_treeMap.clear();
        m_treeLoaded.clear();
        m_treeSyncing = false;
        LayoutChildren();
        return;
    }
    m_treeMap.assign(m_view.nodes.size(), (HTREEITEM)NULL);
    m_treeLoaded.assign(m_view.nodes.size(), 0);
    std::wstring label = ViewNodeName(m_view, *m_scan, 0);
    TVINSERTSTRUCTW ins;
    ZeroMemory(&ins, sizeof(ins));
    ins.hParent = TVI_ROOT;
    ins.hInsertAfter = TVI_LAST;
    ins.item.mask = TVIF_TEXT | TVIF_PARAM;
    ins.item.pszText = &label[0];
    ins.item.lParam = 0;
    HTREEITEM root = TreeView_InsertItem(m_tree, &ins);
    m_treeMap[0] = root;
    EnsureTreeChildren(0);
    TreeView_Expand(m_tree, root, TVE_EXPAND);
    m_treeSyncing = false;
    SyncTreeToZoom();
    LayoutChildren();
}

void MainWindow::EnsureTreeChildren(int viewIdx) {
    if (!m_tree || !m_scan || viewIdx < 0 || viewIdx >= (int)m_view.nodes.size()) return;
    if (viewIdx >= (int)m_treeLoaded.size()) return;
    if (m_treeLoaded[(size_t)viewIdx]) return;
    if (viewIdx >= (int)m_treeMap.size() || m_treeMap[(size_t)viewIdx] == NULL) return;
    m_treeLoaded[(size_t)viewIdx] = 1;
    HTREEITEM parentItem = m_treeMap[(size_t)viewIdx];
    const ViewNode& pv = m_view.nodes[(size_t)viewIdx];
    int c = pv.firstChild;
    while (c >= 0) {
        const ViewNode& vn = m_view.nodes[(size_t)c];
        if (vn.isDirectory()) {
            std::wstring label = ViewNodeName(m_view, *m_scan, c);
            TVINSERTSTRUCTW ins;
            ZeroMemory(&ins, sizeof(ins));
            ins.hParent = parentItem;
            ins.hInsertAfter = TVI_LAST;
            ins.item.mask = TVIF_TEXT | TVIF_PARAM;
            ins.item.pszText = &label[0];
            ins.item.lParam = (LPARAM)c;
            HTREEITEM item = TreeView_InsertItem(m_tree, &ins);
            if (c < (int)m_treeMap.size()) m_treeMap[(size_t)c] = item;
        }
        c = vn.nextSibling;
    }
}

void MainWindow::SyncTreeToZoom() {
    if (!m_tree || !m_scan || m_view.nodes.empty() || m_treeMap.empty()) return;
    if (m_zoomRoot < 0 || m_zoomRoot >= (int)m_view.nodes.size()) return;
    bool prev = m_treeSyncing;
    m_treeSyncing = true;
    std::vector<int> chain;
    int v = m_zoomRoot;
    while (v >= 0 && v < (int)m_view.nodes.size()) {
        chain.push_back(v);
        v = m_view.nodes[(size_t)v].parent;
    }
    std::reverse(chain.begin(), chain.end());
    for (size_t i = 0; i + 1 < chain.size(); ++i) {
        int a = chain[i];
        if (a >= 0 && a < (int)m_treeLoaded.size()) EnsureTreeChildren(a);
        if (a >= 0 && a < (int)m_treeMap.size() && m_treeMap[(size_t)a]) {
            TreeView_Expand(m_tree, m_treeMap[(size_t)a], TVE_EXPAND);
        }
    }
    if (m_zoomRoot < (int)m_treeMap.size() && m_treeMap[(size_t)m_zoomRoot]) {
        TreeView_SelectItem(m_tree, m_treeMap[(size_t)m_zoomRoot]);
        TreeView_EnsureVisible(m_tree, m_treeMap[(size_t)m_zoomRoot]);
    }
    m_treeSyncing = prev;
}

void MainWindow::SetZoom(int viewIdx, bool pushHistory) {
    if (!m_scan || m_view.nodes.empty() || viewIdx < 0 || viewIdx >= (int)m_view.nodes.size()) return;
    if (viewIdx == m_zoomRoot) return;
    // 后退栈只保留最近 100 层，避免长时间浏览一直增长。
    if (pushHistory) {
        m_backStack.push_back(m_zoomRoot);
        if (m_backStack.size() > 100) m_backStack.erase(m_backStack.begin());
    }
    m_zoomRoot = viewIdx;
    m_hoverScene = -1;
    m_selectedScene = -1;
    m_selectedView = -1;
    m_notice.clear();
    RecomputeTopItems();
    if (m_treemap) m_treemap->ReloadScene();
    SyncTreeToZoom();
    UpdateChrome();
}

void MainWindow::DoBack() {
    if (IsBusy() || !m_scan || m_backStack.empty()) return;
    int prev = m_backStack.back();
    m_backStack.pop_back();
    if (prev < 0 || prev >= (int)m_view.nodes.size()) return;
    // 栈顶和当前根相同时继续弹，避免后退一步看起来没反应。
    if (prev == m_zoomRoot) { DoBack(); return; }
    m_zoomRoot = prev;
    m_hoverScene = -1;
    m_selectedScene = -1;
    m_selectedView = -1;
    m_notice.clear();
    RecomputeTopItems();
    if (m_treemap) m_treemap->ReloadScene();
    SyncTreeToZoom();
    UpdateChrome();
}

void MainWindow::DoUp() {
    if (IsBusy() || !m_scan || m_view.nodes.empty()) return;
    if (m_zoomRoot <= 0 || m_zoomRoot >= (int)m_view.nodes.size()) return;
    int p = m_view.nodes[(size_t)m_zoomRoot].parent;
    if (p < 0) return;
    SetZoom(p, true);
}

int MainWindow::GetTopVisibleCount() const {
    if (IsBusy()) return std::min((int)m_liveTop.size(), std::max(0, m_topRows));
    if (HasResult()) return std::min((int)m_topItems.size(), std::max(0, m_topRows));
    return 0;
}

void MainWindow::ActivateTopItem(int viewIndex) {
    if (!m_scan || !HasResult() || viewIndex < 0 || viewIndex >= (int)m_view.nodes.size()) return;
    const ViewNode& vn = m_view.nodes[(size_t)viewIndex];
    if (vn.isDirectory()) { SetZoom(viewIndex, true); return; }
    int parent = vn.parent;
    if (parent < 0) return;
    if (parent != m_zoomRoot) SetZoom(parent, true);
    // SetZoom 里已同步 ReloadScene，这里能在新场景里直接找到对应矩形并选中。
    if (m_treemap) {
        const TreemapScene& sc = m_treemap->Scene();
        int found = -1;
        for (size_t i = 0; i < sc.items.size(); ++i) {
            if (!sc.items[i].synthetic && sc.items[i].viewIndex == viewIndex) { found = (int)i; break; }
        }
        if (found >= 0) {
            m_selectedScene = found;
            m_selectedView = viewIndex;
            m_hoverScene = found;
        }
    }
    UpdateChrome();
}

// Windows 拒绝启动资源管理器或默认程序时的应用内回退：定位到父目录并选中该项，
// 打开文件夹则直接下钻，不只弹一个错误框。
bool MainWindow::LocateSourceInApp(int sourceIndex, bool zoomIntoDirectory, const std::wstring& notice) {
    if (!m_scan || !HasResult() || m_view.nodes.empty()) return false;
    int viewIndex = -1;
    for (int i = 0; i < (int)m_view.nodes.size(); ++i) {
        if (m_view.nodes[(size_t)i].source == sourceIndex) { viewIndex = i; break; }
    }
    if (viewIndex < 0) return false;
    if (zoomIntoDirectory && m_view.nodes[(size_t)viewIndex].isDirectory()) {
        if (viewIndex != m_zoomRoot) SetZoom(viewIndex, true);
        m_notice = notice;
        UpdateChrome();
        return true;
    }
    int parent = m_view.nodes[(size_t)viewIndex].parent;
    if (parent < 0) {
        if (viewIndex == m_zoomRoot) {
            m_notice = notice;
            UpdateChrome();
            return true;
        }
        return false;
    }
    if (parent != m_zoomRoot) SetZoom(parent, true);
    int found = -1;
    if (m_treemap) {
        const TreemapScene& sc = m_treemap->Scene();
        for (size_t i = 0; i < sc.items.size(); ++i) {
            if (!sc.items[i].synthetic && sc.items[i].viewIndex == viewIndex) { found = (int)i; break; }
        }
    }
    if (found >= 0) {
        m_selectedScene = found;
        m_selectedView = viewIndex;
        m_hoverScene = found;
    }
    m_notice = notice;
    UpdateChrome();
    return true;
}

// ------------------------- treemap host callbacks -------------------------

void MainWindow::TmOnHover(int sceneIndex) {
    if (m_hoverScene == sceneIndex) return;
    m_hoverScene = sceneIndex;
    // 悬停索引仅用于右侧“项目详情”卡片，只刷新该卡片而非整窗，避免方块间移动触发全界面重绘。
    if (m_hwnd) {
        RECT rc = m_rcDetails;
        InflateRect(&rc, 2, 2);
        InvalidateRect(m_hwnd, &rc, FALSE);
    }
}

void MainWindow::TmOnSelect(int sceneIndex) {
    if (!m_treemap || !m_scan) return;
    const TreemapScene& sc = m_treemap->Scene();
    if (sceneIndex < 0 || sceneIndex >= (int)sc.items.size()) return;
    if (sc.items[(size_t)sceneIndex].synthetic) return;
    m_selectedScene = sceneIndex;
    m_selectedView = sc.items[(size_t)sceneIndex].viewIndex;
    m_hoverScene = sceneIndex;
    if (m_hwnd) InvalidateRect(m_hwnd, NULL, FALSE);
}

void MainWindow::TmOnDrill(int sceneIndex) {
    if (!m_treemap || !m_scan) return;
    const TreemapScene& sc = m_treemap->Scene();
    if (sceneIndex < 0 || sceneIndex >= (int)sc.items.size()) return;
    const TreemapItem& it = sc.items[(size_t)sceneIndex];
    if (it.synthetic || !it.canDrill) return;
    SetZoom(it.viewIndex, true);
}

void MainWindow::TmOnContext(int sceneIndex, POINT screenPt) {
    if (IsBusy() || !m_treemap || !m_scan || !HasResult()) return;
    const TreemapScene& sc = m_treemap->Scene();
    if (sceneIndex < 0 || sceneIndex >= (int)sc.items.size()) return;
    const TreemapItem& it = sc.items[(size_t)sceneIndex];
    if (it.synthetic) return;
    const Node* node = ViewSourceNode(m_view, *m_scan, it.viewIndex);
    if (!node) return;
    m_selectedScene = sceneIndex;
    m_selectedView = it.viewIndex;
    m_hoverScene = sceneIndex;
    InvalidateRect(m_hwnd, NULL, FALSE);

    bool isDir = node->isDirectory();
    int sourceIndex = m_view.nodes[(size_t)it.viewIndex].source;
    const Node& src = m_scan->nodes[(size_t)sourceIndex];
    bool realFs = !src.isVirtual() && !src.isAggregated();
    bool canDelete = realFs && sourceIndex > 0 && (src.parent >= 0) && !IsDriveRoot(src.path) && IsLocalRecyclable(src.path);
    // 扫描根本身不提供删除入口（视图根 0 可能是虚拟根，也可能是真实目录）。
    if (sourceIndex == 0) canDelete = false;
    UINT fsFlags = MF_STRING | (realFs ? MF_ENABLED : MF_GRAYED);
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, fsFlags, CMD_OPEN_FILE, isDir ? L"打开文件夹" : L"打开文件");
    AppendMenuW(menu, fsFlags, CMD_OPEN_IN_EXPLORER, L"打开所在文件夹");
    AppendMenuW(menu, MF_STRING, CMD_COPY_PATH, L"复制路径");
    AppendMenuW(menu, fsFlags, CMD_PROPERTIES, L"查看属性");
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING | (canDelete ? MF_ENABLED : MF_GRAYED), CMD_DELETE_RECYCLE, L"移到回收站...（需二次确认）");
    UINT cmd = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_LEFTALIGN | TPM_TOPALIGN, screenPt.x, screenPt.y, m_hwnd, NULL);
    DestroyMenu(menu);
    if (cmd != 0) HandleContextCommand((int)cmd);
}

// ------------------------- context commands -------------------------

const Node* MainWindow::ContextNode() const {
    if (!m_treemap || !m_scan || m_selectedScene < 0) return NULL;
    const TreemapScene& sc = m_treemap->Scene();
    if (m_selectedScene >= (int)sc.items.size()) return NULL;
    const TreemapItem& it = sc.items[(size_t)m_selectedScene];
    if (it.synthetic) return NULL;
    return ViewSourceNode(m_view, *m_scan, it.viewIndex);
}

void MainWindow::CopyToClipboard(const std::wstring& text) {
    if (!OpenClipboard(m_hwnd)) { ShowInfo(L"无法访问剪贴板。", L"复制路径", MB_OK | MB_ICONWARNING); return; }
    EmptyClipboard();
    size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (h) {
        void* p = GlobalLock(h);
        if (p) {
            memcpy(p, text.c_str(), bytes);
            GlobalUnlock(h);
            // SetClipboardData 成功后内存归系统所有，只有失败才需要自己释放。
            if (!SetClipboardData(CF_UNICODETEXT, h)) GlobalFree(h);
        } else GlobalFree(h);
    }
    CloseClipboard();
}

void MainWindow::HandleContextCommand(int cmd) {
    if (!m_treemap || !m_scan) return;
    const Node* node = ContextNode();
    if (!node) return;
    const TreemapScene& sc = m_treemap->Scene();
    int viewIdx = sc.items[(size_t)m_selectedScene].viewIndex;
    int sourceIndex = m_view.nodes[(size_t)viewIdx].source;
    std::wstring path = node->path;
    if (cmd == CMD_COPY_PATH) {
        CopyToClipboard(path);
        m_notice = L"已复制路径";
        UpdateChrome();
        return;
    }
    // 只有真实文件/文件夹才能做文件系统操作，虚拟多根节点和“其他”聚合节点都跳过。
    if (node->isVirtual() || node->isAggregated()) return;
    if (!PathExistsForShell(path)) {
        ShowInfo(L"该项目已不存在或无法访问，可能已被移动/删除。\n请点击“刷新”重新扫描后再试：\n" + path, L"SbulkLens", MB_OK | MB_ICONWARNING);
        return;
    }
    if (cmd == CMD_PROPERTIES) {
        if (!ShowShellProperties(m_hwnd, path)) {
            DWORD e = GetLastError();
            std::wstring msg = L"无法打开属性窗口：\n" + path;
            if (e) msg += L"\n\n" + FormatWin32Message(e);
            ShowInfo(msg, L"查看属性", MB_OK | MB_ICONWARNING);
        }
        return;
    }
    if (cmd == CMD_OPEN_IN_EXPLORER) {
        DWORD err = 0;
        if (RevealWithShell(m_hwnd, path, &err)) return;
        if (LocateSourceInApp(sourceIndex, false, L"Windows 限制了打开资源管理器，已在 SbulkLens 中定位到该项目")) return;
        std::wstring msg = L"无法打开所在文件夹：\n" + path;
        if (err) msg += L"\n\n" + FormatWin32Message(err);
        ShowInfo(msg, L"打开所在文件夹", MB_OK | MB_ICONWARNING);
        return;
    }
    if (cmd == CMD_OPEN_FILE) {
        DWORD err = 0;
        if (OpenPathRobust(m_hwnd, path, node->isDirectory(), &err)) return;
        bool isDir = node->isDirectory();
        const wchar_t* notice = isDir ? L"Windows 限制了打开资源管理器，已在 SbulkLens 中打开该文件夹"
                                      : L"Windows 限制了调用默认程序，已在 SbulkLens 中定位到该文件";
        if (LocateSourceInApp(sourceIndex, isDir, notice)) return;
        std::wstring msg = L"无法打开该项目：\n" + path;
        if (err) msg += L"\n\n" + FormatWin32Message(err);
        ShowInfo(msg, L"打开", MB_OK | MB_ICONWARNING);
        return;
    }
    if (cmd == CMD_DELETE_RECYCLE) {
        RecycleSourceNode(sourceIndex);
        return;
    }
}

bool MainWindow::RecycleSourceNode(int sourceIndex) {
    if (!m_scan || IsBusy()) return false;
    if (sourceIndex <= 0 || sourceIndex >= (int)m_scan->nodes.size()) return false;
    const Node& src = m_scan->nodes[(size_t)sourceIndex];
    if (src.isVirtual() || src.isAggregated() || src.parent < 0 || IsDriveRoot(src.path)) return false;
    std::wstring path = src.path;
    std::wstring name = src.name;
    bool isDir = src.isDirectory();
    std::wstring text = L"将把以下项目移到回收站：\n\n" + path + L"\n\n";
    if (isDir) text += L"该文件夹内的所有内容都会一起移到回收站。\n";
    text += L"此操作不会永久删除；之后可在 Windows 回收站中还原。\n\n是否继续？";
    if (!ShowConfirm(text, L"移到回收站（第 1 次确认）")) return false;
    if (!ShowConfirm(L"再次确认：确定将“" + name + L"”移到回收站吗？", L"移到回收站（第 2 次确认）")) return false;

    std::wstring err;
    if (!RecycleToBin(path, &err)) {
        ShowInfo(err, L"移到回收站失败", MB_OK | MB_ICONERROR);
        return false;
    }
    int preferredZoomSource = CurrentZoomSource();
    // 直接在内存里摘掉对应子树，摘要数字随之更新，不用重新扫描。
    if (!RemoveSourceSubtree(*m_scan, sourceIndex)) {
        ShowInfo(L"项目已移到回收站，但更新内存中的数据失败。请点击“刷新”重新扫描。", L"SbulkLens", MB_OK | MB_ICONWARNING);
        return false;
    }
    m_snapshotLabel.clear();
    m_selectedScene = -1;
    m_selectedView = -1;
    m_hoverScene = -1;
    RebuildViewAndUi(preferredZoomSource, true, true);
    m_notice = L"已移到回收站：" + name;
    UpdateChrome();
    return true;
}

// ------------------------- dialogs -------------------------

bool MainWindow::PickFolderPath(std::wstring& out, const std::wstring& title) {
    out.clear();
    IFileOpenDialog* dlg = NULL;
    HRESULT hr = CoCreateInstance(CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER, IID_IFileOpenDialog, (void**)&dlg);
    if (SUCCEEDED(hr) && dlg) {
        DWORD opts = 0;
        dlg->GetOptions(&opts);
        dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
        dlg->SetTitle(title.c_str());
        hr = dlg->Show(m_hwnd);
        if (SUCCEEDED(hr)) {
            IShellItem* item = NULL;
            if (SUCCEEDED(dlg->GetResult(&item)) && item) {
                PWSTR p = NULL;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &p)) && p) {
                    out = p;
                    CoTaskMemFree(p);
                }
                item->Release();
            }
        }
        dlg->Release();
        return !out.empty();
    }
    // 旧式文件夹选择框作为回退。
    BROWSEINFOW bi;
    ZeroMemory(&bi, sizeof(bi));
    bi.hwndOwner = m_hwnd;
    bi.lpszTitle = title.c_str();
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
    if (pidl) {
        wchar_t buf[MAX_PATH * 4];
        if (SHGetPathFromIDListW(pidl, buf)) out = buf;
        CoTaskMemFree(pidl);
    }
    return !out.empty();
}

bool MainWindow::PickSavePath(const std::wstring& title, const std::wstring& filterLabel, const std::wstring& defExt,
                              const std::wstring& defaultName, std::wstring& out) {
    out.clear();
    std::wstring filter = filterLabel + L" (*." + defExt + L")";
    filter.push_back(L'\0');
    filter += L"*." + defExt;
    filter.push_back(L'\0');
    filter += L"所有文件 (*.*)";
    filter.push_back(L'\0');
    filter += L"*.*";
    // 过滤器每项以 '\0' 结尾，整个列表再补一个 '\0' 收尾。
    filter.push_back(L'\0');
    filter.push_back(L'\0');
    wchar_t fileBuf[4096];
    ZeroMemory(fileBuf, sizeof(fileBuf));
    wcsncpy(fileBuf, defaultName.c_str(), 4095);
    OPENFILENAMEW ofn;
    ZeroMemory(&ofn, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = m_hwnd;
    ofn.lpstrFilter = filter.c_str();
    ofn.nFilterIndex = 1;
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = 4096;
    ofn.lpstrTitle = title.c_str();
    ofn.lpstrDefExt = defExt.c_str();
    ofn.Flags = OFN_EXPLORER | OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
    if (!GetSaveFileNameW(&ofn)) return false;
    out = fileBuf;
    return !out.empty();
}

bool MainWindow::PickOpenPath(const std::wstring& title, const std::wstring& filterLabel, const std::wstring& defExt,
                              std::wstring& out) {
    out.clear();
    std::wstring filter = filterLabel + L" (*." + defExt + L")";
    filter.push_back(L'\0');
    filter += L"*." + defExt;
    filter.push_back(L'\0');
    filter += L"所有文件 (*.*)";
    filter.push_back(L'\0');
    filter += L"*.*";
    filter.push_back(L'\0');
    filter.push_back(L'\0');
    wchar_t fileBuf[4096];
    ZeroMemory(fileBuf, sizeof(fileBuf));
    OPENFILENAMEW ofn;
    ZeroMemory(&ofn, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = m_hwnd;
    ofn.lpstrFilter = filter.c_str();
    ofn.nFilterIndex = 1;
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = 4096;
    ofn.lpstrTitle = title.c_str();
    ofn.lpstrDefExt = defExt.c_str();
    ofn.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) return false;
    out = fileBuf;
    return !out.empty();
}

void MainWindow::ShowHelp() {
    const wchar_t* text =
        L"SbulkLens 使用说明\n\n"
        L"1. 扫描范围\n"
        L"   · 点击顶部“扫描范围”可选择单个盘符（默认系统盘）、所有本地磁盘（汇总），\n"
        L"     或“添加文件夹”加入任意数量扫描根。\n"
        L"   · 驱动器和文件夹都是只读扫描，不会修改任何被扫描文件。\n\n"
        L"2. 交互\n"
        L"   · 单击目录矩形进入（下钻），单击文件矩形选中并在右侧查看详情。\n"
        L"   · 单击面包屑任意一级、工具栏下方“后退/向上”或按 Backspace 返回上级。\n"
        L"   · 鼠标悬浮显示名称、完整路径、大小、占父级比例与文件数。\n"
        L"   · 右键可打开、打开所在文件夹、复制路径、查看属性、移到回收站（二次确认）。\n"
        L"   · 文件“打开所在文件夹”会在资源管理器中打开父目录并选中文件；文件夹则打开父目录并选中该文件夹。\n\n"
        L"3. 扫描控制\n"
        L"   · 扫描在后台线程池中运行，界面可拖动、可暂停/继续、可取消。\n"
        L"   · 进度每 200ms 更新一次；扫描中不会频繁重排 Treemap。\n\n"
        L"4. 过滤与设置（Ctrl+F）\n"
        L"   · 最小文件大小（MB）、包含/排除扩展名、隐藏/系统文件、日期范围（YYYY-MM-DD）。\n"
        L"   · 扫描与显示设置：排除目录（每行一个，支持 * ? 通配符）、线程数 1–32、逻辑大小/占用空间口径。\n"
        L"   · 节点上限：0 = 不限制（默认，不产生“其他”聚合）；填 500000 等正整数可在下次扫描时启用聚合。\n"
        L"   · 每层显示上限：0 = 不聚合（默认，显示全部子项）；填 1000 等数值可按层合并较小的“其他 N 项”。\n\n"
        L"5. 导出与快照\n"
        L"   · 可将当前过滤视图/完整扫描导出为 CSV 或 JSON，也可导出当前 Treemap 为 PNG。\n"
        L"   · 文件菜单可保存/加载 .srap 扫描快照。\n\n"
        L"6. 快捷键\n"
        L"   F5 刷新/重新扫描  ·  Ctrl+F 过滤  ·  Esc 取消扫描  ·  Backspace 向上一级\n"
        L"   Alt+Left 后退  ·  Ctrl+O 添加文件夹  ·  Ctrl+S 保存快照  ·  F1 使用说明";
    ShowInfo(text, L"SbulkLens 使用说明", MB_OK | MB_ICONINFORMATION);
}

void MainWindow::ShowAbout() {
    const wchar_t* text =
        L"SbulkLens 1.2.3\n\n"
        L"轻量、响应迅速的 Windows 可视化磁盘空间分析工具。\n"
        L"使用 Win32 API 与 GDI+ 原生绘制 Squarified Treemap。\n\n"
        L"发布者：Showayo\n"
        L"版权所有 (C) 2026 Showayo\n\n"
        L"核心特性：异步线程池扫描、整盘与多根汇总、暂停/取消、目录嵌套矩形树图、\n"
        L"过滤与大小口径、CSV/JSON/PNG 导出、快照保存/加载、回收站安全删除。\n\n"
        L"本程序为独立实现，与 SpaceSniffer 无关联，未使用其源码、图标或界面素材。\n\n"
        L"少女祈祷中....";
    ShowInfo(text, L"关于 SbulkLens", MB_OK | MB_ICONINFORMATION);
}

void MainWindow::OpenLogsFolder() {
    std::wstring dir = EnsureLogDirectory();
    std::wstring target = dir;
    // 本次扫描有日志就定位到日志文件，否则打开日志目录；都失败再把路径放进剪贴板。
    bool selectFile = false;
    if (m_scan && !m_scan->logPath.empty() && GetFileAttributesW(m_scan->logPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
        target = m_scan->logPath;
        selectFile = true;
    }
    DWORD err = 0;
    bool ok = selectFile ? RevealWithShell(m_hwnd, target, &err) : OpenPathRobust(m_hwnd, dir, true, &err);
    if (!ok) {
        CopyToClipboard(target);
        std::wstring msg = L"当前 Windows 会话不允许打开文件资源管理器。\n日志路径已复制到剪贴板：\n" + target;
        if (err) msg += L"\n\n" + FormatWin32Message(err);
        ShowInfo(msg, L"打开日志", MB_OK | MB_ICONINFORMATION);
    }
}

// ------------------------- exports & snapshots -------------------------

void MainWindow::DoExportView(bool json) {
    if (IsBusy() || !HasResult() || !m_scan || m_view.nodes.empty()) return;
    std::wstring base = SanitizeFileName(m_scan->nodes[0].name);
    std::wstring ext = json ? L"json" : L"csv";
    std::wstring defaultName = base + L"_view_" + NowStamp() + L"." + ext;
    std::wstring path;
    if (!PickSavePath(L"导出当前视图", json ? L"JSON 文件" : L"CSV 文件", ext, defaultName, path)) return;
    std::wstring err;
    HCURSOR old = SetCursor(LoadCursor(NULL, IDC_WAIT));
    bool ok = json ? ExportViewJson(*m_scan, m_view, m_zoomRoot, m_filter, m_useLogical, path, &err)
                   : ExportViewCsv(*m_scan, m_view, m_zoomRoot, m_filter, m_useLogical, path, &err);
    SetCursor(old);
    if (!ok) { ShowInfo(L"导出失败：\n" + (err.empty() ? std::wstring(L"未知错误") : err), L"导出当前视图", MB_OK | MB_ICONERROR); return; }
    m_notice = L"已导出当前视图：" + path;
    UpdateChrome();
    ShowInfo(L"导出成功：\n" + path, L"导出当前视图");
}

void MainWindow::DoExportFull(bool json) {
    if (IsBusy() || !HasResult() || !m_scan) return;
    std::wstring base = SanitizeFileName(m_scan->nodes[0].name);
    std::wstring ext = json ? L"json" : L"csv";
    std::wstring defaultName = base + L"_scan_" + NowStamp() + L"." + ext;
    std::wstring path;
    if (!PickSavePath(L"导出完整扫描", json ? L"JSON 文件" : L"CSV 文件", ext, defaultName, path)) return;
    std::wstring err;
    HCURSOR old = SetCursor(LoadCursor(NULL, IDC_WAIT));
    bool ok = json ? ExportFullJson(*m_scan, m_useLogical, path, &err) : ExportFullCsv(*m_scan, m_useLogical, path, &err);
    SetCursor(old);
    if (!ok) { ShowInfo(L"导出失败：\n" + (err.empty() ? std::wstring(L"未知错误") : err), L"导出完整扫描", MB_OK | MB_ICONERROR); return; }
    m_notice = L"已导出完整扫描：" + path;
    UpdateChrome();
    ShowInfo(L"导出成功：\n" + path, L"导出完整扫描");
}

void MainWindow::DoExportPng() {
    if (IsBusy() || !HasResult() || !m_treemap) return;
    std::wstring base = SanitizeFileName(m_scan->nodes[0].name);
    std::wstring defaultName = base + L"_treemap_" + NowStamp() + L".png";
    std::wstring path;
    if (!PickSavePath(L"导出当前 Treemap 为 PNG", L"PNG 图片", L"png", defaultName, path)) return;
    std::wstring err;
    HCURSOR old = SetCursor(LoadCursor(NULL, IDC_WAIT));
    bool ok = m_treemap->ExportCurrentPng(path, &err);
    SetCursor(old);
    if (!ok) { ShowInfo(L"导出失败：\n" + (err.empty() ? std::wstring(L"未知错误") : err), L"导出 Treemap", MB_OK | MB_ICONERROR); return; }
    m_notice = L"已导出 Treemap 截图：" + path;
    UpdateChrome();
    ShowInfo(L"导出成功：\n" + path, L"导出 Treemap");
}

void MainWindow::DoSnapshotSave() {
    if (IsBusy() || !HasResult() || !m_scan) return;
    std::wstring defaultName = SanitizeFileName(m_scan->nodes[0].name) + L"_" + NowStamp() + L".srap";
    std::wstring path;
    if (!PickSavePath(L"保存扫描快照", L"SbulkLens 快照", L"srap", defaultName, path)) return;
    std::wstring err;
    HCURSOR old = SetCursor(LoadCursor(NULL, IDC_WAIT));
    bool ok = SaveSnapshot(*m_scan, path, &err);
    SetCursor(old);
    if (!ok) { ShowInfo(L"保存快照失败：\n" + (err.empty() ? std::wstring(L"未知错误") : err), L"保存扫描快照", MB_OK | MB_ICONERROR); return; }
    m_notice = L"快照已保存：" + path;
    UpdateChrome();
    ShowInfo(L"快照已保存：\n" + path, L"保存扫描快照");
}

void MainWindow::DoSnapshotLoad() {
    if (IsBusy()) return;
    std::wstring path;
    if (!PickOpenPath(L"打开扫描快照", L"SbulkLens 快照", L"srap", path)) return;
    std::wstring err;
    HCURSOR old = SetCursor(LoadCursor(NULL, IDC_WAIT));
    std::unique_ptr<ScanResult> loaded = LoadSnapshot(path, &err);
    SetCursor(old);
    if (!loaded) {
        ShowInfo(L"加载快照失败：\n" + (err.empty() ? std::wstring(L"文件格式不正确") : err), L"打开扫描快照", MB_OK | MB_ICONERROR);
        return;
    }
    m_scan = std::move(loaded);
    m_phase = PHASE_COMPLETED;
    // 快照不带过滤条件，加载后恢复默认；来源根从快照回填，方便刷新重扫。
    m_filter = FilterOptions();
    m_zoomRoot = 0;
    m_backStack.clear();
    m_hoverScene = -1;
    m_selectedScene = -1;
    m_selectedView = -1;
    m_progress = ScanProgress();
    m_liveTop.clear();
    m_topItems.clear();
    m_snapshotLabel = L"快照 · " + BaseName(path);
    m_sourceRoots = m_scan->roots;
    m_sourceVirtualName = m_scan->virtualName;
    m_sourceForceVirtual = m_scan->summary.virtualRoot;
    m_sourceDesc = m_snapshotLabel;
    RebuildViewAndUi(0, false, true);
    m_notice = L"已加载扫描快照：" + BaseName(path);
    UpdateChrome();
}

void MainWindow::AutoScanFolder(const std::wstring& path) {
    if (path.empty() || IsBusy()) return;
    AddCustomRoot(path, true);
}

} // namespace sr
