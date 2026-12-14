// 过滤与扫描设置窗口：纯 Win32 控件手工排版，自建消息循环实现模态。
#include "filter_dialog.h"
#include "theme.h"
#include "render.h"
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <cerrno>
#include <malloc.h>

namespace sr {

namespace {

const wchar_t* kDialogClass = L"SbulkLensFilterDialog";
// 控件 ID 从 1601 起，避开 IDOK、IDCANCEL 这类标准对话框 ID。
const int ID_MIN_MB = 1601;
const int ID_INCLUDE = 1602;
const int ID_EXCLUDE = 1603;
const int ID_HIDDEN = 1604;
const int ID_SYSTEM = 1605;
const int ID_FROM = 1606;
const int ID_TO = 1607;
const int ID_EXCLUDED_DIRS = 1608;
const int ID_THREADS = 1609;
const int ID_LOGICAL = 1610;
const int ID_PHYSICAL = 1611;
const int ID_RESET = 1612;
const int IDINFO = 1613;
const int ID_MAX_NODES = 1614;
const int ID_DISPLAY_MAX = 1615;

struct DlgControls {
    HWND editMinMb;
    HWND editInclude;
    HWND editExclude;
    HWND chkHidden;
    HWND chkSystem;
    HWND editFrom;
    HWND editTo;
    HWND editExcludedDirs;
    HWND editThreads;
    HWND editMaxNodes;
    HWND editDisplayMax;
    HWND radioLogical;
    HWND radioPhysical;
    DlgControls() { ZeroMemory(this, sizeof(*this)); }
};

struct DialogCtx {
    FilterDialogData* data;
    HINSTANCE instance;
    HWND hwnd;
    HFONT fontNormal;
    HFONT fontSmall;
    HFONT fontBold;
    HFONT fontTitle;
    HBRUSH brushBg;
    HBRUSH brushEdit;
    DlgControls ctl;
    float scale;
    bool done;
    DialogCtx() : data(NULL), instance(NULL), hwnd(NULL), fontNormal(NULL), fontSmall(NULL), fontBold(NULL),
                  fontTitle(NULL), brushBg(NULL), brushEdit(NULL), scale(1.0f), done(false) {}
};

HFONT MakeFont(float px, bool bold, float scale) {
    LOGFONTW lf;
    ZeroMemory(&lf, sizeof(lf));
    lf.lfHeight = -(int)(px * scale + 0.5f);
    lf.lfWeight = bold ? FW_SEMIBOLD : FW_NORMAL;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfQuality = CLEARTYPE_QUALITY;
    wcscpy(lf.lfFaceName, L"Microsoft YaHei UI");
    return CreateFontIndirectW(&lf);
}

std::wstring GetText(HWND h) {
    int n = GetWindowTextLengthW(h);
    std::wstring s((size_t)n + 1, L'\0');
    if (n > 0) GetWindowTextW(h, &s[0], n + 1);
    s.resize((size_t)(n > 0 ? n : 0));
    return s;
}

std::wstring JoinList(const std::vector<std::wstring>& list, const wchar_t* sep) {
    std::wstring s;
    for (size_t i = 0; i < list.size(); ++i) { if (i) s += sep; s += list[i]; }
    return s;
}

std::wstring FormatMbValue(u64 bytes) {
    if (bytes == 0) return L"0";
    double mb = (double)bytes / (1024.0 * 1024.0);
    wchar_t buf[64];
    swprintf(buf, 64, L"%.4g", mb);
    return buf;
}

void SetCtlText(HWND parent, int id, const std::wstring& text) {
    SetDlgItemTextW(parent, id, text.c_str());
}

HWND MakeText(HWND dlg, HINSTANCE inst, HFONT font, const std::wstring& text, int x, int y, int w, int h) {
    HWND c = CreateWindowExW(0, L"STATIC", text.c_str(), WS_CHILD | WS_VISIBLE | SS_LEFT, x, y, w, h, dlg, NULL, inst, NULL);
    SendMessageW(c, WM_SETFONT, (WPARAM)font, TRUE);
    return c;
}

HWND MakeEdit(HWND dlg, HINSTANCE inst, HFONT font, int id, int x, int y, int w, int h, DWORD extraStyle = 0) {
    HWND c = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL | extraStyle,
                             x, y, w, h, dlg, (HMENU)(INT_PTR)id, inst, NULL);
    SendMessageW(c, WM_SETFONT, (WPARAM)font, TRUE);
    return c;
}

HWND MakeCheck(HWND dlg, HINSTANCE inst, HFONT font, int id, const std::wstring& text, int x, int y, int w, int h) {
    HWND c = CreateWindowExW(0, L"BUTTON", text.c_str(), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                             x, y, w, h, dlg, (HMENU)(INT_PTR)id, inst, NULL);
    SendMessageW(c, WM_SETFONT, (WPARAM)font, TRUE);
    return c;
}

void ResetFilterFields(DialogCtx& ctx) {
    // 只重置过滤项，不直接动 filter；线程数、排除目录和两个上限也保持不动。
    SetDlgItemTextW(ctx.hwnd, ID_MIN_MB, L"0");
    SetDlgItemTextW(ctx.hwnd, ID_INCLUDE, L"");
    SetDlgItemTextW(ctx.hwnd, ID_EXCLUDE, L"");
    SendDlgItemMessageW(ctx.hwnd, ID_HIDDEN, BM_SETCHECK, BST_CHECKED, 0);
    SendDlgItemMessageW(ctx.hwnd, ID_SYSTEM, BM_SETCHECK, BST_CHECKED, 0);
    SetDlgItemTextW(ctx.hwnd, ID_FROM, L"");
    SetDlgItemTextW(ctx.hwnd, ID_TO, L"");
}

std::vector<std::wstring> SplitLines(const std::wstring& text) {
    std::vector<std::wstring> out;
    std::wstring cur;
    // 末尾补一个虚拟换行，循环用 <= size() 时最后一行也能被收进去。
    for (size_t i = 0; i <= text.size(); ++i) {
        wchar_t c = i < text.size() ? text[i] : L'\n';
        if (c == L'\n' || c == L'\r') {
            std::wstring t = Trim(cur);
            if (!t.empty()) out.push_back(t);
            cur.clear();
        } else cur.push_back(c);
    }
    return out;
}

bool ParseDouble(const std::wstring& s, double& out) {
    std::wstring t = Trim(s);
    // 空串按 0 处理，其余必须整串都能解析成数字，不能有别的尾巴。
    if (t.empty()) { out = 0.0; return true; }
    errno = 0;
    wchar_t* end = NULL;
    double v = wcstod(t.c_str(), &end);
    if (end == t.c_str() || errno == ERANGE) return false;
    while (end && *end && (*end == L' ' || *end == L'\t')) ++end;
    if (end && *end) return false;
    out = v;
    return true;
}

bool ParseIntRange(const std::wstring& s, int lo, int hi, int& out) {
    std::wstring t = Trim(s);
    if (t.empty()) return false;
    wchar_t* end = NULL;
    long v = wcstol(t.c_str(), &end, 10);
    if (end == t.c_str() || (end && *end)) return false;
    if (v < lo || v > hi) return false;
    out = (int)v;
    return true;
}

bool ParseU64Range(const std::wstring& s, u64 lo, u64 hi, u64& out) {
    std::wstring t = Trim(s);
    // wcstoull 遇到负号会回绕成很大的正数，这里先挡掉。
    if (t.empty() || t[0] == L'-') return false;
    errno = 0;
    wchar_t* end = NULL;
    unsigned long long v = wcstoull(t.c_str(), &end, 10);
    if (end == t.c_str() || (end && *end) || errno == ERANGE) return false;
    if (v < lo || v > hi) return false;
    out = (u64)v;
    return true;
}

void ApplyDialog(DialogCtx& ctx) {
    if (!ctx.data) return;
    std::wstring err;
    // 先校验全部输入，都通过才回写 data；任何一项出错都留在窗口里。
    double mb = 0.0;
    if (!ParseDouble(GetText(ctx.ctl.editMinMb), mb) || mb < 0.0 || mb > 1000000000.0) {
        MessageBoxW(ctx.hwnd, L"最小文件大小请输入不小于 0 的数字（单位 MB）。", L"输入有误", MB_OK | MB_ICONWARNING);
        SetFocus(ctx.ctl.editMinMb);
        return;
    }
    int from = 0, to = 0;
    std::wstring fromText = Trim(GetText(ctx.ctl.editFrom));
    std::wstring toText = Trim(GetText(ctx.ctl.editTo));
    if (!fromText.empty()) {
        from = ParseYmd(fromText);
        if (from <= 0) { MessageBoxW(ctx.hwnd, L"起始日期格式应为 YYYY-MM-DD，或留空表示不限。", L"输入有误", MB_OK | MB_ICONWARNING); SetFocus(ctx.ctl.editFrom); return; }
    }
    if (!toText.empty()) {
        to = ParseYmd(toText);
        if (to <= 0) { MessageBoxW(ctx.hwnd, L"结束日期格式应为 YYYY-MM-DD，或留空表示不限。", L"输入有误", MB_OK | MB_ICONWARNING); SetFocus(ctx.ctl.editTo); return; }
    }
    if (from > 0 && to > 0 && from > to) {
        MessageBoxW(ctx.hwnd, L"起始日期不能晚于结束日期。", L"输入有误", MB_OK | MB_ICONWARNING);
        return;
    }
    int threads = 4;
    if (!ParseIntRange(GetText(ctx.ctl.editThreads), 1, 32, threads)) {
        MessageBoxW(ctx.hwnd, L"扫描线程数请输入 1 到 32 之间的整数。", L"输入有误", MB_OK | MB_ICONWARNING);
        SetFocus(ctx.ctl.editThreads);
        return;
    }
    u64 maxNodes = 0;
    if (!ParseU64Range(GetText(ctx.ctl.editMaxNodes), 0, 50000000ULL, maxNodes) || (maxNodes > 0 && maxNodes < 1000)) {
        MessageBoxW(ctx.hwnd, L"节点上限请输入 0（不限制）或不小于 1000 的整数。\n0 表示不聚合，所有文件都保留为独立节点。", L"输入有误", MB_OK | MB_ICONWARNING);
        SetFocus(ctx.ctl.editMaxNodes);
        return;
    }
    int displayMax = 0;
    // 每层显示上限不接受 1：0 表示不聚合，其余至少为 2。
    if (!ParseIntRange(GetText(ctx.ctl.editDisplayMax), 0, 2000000, displayMax) || displayMax == 1) {
        MessageBoxW(ctx.hwnd, L"每层显示上限请输入 0（不聚合，全部显示）或不小于 2 的整数。", L"输入有误", MB_OK | MB_ICONWARNING);
        SetFocus(ctx.ctl.editDisplayMax);
        return;
    }
    FilterOptions f;
    f.minFileSize = (u64)(mb * 1024.0 * 1024.0 + 0.5);
    f.includeExt = NormalizeExtensionList(GetText(ctx.ctl.editInclude));
    f.excludeExt = NormalizeExtensionList(GetText(ctx.ctl.editExclude));
    f.showHidden = SendMessageW(ctx.ctl.chkHidden, BM_GETCHECK, 0, 0) == BST_CHECKED;
    f.showSystem = SendMessageW(ctx.ctl.chkSystem, BM_GETCHECK, 0, 0) == BST_CHECKED;
    f.fromYmd = from;
    f.toYmd = to;

    ctx.data->filter = f;
    ctx.data->useLogical = SendMessageW(ctx.ctl.radioLogical, BM_GETCHECK, 0, 0) == BST_CHECKED;
    ctx.data->threadCount = threads;
    ctx.data->excludeDirPatterns = SplitLines(GetText(ctx.ctl.editExcludedDirs));
    ctx.data->maxNodes = maxNodes;
    ctx.data->displayMaxChildren = displayMax;
    ctx.data->accepted = true;
    ctx.done = true;
    DestroyWindow(ctx.hwnd);
}

LRESULT CALLBACK DialogWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    DialogCtx* ctx = NULL;
    if (msg == WM_NCCREATE) {
        CREATESTRUCTW* cs = (CREATESTRUCTW*)lp;
        ctx = (DialogCtx*)cs->lpCreateParams;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)ctx);
        if (ctx) ctx->hwnd = hwnd;
    } else {
        ctx = (DialogCtx*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    }
    if (!ctx) return DefWindowProcW(hwnd, msg, wp, lp);
    switch (msg) {
        case WM_COMMAND: {
            int id = LOWORD(wp);
            if (id == IDOK) { ApplyDialog(*ctx); return 0; }
            if (id == IDCANCEL) { ctx->done = true; DestroyWindow(hwnd); return 0; }
            if (id == ID_RESET) { ResetFilterFields(*ctx); return 0; }
            return 0;
        }
        case WM_CLOSE:
            ctx->done = true;
            DestroyWindow(hwnd);
            return 0;
        case WM_CTLCOLORSTATIC: {
            // 静态文本默认用系统配色，这里统一改成白底、深灰字。
            HDC hdc = (HDC)wp;
            SetTextColor(hdc, RGB(71, 85, 105));
            SetBkColor(hdc, RGB(255, 255, 255));
            if (ctx->brushBg) return (LRESULT)ctx->brushBg;
            return (LRESULT)GetStockObject(WHITE_BRUSH);
        }
        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORLISTBOX: {
            HDC hdc = (HDC)wp;
            SetTextColor(hdc, RGB(23, 32, 51));
            SetBkColor(hdc, RGB(255, 255, 255));
            if (ctx->brushEdit) return (LRESULT)ctx->brushEdit;
            return (LRESULT)GetStockObject(WHITE_BRUSH);
        }
        case WM_ERASEBKGND: {
            // 窗口类没设背景画刷，白底在这里自己铺。
            HDC hdc = (HDC)wp;
            RECT rc; GetClientRect(hwnd, &rc);
            HBRUSH br = CreateSolidBrush(RGB(255, 255, 255));
            FillRect(hdc, &rc, br);
            DeleteObject(br);
            return 1;
        }
        case WM_NCDESTROY:
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

void RegisterDialogClass(HINSTANCE inst) {
    static bool registered = false;
    if (registered) return;
    WNDCLASSEXW wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = DialogWndProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = NULL;
    wc.lpszClassName = kDialogClass;
    RegisterClassExW(&wc);
    registered = true;
}

} // namespace

bool ShowFilterDialog(HWND parent, HINSTANCE instance, float scale, FilterDialogData& data) {
    if (scale < 0.5f) scale = 1.0f;
    RegisterDialogClass(instance);
    DialogCtx ctx;
    ctx.data = &data;
    ctx.instance = instance;
    ctx.scale = scale;
    ctx.fontNormal = MakeFont(13.0f, false, scale);
    ctx.fontSmall = MakeFont(11.0f, false, scale);
    ctx.fontBold = MakeFont(13.0f, true, scale);
    ctx.fontTitle = MakeFont(15.0f, true, scale);
    ctx.brushBg = CreateSolidBrush(RGB(255, 255, 255));
    ctx.brushEdit = CreateSolidBrush(RGB(255, 255, 255));

    DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    DWORD exStyle = WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT;
    RECT rc;
    rc.left = 0; rc.top = 0; rc.right = (LONG)(720 * scale + 0.5f); rc.bottom = (LONG)(626 * scale + 0.5f);
    AdjustWindowRectEx(&rc, style, FALSE, exStyle);
    int w = rc.right - rc.left, h = rc.bottom - rc.top;
    RECT prc;
    GetWindowRect(parent, &prc);
    int px = prc.left + ((prc.right - prc.left) - w) / 2;
    int py = prc.top + ((prc.bottom - prc.top) - h) / 2;
    if (px < 0) px = 0;
    if (py < 0) py = 0;

    ctx.hwnd = CreateWindowExW(exStyle, kDialogClass, L"过滤与扫描设置", style, px, py, w, h, parent, NULL, instance, &ctx);
    if (!ctx.hwnd) {
        DeleteObject(ctx.fontNormal); DeleteObject(ctx.fontSmall); DeleteObject(ctx.fontBold); DeleteObject(ctx.fontTitle);
        DeleteObject(ctx.brushBg); DeleteObject(ctx.brushEdit);
        return false;
    }

    int S = (int)(scale + 0.5f);
    auto X = [scale](float v) -> int { return (int)(v * scale + 0.5f); };

    // 控件按 720×626 DIP 手工排版，统一乘 scale 适配 DPI；改文案时留意别和输入框重叠。
    MakeText(ctx.hwnd, instance, ctx.fontTitle, L"过滤与扫描设置", X(24), X(14), X(400), X(24));
    MakeText(ctx.hwnd, instance, ctx.fontBold, L"过滤条件（应用后立即重新布局）", X(24), X(48), X(500), X(20));
    MakeText(ctx.hwnd, instance, ctx.fontNormal, L"最小文件大小", X(24), X(82), X(130), X(20));
    MakeText(ctx.hwnd, instance, ctx.fontSmall, L"MB（0 表示不限）", X(280), X(84), X(200), X(18));
    MakeText(ctx.hwnd, instance, ctx.fontNormal, L"包含扩展名", X(24), X(116), X(120), X(20));
    MakeText(ctx.hwnd, instance, ctx.fontSmall, L"用分号或逗号分隔，例如 mp4;mkv;jpg；留空表示不限", X(140), X(142), X(520), X(18));
    MakeText(ctx.hwnd, instance, ctx.fontNormal, L"排除扩展名", X(24), X(170), X(120), X(20));
    MakeText(ctx.hwnd, instance, ctx.fontSmall, L"例如 tmp;log;bak；匹配的文件不参与统计与布局", X(140), X(196), X(520), X(18));
    MakeText(ctx.hwnd, instance, ctx.fontNormal, L"起始日期", X(24), X(256), X(80), X(20));
    MakeText(ctx.hwnd, instance, ctx.fontNormal, L"结束日期", X(300), X(256), X(80), X(20));
    MakeText(ctx.hwnd, instance, ctx.fontSmall, L"YYYY-MM-DD，留空表示不限", X(540), X(258), X(170), X(18));

    MakeText(ctx.hwnd, instance, ctx.fontBold, L"扫描与显示设置", X(24), X(292), X(520), X(20));
    MakeText(ctx.hwnd, instance, ctx.fontNormal, L"排除目录名", X(24), X(326), X(110), X(20));
    MakeText(ctx.hwnd, instance, ctx.fontSmall, L"每行一个目录名，支持 * 和 ?，例如 $Recycle.Bin、System Volume Information、node_modules", X(136), X(414), X(570), X(18));
    MakeText(ctx.hwnd, instance, ctx.fontNormal, L"扫描线程数", X(24), X(442), X(100), X(20));
    MakeText(ctx.hwnd, instance, ctx.fontSmall, L"1–32（下次扫描生效）", X(220), X(444), X(170), X(18));
    MakeText(ctx.hwnd, instance, ctx.fontNormal, L"大小口径", X(400), X(442), X(70), X(20));
    MakeText(ctx.hwnd, instance, ctx.fontNormal, L"节点上限", X(24), X(472), X(84), X(20));
    MakeText(ctx.hwnd, instance, ctx.fontSmall, L"0 = 不限制", X(212), X(472), X(96), X(18));
    MakeText(ctx.hwnd, instance, ctx.fontNormal, L"每层显示上限", X(320), X(472), X(96), X(20));
    MakeText(ctx.hwnd, instance, ctx.fontSmall, L"0 = 不聚合", X(508), X(472), X(96), X(18));
    MakeText(ctx.hwnd, instance, ctx.fontSmall, L"节点上限：0 = 不限制；超过上限的小文件会在所属目录聚合为“其他（N 项）”。\n每层显示上限：0 = 不聚合（全部显示）；超过上限时，该层较小项合并显示为“其他 N 项”。", X(24), X(496), X(660), X(36));
    MakeText(ctx.hwnd, instance, ctx.fontSmall, L"过滤与大小口径立即生效；每层显示上限立即生效；线程数、排除目录、节点上限在下次扫描/刷新时生效。", X(24), X(536), X(660), X(18));

    int editH = X(25);
    ctx.ctl.editMinMb = MakeEdit(ctx.hwnd, instance, ctx.fontNormal, ID_MIN_MB, X(140), X(78), X(130), editH);
    SendMessageW(ctx.ctl.editMinMb, EM_SETLIMITTEXT, 24, 0);
    ctx.ctl.editInclude = MakeEdit(ctx.hwnd, instance, ctx.fontNormal, ID_INCLUDE, X(140), X(112), X(556), editH);
    ctx.ctl.editExclude = MakeEdit(ctx.hwnd, instance, ctx.fontNormal, ID_EXCLUDE, X(140), X(166), X(556), editH);
    ctx.ctl.chkHidden = MakeCheck(ctx.hwnd, instance, ctx.fontNormal, ID_HIDDEN, L"显示隐藏文件（含隐藏目录）", X(24), X(222), X(290), X(24));
    ctx.ctl.chkSystem = MakeCheck(ctx.hwnd, instance, ctx.fontNormal, ID_SYSTEM, L"显示系统文件（含系统目录）", X(330), X(222), X(290), X(24));
    ctx.ctl.editFrom = MakeEdit(ctx.hwnd, instance, ctx.fontNormal, ID_FROM, X(110), X(252), X(140), editH);
    ctx.ctl.editTo = MakeEdit(ctx.hwnd, instance, ctx.fontNormal, ID_TO, X(386), X(252), X(140), editH);
    ctx.ctl.editExcludedDirs = MakeEdit(ctx.hwnd, instance, ctx.fontNormal, ID_EXCLUDED_DIRS, X(136), X(322), X(560), X(84), ES_MULTILINE | ES_WANTRETURN | ES_AUTOVSCROLL | WS_VSCROLL);
    ctx.ctl.editThreads = MakeEdit(ctx.hwnd, instance, ctx.fontNormal, ID_THREADS, X(136), X(438), X(70), editH);
    SendMessageW(ctx.ctl.editThreads, EM_SETLIMITTEXT, 3, 0);
    ctx.ctl.radioLogical = CreateWindowExW(0, L"BUTTON", L"逻辑大小", WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_GROUP | BS_AUTORADIOBUTTON,
                                           X(478), X(438), X(100), X(24), ctx.hwnd, (HMENU)(INT_PTR)ID_LOGICAL, instance, NULL);
    SendMessageW(ctx.ctl.radioLogical, WM_SETFONT, (WPARAM)ctx.fontNormal, TRUE);
    ctx.ctl.radioPhysical = CreateWindowExW(0, L"BUTTON", L"占用空间", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTORADIOBUTTON,
                                            X(584), X(438), X(105), X(24), ctx.hwnd, (HMENU)(INT_PTR)ID_PHYSICAL, instance, NULL);
    SendMessageW(ctx.ctl.radioPhysical, WM_SETFONT, (WPARAM)ctx.fontNormal, TRUE);
    ctx.ctl.editMaxNodes = MakeEdit(ctx.hwnd, instance, ctx.fontNormal, ID_MAX_NODES, X(112), X(466), X(92), editH);
    SendMessageW(ctx.ctl.editMaxNodes, EM_SETLIMITTEXT, 10, 0);
    ctx.ctl.editDisplayMax = MakeEdit(ctx.hwnd, instance, ctx.fontNormal, ID_DISPLAY_MAX, X(424), X(466), X(76), editH);
    SendMessageW(ctx.ctl.editDisplayMax, EM_SETLIMITTEXT, 8, 0);

    // 底部按钮：重置过滤、取消、应用（默认按钮）。
    int btnY = X(576);
    int btnH = X(31);
    HWND btnReset = CreateWindowExW(0, L"BUTTON", L"重置过滤", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                    X(24), btnY, X(104), btnH, ctx.hwnd, (HMENU)(INT_PTR)ID_RESET, instance, NULL);
    SendMessageW(btnReset, WM_SETFONT, (WPARAM)ctx.fontNormal, TRUE);
    HWND btnCancel = CreateWindowExW(0, L"BUTTON", L"取消", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                     X(504), btnY, X(90), btnH, ctx.hwnd, (HMENU)(INT_PTR)IDCANCEL, instance, NULL);
    SendMessageW(btnCancel, WM_SETFONT, (WPARAM)ctx.fontNormal, TRUE);
    HWND btnApply = CreateWindowExW(0, L"BUTTON", L"应用", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                                    X(606), btnY, X(90), btnH, ctx.hwnd, (HMENU)(INT_PTR)IDOK, instance, NULL);
    SendMessageW(btnApply, WM_SETFONT, (WPARAM)ctx.fontNormal, TRUE);

    // 把当前设置回填到各个控件。
    const FilterOptions& f = data.filter;
    SetDlgItemTextW(ctx.hwnd, ID_MIN_MB, FormatMbValue(f.minFileSize).c_str());
    SetDlgItemTextW(ctx.hwnd, ID_INCLUDE, JoinList(f.includeExt, L"; ").c_str());
    SetDlgItemTextW(ctx.hwnd, ID_EXCLUDE, JoinList(f.excludeExt, L"; ").c_str());
    SetDlgItemTextW(ctx.hwnd, ID_FROM, FormatYmd(f.fromYmd).c_str());
    SetDlgItemTextW(ctx.hwnd, ID_TO, FormatYmd(f.toYmd).c_str());
    SetDlgItemTextW(ctx.hwnd, ID_EXCLUDED_DIRS, JoinList(data.excludeDirPatterns, L"\r\n").c_str());
    wchar_t tbuf[32]; swprintf(tbuf, 32, L"%d", data.threadCount);
    SetDlgItemTextW(ctx.hwnd, ID_THREADS, tbuf);
    wchar_t nbuf[32]; swprintf(nbuf, 32, L"%llu", (unsigned long long)data.maxNodes);
    SetDlgItemTextW(ctx.hwnd, ID_MAX_NODES, nbuf);
    wchar_t dbuf[32]; swprintf(dbuf, 32, L"%d", data.displayMaxChildren);
    SetDlgItemTextW(ctx.hwnd, ID_DISPLAY_MAX, dbuf);
    SendDlgItemMessageW(ctx.hwnd, ID_HIDDEN, BM_SETCHECK, f.showHidden ? BST_CHECKED : BST_UNCHECKED, 0);
    SendDlgItemMessageW(ctx.hwnd, ID_SYSTEM, BM_SETCHECK, f.showSystem ? BST_CHECKED : BST_UNCHECKED, 0);
    SendDlgItemMessageW(ctx.hwnd, ID_LOGICAL, BM_SETCHECK, data.useLogical ? BST_CHECKED : BST_UNCHECKED, 0);
    SendDlgItemMessageW(ctx.hwnd, ID_PHYSICAL, BM_SETCHECK, data.useLogical ? BST_UNCHECKED : BST_CHECKED, 0);

    // 没用 DialogBox 资源：禁用父窗口 + 自建消息循环；IsDialogMessage 处理 Tab、回车和 Esc。
    EnableWindow(parent, FALSE);
    ShowWindow(ctx.hwnd, SW_SHOW);
    UpdateWindow(ctx.hwnd);
    SetForegroundWindow(ctx.hwnd);
    SetFocus(ctx.ctl.editMinMb);

    MSG msg;
    bool quit = false;
    while (IsWindow(ctx.hwnd) && !quit) {
        BOOL r = GetMessageW(&msg, NULL, 0, 0);
        if (r <= 0) { quit = true; break; }
        if (IsDialogMessageW(ctx.hwnd, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (IsWindow(ctx.hwnd)) DestroyWindow(ctx.hwnd);
    EnableWindow(parent, TRUE);
    SetForegroundWindow(parent);

    DeleteObject(ctx.fontNormal); DeleteObject(ctx.fontSmall); DeleteObject(ctx.fontBold); DeleteObject(ctx.fontTitle);
    DeleteObject(ctx.brushBg); DeleteObject(ctx.brushEdit);
    return data.accepted;
}

} // namespace sr
