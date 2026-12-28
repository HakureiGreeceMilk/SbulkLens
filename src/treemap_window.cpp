// Treemap 子窗口：场景缓存、鼠标交互、tooltip 与扫描/空状态页。
#include "treemap_window.h"
#include "render.h"
#include "theme.h"
#include <windowsx.h>
#include <algorithm>
#include <cstdio>
#include <cmath>

namespace sr {

namespace {
const wchar_t* kTreemapClass = L"SbulkLensTreemap";
const wchar_t* kTipClass = L"SbulkLensTip";
const float kTipWidthDip = 376.0f;
const float kTipHeightDip = 156.0f;

float F(float v) { return v; }
} // namespace

TreemapWindow::TreemapWindow(TreemapHost* host)
    : m_host(host), m_hwnd(NULL), m_tip(NULL), m_instance(NULL), m_scale(1.0f),
      m_cacheDC(NULL), m_cacheBmp(NULL), m_cacheOld(NULL), m_cacheW(0), m_cacheH(0),
      m_hover(-1), m_cursorKind(-1), m_tracking(false), m_tipAccent(CAT_OTHER) {
    m_tipAccent = theme::CategoryColor(CAT_OTHER);
}

TreemapWindow::~TreemapWindow() {
    DestroyCache();
    if (m_tip && IsWindow(m_tip)) DestroyWindow(m_tip);
    m_tip = NULL;
    if (m_hwnd && IsWindow(m_hwnd)) DestroyWindow(m_hwnd);
    m_hwnd = NULL;
}

void TreemapWindow::DestroyCache() {
    if (m_cacheDC) {
        if (m_cacheOld) SelectObject(m_cacheDC, m_cacheOld);
        DeleteDC(m_cacheDC);
        m_cacheDC = NULL;
    }
    if (m_cacheBmp) { DeleteObject(m_cacheBmp); m_cacheBmp = NULL; m_cacheOld = NULL; }
    m_cacheW = 0;
    m_cacheH = 0;
}

HWND TreemapWindow::Create(HWND parent, HINSTANCE instance, float scale) {
    m_instance = instance;
    m_scale = scale;
    WNDCLASSEXW wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = &TreemapWindow::WndProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = NULL;
    wc.lpszClassName = kTreemapClass;
    RegisterClassExW(&wc);
    m_hwnd = CreateWindowExW(0, kTreemapClass, L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS, 0, 0, 10, 10, parent, NULL, instance, this);
    return m_hwnd;
}

void TreemapWindow::Invalidate() {
    if (m_hwnd) InvalidateRect(m_hwnd, NULL, FALSE);
}

void TreemapWindow::HideTip() {
    if (m_tip && IsWindow(m_tip)) ShowWindow(m_tip, SW_HIDE);
}

void TreemapWindow::SetScale(float scale) {
    if (scale < 0.5f) scale = 1.0f;
    if (std::fabs(scale - m_scale) < 0.01f) return;
    m_scale = scale;
    if (m_tip && IsWindow(m_tip)) { DestroyWindow(m_tip); m_tip = NULL; }
    ReloadScene();
}

void TreemapWindow::ClearScene() {
    m_scene.Clear();
    DestroyCache();
    m_hover = -1;
    HideTip();
    Invalidate();
}

void TreemapWindow::ReloadScene() {
    if (!m_hwnd) return;
    m_hover = -1;
    HideTip();
    if (m_host && m_host->TmScanning()) {
        m_scene.Clear();
        DestroyCache();
        Invalidate();
        return;
    }
    const ViewTree* view = m_host ? m_host->TmView() : NULL;
    const ScanResult* scan = m_host ? m_host->TmScan() : NULL;
    RECT rc;
    GetClientRect(m_hwnd, &rc);
    int w = rc.right - rc.left, h = rc.bottom - rc.top;
    if (!view || !scan || view->nodes.empty() || w <= 2 || h <= 2) {
        m_scene.Clear();
        DestroyCache();
        Invalidate();
        return;
    }
    SceneOptions so;
    so.useLogical = m_host->TmUseLogical();
    so.scale = m_scale;
    so.maxChildrenPerLevel = m_host->TmMaxChildren();
    so.maxDepth = 6;
    RectF bounds(0, 0, (float)w, (float)h);
    int rootView = m_host->TmZoomRoot();
    BuildTreemapScene(*view, rootView, bounds, so, m_scene);
    RebuildCache();
    Invalidate();
}

void TreemapWindow::RebuildCache() {
    DestroyCache();
    if (!m_host || m_scene.items.empty()) return;
    const ViewTree* view = m_host->TmView();
    const ScanResult* scan = m_host->TmScan();
    if (!view || !scan) return;
    RECT rc;
    GetClientRect(m_hwnd, &rc);
    int w = rc.right - rc.left, h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) return;
    // 场景画进与客户区等大的 DIB；Graphics 先于缓存 DC 析构，WM_PAINT 只做 BitBlt。
    BITMAPINFO bmi;
    ZeroMemory(&bmi, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* bits = NULL;
    HBITMAP bmp = CreateDIBSection(NULL, &bmi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!bmp) return;
    HDC dc = CreateCompatibleDC(NULL);
    if (!dc) { DeleteObject(bmp); return; }
    HBITMAP old = (HBITMAP)SelectObject(dc, bmp);
    {
        Gdiplus::Graphics g(dc);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);
        RenderTreemap(g, m_scene, *view, *scan, m_host->TmUseLogical(), m_scale);
    }
    m_cacheDC = dc;
    m_cacheBmp = bmp;
    m_cacheOld = old;
    m_cacheW = w;
    m_cacheH = h;
}

void TreemapWindow::OnSize(int w, int h) {
    if (m_hwnd) {
        int radius = (int)(10.0f * m_scale + 0.5f);
        HRGN rgn = CreateRoundRectRgn(0, 0, w + 1, h + 1, radius * 2, radius * 2);
        // SetWindowRgn 成功后区域归系统管理，不能再 DeleteObject。
        if (rgn) SetWindowRgn(m_hwnd, rgn, TRUE);
    }
    ReloadScene();
}

bool TreemapWindow::ExportCurrentPng(const std::wstring& path, std::wstring* errorOut) {
    if (!m_host) return false;
    if (m_host->TmScanning()) { if (errorOut) *errorOut = L"扫描进行中，完成后再导出 Treemap。"; return false; }
    const ViewTree* view = m_host->TmView();
    const ScanResult* scan = m_host->TmScan();
    if (!view || !scan || m_scene.items.empty()) { if (errorOut) *errorOut = L"当前没有可导出的 Treemap。"; return false; }
    return ExportTreemapPng(m_scene, *view, *scan, m_host->TmUseLogical(), m_scale, path, errorOut);
}

LRESULT CALLBACK TreemapWindow::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    TreemapWindow* self = NULL;
    if (msg == WM_NCCREATE) {
        CREATESTRUCTW* cs = (CREATESTRUCTW*)lp;
        self = (TreemapWindow*)cs->lpCreateParams;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)self);
        if (self) self->m_hwnd = hwnd;
    } else {
        self = (TreemapWindow*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    }
    if (self) return self->HandleMessage(hwnd, msg, wp, lp);
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT CALLBACK TreemapWindow::TipWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    TreemapWindow* self = (TreemapWindow*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (self) return self->HandleTipMessage(hwnd, msg, wp, lp);
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void TreemapWindow::EnsureTipWindow() {
    // 提示窗首次悬停时才建；自绘弹窗代替系统 Tooltip，圆角和路径换行都得自己画，WS_EX_NOACTIVATE 避免抢焦点。
    if (m_tip && IsWindow(m_tip)) {
        int tw = (int)(kTipWidthDip * m_scale + 0.5f);
        int th = (int)(kTipHeightDip * m_scale + 0.5f);
        RECT rc; GetWindowRect(m_tip, &rc);
        if ((rc.right - rc.left) != tw || (rc.bottom - rc.top) != th) {
            SetWindowPos(m_tip, NULL, 0, 0, tw, th, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
            int radius = (int)(11.0f * m_scale + 0.5f);
            HRGN rgn = CreateRoundRectRgn(0, 0, tw + 1, th + 1, radius * 2, radius * 2);
            if (rgn) SetWindowRgn(m_tip, rgn, TRUE);
        }
        return;
    }
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc;
        ZeroMemory(&wc, sizeof(wc));
        wc.cbSize = sizeof(wc);
        // 不使用 CS_DROPSHADOW：带阴影的顶层弹窗每次移动都会迫使 DWM 重算阴影，导致悬浮窗拖动卡顿。
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = &TreemapWindow::TipWndProc;
        wc.hInstance = m_instance;
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = NULL;
        wc.lpszClassName = kTipClass;
        RegisterClassExW(&wc);
        registered = true;
    }
    int tw = (int)(kTipWidthDip * m_scale + 0.5f);
    int th = (int)(kTipHeightDip * m_scale + 0.5f);
    m_tip = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT,
                            kTipClass, L"", WS_POPUP, 0, 0, tw, th, m_hwnd, NULL, m_instance, NULL);
    if (m_tip) {
        SetWindowLongPtrW(m_tip, GWLP_USERDATA, (LONG_PTR)this);
        int radius = (int)(11.0f * m_scale + 0.5f);
        HRGN rgn = CreateRoundRectRgn(0, 0, tw + 1, th + 1, radius * 2, radius * 2);
        if (rgn) SetWindowRgn(m_tip, rgn, TRUE);
    }
}

void TreemapWindow::PlaceTip() {
    if (!m_tip || !IsWindow(m_tip)) return;
    // 默认贴光标右下；靠近屏幕边缘就翻到另一侧，并夹在当前显示器工作区内。
    RECT wr;
    GetWindowRect(m_tip, &wr);
    int tw = wr.right - wr.left, th = wr.bottom - wr.top;
    POINT pt;
    GetCursorPos(&pt);
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi;
    mi.cbSize = sizeof(mi);
    RECT work;
    if (mon && GetMonitorInfoW(mon, &mi)) work = mi.rcWork;
    else { work.left = 0; work.top = 0; work.right = GetSystemMetrics(SM_CXSCREEN); work.bottom = GetSystemMetrics(SM_CYSCREEN); }
    int x = pt.x + (int)(18.0f * m_scale);
    int y = pt.y + (int)(22.0f * m_scale);
    if (x + tw > work.right - 8) x = pt.x - tw - (int)(16.0f * m_scale);
    if (y + th > work.bottom - 8) y = pt.y - th - (int)(16.0f * m_scale);
    if (x < work.left + 8) x = work.left + 8;
    if (y < work.top + 8) y = work.top + 8;
    // 仅位置变化或首次显示时移动；已可见时保持 Z 序（SWP_NOZORDER）且不带 SWP_SHOWWINDOW，
    // 让 DWM 直接平移已有窗口表面，不重算层级也不触发窗口内容重绘。
    bool visible = IsWindowVisible(m_tip) != 0;
    if (!visible || wr.left != x || wr.top != y) {
        if (visible) {
            SetWindowPos(m_tip, NULL, x, y, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOREDRAW);
        } else {
            SetWindowPos(m_tip, HWND_TOPMOST, x, y, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        }
    }
}

void TreemapWindow::UpdateTip(int sceneIndex) {
    if (!m_host) return;
    const ViewTree* view = m_host->TmView();
    const ScanResult* scan = m_host->TmScan();
    if (!view || !scan || sceneIndex < 0 || sceneIndex >= (int)m_scene.items.size()) { HideTip(); return; }
    const TreemapItem& item = m_scene.items[(size_t)sceneIndex];
    bool useLogical = m_host->TmUseLogical();
    m_tipTitle = SceneItemName(m_scene, *view, *scan, item);
    m_tipSize = SceneItemSizeText(m_scene, *view, *scan, item, useLogical);
    if (item.synthetic) {
        const Node* pn = ViewSourceNode(*view, *scan, item.parentView);
        // 聚合项没有真实路径，路径栏退回父目录；占比用聚合大小除以父目录大小。
        m_tipPath = pn ? pn->path : L"";
        double pct = 0.0;
        if (item.parentView >= 0 && item.parentView < (int)view->nodes.size()) {
            u64 parentSize = ViewNodeSize(view->nodes[(size_t)item.parentView], useLogical);
            if (parentSize > 0) pct = (double)item.size / (double)parentSize;
        }
        m_tipMeta = L"占父级 " + FormatPercent(pct) + L"  ·  文件 " + FormatCount(item.syntheticCount) + L" 个  ·  界面聚合";
        m_tipHint = L"更小项目的显示聚合，可配合过滤或下钻查看";
        m_tipAccent = theme::CategoryColor(CAT_OTHER);
    } else {
        const Node* node = ViewSourceNode(*view, *scan, item.viewIndex);
        const ViewNode* vn = (item.viewIndex >= 0 && item.viewIndex < (int)view->nodes.size()) ? &view->nodes[(size_t)item.viewIndex] : NULL;
        m_tipPath = node ? node->path : L"";
        double pct = 0.0;
        if (vn && vn->parent >= 0) {
            u64 parentSize = ViewNodeSize(view->nodes[(size_t)vn->parent], useLogical);
            if (parentSize > 0) pct = (double)ViewNodeSize(*vn, useLogical) / (double)parentSize;
        }
        m_tipMeta = L"占父级 " + FormatPercent(pct) + L"  ·  文件 " + FormatCount(vn ? vn->fileCount : 0) + L" 个" +
                    ((vn && vn->isDirectory()) ? L"  ·  文件夹" : L"");
        if (vn && vn->isDirectory()) m_tipHint = L"单击进入该文件夹  ·  右键查看更多操作";
        else m_tipHint = L"单击选中  ·  右键查看更多操作";
        m_tipAccent = theme::CategoryColor((vn && !vn->isDirectory()) ? vn->category : CAT_FOLDER);
    }
    EnsureTipWindow();
    if (m_tip) {
        // 立即同步画出最新文案，再移动到目标位置，避免排队等 WM_PAINT 导致看到旧内容或空白。
        RedrawWindow(m_tip, NULL, NULL, RDW_INVALIDATE | RDW_UPDATENOW | RDW_NOERASE);
        PlaceTip();
    }
}

void TreemapWindow::UpdateCursor(int sceneIndex) {
    int kind = 0;
    if (sceneIndex >= 0 && sceneIndex < (int)m_scene.items.size() && m_scene.items[(size_t)sceneIndex].canDrill) {
        kind = 1;
    }
    if (kind == m_cursorKind) return;
    m_cursorKind = kind;
    SetCursor(LoadCursor(NULL, kind == 1 ? IDC_HAND : IDC_ARROW));
}

void TreemapWindow::InvalidateHoverRegion(int oldIndex, int newIndex) {
    // 只失效旧、新高亮矩形的并集区域，避免整个 Treemap 子窗口重绘。
    RECT rc;
    ZeroMemory(&rc, sizeof(rc));
    bool has = false;
    const int indices[2] = { oldIndex, newIndex };
    for (int k = 0; k < 2; ++k) {
        int idx = indices[k];
        if (idx < 0 || idx >= (int)m_scene.items.size()) continue;
        const RectF& r = m_scene.items[(size_t)idx].rect;
        RECT ir = { (int)std::floor(r.x), (int)std::floor(r.y), (int)std::ceil(r.x + r.w), (int)std::ceil(r.y + r.h) };
        if (!has) { rc = ir; has = true; }
        else {
            rc.left = std::min(rc.left, ir.left);
            rc.top = std::min(rc.top, ir.top);
            rc.right = std::max(rc.right, ir.right);
            rc.bottom = std::max(rc.bottom, ir.bottom);
        }
    }
    if (!has) return;
    InflateRect(&rc, 10, 10);
    RECT client;
    GetClientRect(m_hwnd, &client);
    RECT clipped;
    if (!IntersectRect(&clipped, &rc, &client) || clipped.right <= clipped.left || clipped.bottom <= clipped.top) return;
    // 立即同步重绘高亮区域：连续 WM_MOUSEMOVE 会挤占队列使普通 WM_PAINT 延后，导致方块描边卡顿/慢半拍。
    RedrawWindow(m_hwnd, &clipped, NULL, RDW_INVALIDATE | RDW_UPDATENOW | RDW_NOERASE);
}

void TreemapWindow::OnMouseMove(int x, int y) {
    // TME_LEAVE 只触发一次；离开后 m_tracking 置回 false，再进来时重新挂。
    if (!m_tracking) {
        TRACKMOUSEEVENT tme;
        tme.cbSize = sizeof(tme);
        tme.dwFlags = TME_LEAVE;
        tme.hwndTrack = m_hwnd;
        tme.dwHoverTime = 0;
        TrackMouseEvent(&tme);
        m_tracking = true;
    }
    int hit = -1;
    if (m_host && !m_host->TmScanning() && !m_scene.items.empty()) {
        hit = HitTestScene(m_scene, (float)x, (float)y);
    }
    UpdateCursor(hit);
    if (hit != m_hover) {
        int prevHover = m_hover;
        m_hover = hit;
        // 先同步画方块高亮保证即时视觉反馈，再更新详情面板与悬浮提示。
        InvalidateHoverRegion(prevHover, hit);
        if (m_host) m_host->TmOnHover(hit);
        if (hit >= 0) UpdateTip(hit);
        else HideTip();
    } else if (hit >= 0) {
        PlaceTip();
    }
}

void TreemapWindow::OnMouseLeave() {
    m_tracking = false;
    HideTip();
    if (m_hover != -1) {
        int prevHover = m_hover;
        m_hover = -1;
        if (m_host) m_host->TmOnHover(-1);
        InvalidateHoverRegion(prevHover, -1);
    }
}

void TreemapWindow::OnLeftClick(int x, int y) {
    if (!m_host || m_host->TmScanning() || m_scene.items.empty()) return;
    int hit = HitTestScene(m_scene, (float)x, (float)y);
    if (hit < 0) return;
    const TreemapItem& it = m_scene.items[(size_t)hit];
    if (it.synthetic) return;
    HideTip();
    if (it.canDrill) m_host->TmOnDrill(hit);
    else m_host->TmOnSelect(hit);
}

void TreemapWindow::OnRightClick(int x, int y) {
    if (!m_host || m_host->TmScanning() || m_scene.items.empty()) return;
    int hit = HitTestScene(m_scene, (float)x, (float)y);
    POINT pt; pt.x = x; pt.y = y;
    ClientToScreen(m_hwnd, &pt);
    m_host->TmOnContext(hit, pt);
}

LRESULT TreemapWindow::HandleMessage(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_SIZE:
            OnSize(LOWORD(lp), HIWORD(lp));
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc; GetClientRect(hwnd, &rc);
            int w = rc.right - rc.left, h = rc.bottom - rc.top;
            bool scanning = m_host && m_host->TmScanning();
            if (!scanning && !m_scene.items.empty() && m_cacheDC && m_cacheW == w && m_cacheH == h && w > 0 && h > 0) {
                // 快速路径：直接从缓存 DIB 拷贝脏矩形到屏幕，再叠画 hover 边框。
                // 不再每次创建全屏兼容位图、也不做第二次整窗 BitBlt；DWM 合成下不会闪烁。
                RECT pr = ps.rcPaint;
                if (pr.right > pr.left && pr.bottom > pr.top) {
                    BitBlt(hdc, pr.left, pr.top, pr.right - pr.left, pr.bottom - pr.top,
                           m_cacheDC, pr.left, pr.top, SRCCOPY);
                }
                if (m_hover >= 0) {
                    Gdiplus::Graphics g(hdc);
                    DrawHoverHighlight(g, m_scene, m_hover, m_scale);
                }
                EndPaint(hwnd, &ps);
                return 0;
            }
            if (w > 0 && h > 0) {
                HDC mem = CreateCompatibleDC(hdc);
                HBITMAP bmp = CreateCompatibleBitmap(hdc, w, h);
                HBITMAP old = (HBITMAP)SelectObject(mem, bmp);
                Paint(mem, w, h);
                BitBlt(hdc, 0, 0, w, h, mem, 0, 0, SRCCOPY);
                SelectObject(mem, old);
                DeleteObject(bmp);
                DeleteDC(mem);
            }
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_MOUSEMOVE:
            OnMouseMove(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
            return 0;
        case WM_MOUSELEAVE:
            OnMouseLeave();
            return 0;
        case WM_LBUTTONDOWN:
            OnLeftClick(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
            return 0;
        case WM_RBUTTONDOWN:
            OnRightClick(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
            return 0;
        case WM_SETCURSOR:
            m_cursorKind = -1;
            UpdateCursor(m_hover);
            return 1;
        case WM_NCDESTROY:
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

void TreemapWindow::Paint(HDC hdc, int w, int h) {
    bool scanning = m_host && m_host->TmScanning();
    if (scanning) {
        HDC mem = CreateCompatibleDC(hdc);
        HBITMAP bmp = CreateCompatibleBitmap(hdc, w, h);
        HBITMAP old = (HBITMAP)SelectObject(mem, bmp);
        {
            Gdiplus::Graphics g(mem);
            g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);
            DrawScanning(g, w, h);
        }
        BitBlt(hdc, 0, 0, w, h, mem, 0, 0, SRCCOPY);
        SelectObject(mem, old);
        DeleteObject(bmp);
        DeleteDC(mem);
        return;
    }
    if (!m_scene.items.empty() && m_cacheDC && m_cacheW == w && m_cacheH == h) {
        BitBlt(hdc, 0, 0, w, h, m_cacheDC, 0, 0, SRCCOPY);
        if (m_hover >= 0) {
            Gdiplus::Graphics g(hdc);
            DrawHoverHighlight(g, m_scene, m_hover, m_scale);
        }
        // Repaint only the hover borders: redraw the full cached image would be expensive;
        // callers invalidate the whole window only when the hovered item changes.
        return;
    }
    // Empty / idle state with double buffering.
    HDC mem = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, w, h);
    HBITMAP old = (HBITMAP)SelectObject(mem, bmp);
    {
        Gdiplus::Graphics g(mem);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);
        DrawEmpty(g, w, h);
    }
    BitBlt(hdc, 0, 0, w, h, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
}

void TreemapWindow::DrawEmpty(Gdiplus::Graphics& g, int w, int h) {
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    Gdiplus::SolidBrush bg(theme::TreemapBg());
    g.FillRectangle(&bg, 0, 0, w, h);
    float s = m_scale;
    float cw = std::min((float)w - 40.0f * s, 600.0f * s);
    float ch = std::min((float)h - 40.0f * s, 390.0f * s);
    if (cw < 220.0f * s || ch < 180.0f * s) return;
    float cx = (w - cw) * 0.5f, cy = (h - ch) * 0.5f;
    DrawCard(g, Gdiplus::RectF(cx, cy, cw, ch), 16.0f * s);
    // decorative mini treemap
    float mx = cx + 30.0f * s, my = cy + 28.0f * s, mw = cw - 60.0f * s, mh = std::min(150.0f * s, ch * 0.40f);
    Gdiplus::SolidBrush baseA(theme::CategoryColor(CAT_DOCUMENT));
    Gdiplus::SolidBrush baseB(theme::CategoryColor(CAT_FOLDER));
    Gdiplus::SolidBrush baseC(theme::CategoryColor(CAT_IMAGE));
    Gdiplus::SolidBrush baseD(theme::CategoryColor(CAT_VIDEO));
    Gdiplus::SolidBrush baseE(theme::CategoryColor(CAT_PROGRAM));
    Gdiplus::SolidBrush baseF(theme::CategoryColor(CAT_OTHER));
    float gap = 3.0f * s;
    float x1 = mx, y1 = my, w1 = mw * 0.46f - gap * 0.5f, h1 = mh;
    float x2 = x1 + w1 + gap, w2 = mw - w1 - gap;
    // left blocks
    float lh1 = h1 * 0.56f - gap * 0.5f, lh2 = h1 - lh1 - gap;
    g.FillRectangle(&baseB, x1, y1, w1, lh1);
    float innerX = x1 + 5 * s, innerY = y1 + 5 * s, innerW = w1 - 10 * s, innerH = lh1 - 10 * s;
    g.FillRectangle(&baseA, innerX, innerY, innerW * 0.60f - 1.5f * s, innerH);
    g.FillRectangle(&baseC, innerX + innerW * 0.60f + 1.5f * s, innerY, innerW * 0.40f - 1.5f * s, innerH * 0.55f - 1.5f * s);
    g.FillRectangle(&baseE, innerX + innerW * 0.60f + 1.5f * s, innerY + innerH * 0.55f + 1.5f * s, innerW * 0.40f - 1.5f * s, innerH * 0.45f - 1.5f * s);
    g.FillRectangle(&baseD, x1, y1 + lh1 + gap, w1 * 0.55f - gap * 0.5f, lh2);
    g.FillRectangle(&baseF, x1 + w1 * 0.55f + gap * 0.5f, y1 + lh1 + gap, w1 * 0.45f - gap * 0.5f, lh2);
    // right blocks
    float rh1 = h1 * 0.62f - gap * 0.5f, rh2 = h1 - rh1 - gap;
    g.FillRectangle(&baseA, x2, y1, w2, rh1);
    g.FillRectangle(&baseB, x2 + 5 * s, y1 + 5 * s, w2 - 10 * s, rh1 - 10 * s);
    g.FillRectangle(&baseC, x2 + 10 * s, y1 + 10 * s, (w2 - 20 * s) * 0.62f - 1.5f * s, rh1 - 20 * s);
    g.FillRectangle(&baseD, x2 + 10 * s + (w2 - 20 * s) * 0.62f + 1.5f * s, y1 + 10 * s, (w2 - 20 * s) * 0.38f - 1.5f * s, rh1 - 20 * s);
    g.FillRectangle(&baseE, x2, y1 + rh1 + gap, w2 * 0.35f - gap * 0.5f, rh2);
    g.FillRectangle(&baseF, x2 + w2 * 0.35f + gap * 0.5f, y1 + rh1 + gap, w2 * 0.65f - gap * 0.5f, rh2);
    // texts
    float ty = my + mh + 26.0f * s;
    Gdiplus::Font title(UiFontName(), 20.0f * s, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::Font sub(UiFontName(), 12.0f * s, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::Font hint(UiFontName(), 10.5f * s, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::StringFormat fmt;
    fmt.SetAlignment(Gdiplus::StringAlignmentCenter);
    fmt.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
    // 有扫描结果却一项都没画出来，多半是过滤过严；文案与未扫描的空闲页分开。
    bool filterEmptiedView = m_host && m_host->TmScan() && m_host->TmView() && !m_host->TmView()->nodes.empty();
    Gdiplus::StringFormat titleFmt;
    titleFmt.SetAlignment(Gdiplus::StringAlignmentCenter);
    titleFmt.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
    titleFmt.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap | Gdiplus::StringFormatFlagsLineLimit);
    Gdiplus::SolidBrush tb(theme::Text());
    Gdiplus::RectF tr(cx + 20 * s, ty, cw - 40 * s, 28 * s);
    g.DrawString(filterEmptiedView ? L"当前视图没有可显示的项目" : L"开始分析磁盘空间", -1, &title, tr, &titleFmt, &tb);
    Gdiplus::SolidBrush mb(theme::Muted());
    Gdiplus::RectF sr(cx + 30 * s, ty + 34 * s, cw - 60 * s, 42 * s);
    if (filterEmptiedView) {
        Gdiplus::StringFormat subFmt;
        subFmt.SetFormatFlags(Gdiplus::StringFormatFlagsLineLimit);
        subFmt.SetTrimming(Gdiplus::StringTrimmingEllipsisWord);
        subFmt.SetAlignment(Gdiplus::StringAlignmentCenter);
        g.DrawString(L"可能是过滤条件过严，或当前文件夹下的内容都被过滤了。\n请按 Ctrl+F 调整过滤条件，或点击面包屑 / 按 Backspace 返回上级。", -1, &sub, Gdiplus::RectF(cx + 30 * s, ty + 32 * s, cw - 60 * s, 46 * s), &subFmt, &mb);
    } else {
        g.DrawString(L"选择盘符后可扫描整盘，也可以扫描所有本地磁盘，或添加多个文件夹作为扫描根。", -1, &sub, sr, &fmt, &mb);
    }
    Gdiplus::RectF hr(cx + 20 * s, ty + 84 * s, cw - 40 * s, 20 * s);
    Gdiplus::SolidBrush sb(theme::C(100, 116, 139));
    g.DrawString(filterEmptiedView ? L"提示：Ctrl+F 调整过滤  ·  Backspace 返回上级  ·  清除过滤可恢复完整 Treemap"
                                    : L"提示：单击目录矩形下钻  ·  面包屑或 Backspace 返回上级  ·  Ctrl+F 过滤  ·  F5 重新扫描",
                 -1, &hint, hr, &fmt, &sb);
}

void TreemapWindow::DrawScanning(Gdiplus::Graphics& g, int w, int h) {
    // 扫描总量未知，进度和旋转动画都按系统时钟现算；重绘靠主窗口的 200ms 定时器触发。
    float s = m_scale;
    Gdiplus::SolidBrush bg(theme::TreemapBg());
    g.FillRectangle(&bg, 0, 0, w, h);
    float cw = std::min((float)w - 40.0f * s, 760.0f * s);
    float ch = std::min((float)h - 36.0f * s, 440.0f * s);
    if (cw < 300.0f * s || ch < 220.0f * s) return;
    float cx = (w - cw) * 0.5f, cy = (h - ch) * 0.5f;
    DrawCard(g, Gdiplus::RectF(cx, cy, cw, ch), 16.0f * s);

    ScanProgress p = m_host ? m_host->TmProgress() : ScanProgress();
    bool paused = p.state == ScanState::Paused;
    bool cancelling = p.state == ScanState::Cancelling;
    Gdiplus::Font title(UiFontName(), 21.0f * s, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::Font sub(UiFontName(), 11.5f * s, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::Font big(UiFontName(), 19.0f * s, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::Font small(UiFontName(), 10.5f * s, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::Font pathFont(UiFontName(), 11.5f * s, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);

    float pad = 32.0f * s;
    // rotating/status badge
    float bx = cx + pad, by = cy + 28.0f * s;
    Gdiplus::SolidBrush accentBrush(paused ? theme::C(245, 158, 11) : (cancelling ? theme::Danger() : theme::Accent()));
    g.FillEllipse(&accentBrush, bx, by, 34.0f * s, 34.0f * s);
    if (paused) {
        Gdiplus::SolidBrush wb(Gdiplus::Color(255, 255, 255));
        g.FillRectangle(&wb, bx + 11.0f * s, by + 9.0f * s, 4.0f * s, 16.0f * s);
        g.FillRectangle(&wb, bx + 19.0f * s, by + 9.0f * s, 4.0f * s, 16.0f * s);
    } else {
        // indeterminate spinner arc
        ULONGLONG tick = GetTickCount64();
        float start = (float)((tick / 6) % 360);
        Gdiplus::Pen pen(Gdiplus::Color(255, 255, 255), 2.6f * s);
        pen.SetStartCap(Gdiplus::LineCapRound);
        pen.SetEndCap(Gdiplus::LineCapRound);
        g.DrawArc(&pen, bx + 8.0f * s, by + 8.0f * s, 18.0f * s, 18.0f * s, start, 235.0f);
    }
    std::wstring titleText = m_host ? m_host->TmScanTitle() : L"正在扫描…";
    Gdiplus::SolidBrush tb(theme::Text());
    Gdiplus::SolidBrush subBr(theme::Muted());
    g.DrawString(titleText.c_str(), -1, &title, Gdiplus::RectF(bx + 46.0f * s, by - 1.0f * s, cw - 100.0f * s, 28.0f * s), NULL, &tb);
    g.DrawString(L"界面由独立线程驱动，可拖动窗口、暂停或取消扫描", -1, &sub,
                 Gdiplus::RectF(bx + 47.0f * s, by + 27.0f * s, cw - 110.0f * s, 18.0f * s), NULL, &subBr);
    // path box
    float py = cy + 94.0f * s;
    Gdiplus::RectF pr(cx + pad, py, cw - pad * 2.0f, 36.0f * s);
    DrawRoundedRect(g, pr, 9.0f * s, theme::C(245, 248, 252), theme::Border(), 1.0f);
    DrawTextClipped(g, p.currentPath.empty() ? L"正在准备扫描根目录…" : p.currentPath, pathFont,
                    Gdiplus::RectF(pr.X + 12.0f * s, pr.Y + 9.0f * s, pr.Width - 24.0f * s, 20.0f * s), theme::Muted(), false, true);
    // stats grid
    float sy = py + 52.0f * s;
    struct Stat { std::wstring label; std::wstring value; };
    Stat stats[4];
    stats[0].label = L"已发现大小"; stats[0].value = FormatBytes(p.logicalBytes);
    stats[1].label = L"文件数"; stats[1].value = FormatCount(p.files);
    stats[2].label = L"目录数"; stats[2].value = FormatCount(p.dirs);
    double speed = p.elapsedSeconds > 0.05 ? (double)p.logicalBytes / p.elapsedSeconds : 0.0;
    stats[3].label = L"扫描速度"; stats[3].value = FormatBytes((u64)speed) + L"/s";
    float colW = (cw - pad * 2.0f) / 4.0f;
    for (int i = 0; i < 4; ++i) {
        float sx = cx + pad + colW * i;
        Gdiplus::SolidBrush lb(theme::Muted());
        g.DrawString(stats[i].label.c_str(), -1, &small, Gdiplus::RectF(sx, sy, colW - 8.0f * s, 17.0f * s), NULL, &lb);
        Gdiplus::SolidBrush vb(theme::Text());
        g.DrawString(stats[i].value.c_str(), -1, &big, Gdiplus::RectF(sx, sy + 19.0f * s, colW - 8.0f * s, 27.0f * s), NULL, &vb);
    }
    // indeterminate progress track
    float ty = sy + 58.0f * s;
    float trackH = 8.0f * s;
    Gdiplus::RectF track(cx + pad, ty, cw - pad * 2.0f, trackH);
    DrawRoundedRect(g, track, trackH * 0.5f, theme::C(226, 234, 246), Gdiplus::Color(0, 0, 0, 0));
    float fillW = track.Width * 0.28f;
    float pos = 0.0f;
    if (paused) pos = track.Width * 0.30f;
    else {
        ULONGLONG tick = GetTickCount64();
        float period = 1700.0f;
        float t = (float)(tick % (ULONGLONG)period) / period;
        pos = (track.Width + fillW) * t - fillW;
    }
    if (pos < 0) pos = 0;
    if (pos + fillW > track.Width) {
        float overflow = pos + fillW - track.Width;
        fillW -= overflow;
        if (fillW < 0) fillW = 0;
    }
    if (fillW > 0.5f) {
        Gdiplus::Color fillCol = paused ? theme::C(245, 158, 11) : (cancelling ? theme::Danger() : theme::Accent());
        DrawRoundedRect(g, Gdiplus::RectF(track.X + pos, track.Y, fillW, track.Height), trackH * 0.5f, fillCol, Gdiplus::Color(0, 0, 0, 0));
    }
    // elapsed / errors / skip line
    std::wstring line = L"耗时 " + FormatDuration(p.elapsedSeconds) + L"   ·   错误 " + FormatCount(p.errors) +
                        L"   ·   跳过重解析点 " + FormatCount(p.skippedReparse) +
                        L"   ·   排除目录 " + FormatCount(p.excludedDirs);
    Gdiplus::SolidBrush mb(theme::Muted());
    float labY = ty + 20.0f * s;
    g.DrawString(line.c_str(), -1, &small, Gdiplus::RectF(cx + pad, labY, cw - pad * 2.0f, 18.0f * s), NULL, &mb);
    std::wstring footer;
    if (paused) footer = L"已暂停：点击工具栏的“继续”恢复扫描。";
    else if (cancelling) footer = L"正在取消扫描，等待工作线程安全退出…";
    else footer = L"扫描完成后自动显示 Treemap；扫描期间左侧“最大文件”实时更新。";
    g.DrawString(footer.c_str(), -1, &sub, Gdiplus::RectF(cx + pad, labY + 26.0f * s, cw - pad * 2.0f, 22.0f * s), NULL, &mb);
}

LRESULT TreemapWindow::HandleTipMessage(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc; GetClientRect(hwnd, &rc);
            int w = rc.right - rc.left, h = rc.bottom - rc.top;
            HDC mem = CreateCompatibleDC(hdc);
            HBITMAP bmp = CreateCompatibleBitmap(hdc, w, h);
            HBITMAP old = (HBITMAP)SelectObject(mem, bmp);
            {
                Gdiplus::Graphics g(mem);
                g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
                g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);
                float s = m_scale;
                Gdiplus::SolidBrush bg(theme::TooltipBg());
                g.FillRectangle(&bg, 0, 0, w, h);
                // accent dot and title
                Gdiplus::SolidBrush dot(m_tipAccent);
                g.FillEllipse(&dot, 15.0f * s, 17.0f * s, 8.0f * s, 8.0f * s);
                Gdiplus::Font title(UiFontName(), 13.0f * s, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
                Gdiplus::Font pathF(UiFontName(), 10.5f * s, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
                Gdiplus::Font sizeF(UiFontName(), 16.0f * s, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
                Gdiplus::Font metaF(UiFontName(), 10.5f * s, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
                Gdiplus::Color tipWhite(255, 248, 250, 252);
                Gdiplus::Color tipDim(255, 169, 184, 206);
                Gdiplus::Color tipFaint(255, 132, 150, 176);
                DrawTextClipped(g, m_tipTitle, title, Gdiplus::RectF(30.0f * s, 11.0f * s, w - 46.0f * s, 21.0f * s), tipWhite, false, true);
                DrawTextClipped(g, m_tipPath, pathF, Gdiplus::RectF(16.0f * s, 37.0f * s, w - 32.0f * s, 30.0f * s), tipDim, true, true);
                Gdiplus::Pen sep(Gdiplus::Color(52, 148, 163, 184), 1.0f);
                g.DrawLine(&sep, 16.0f * s, 73.0f * s, w - 16.0f * s, 73.0f * s);
                DrawTextClipped(g, m_tipSize, sizeF, Gdiplus::RectF(16.0f * s, 80.0f * s, w - 32.0f * s, 24.0f * s), tipWhite, false, false);
                DrawTextClipped(g, m_tipMeta, metaF, Gdiplus::RectF(16.0f * s, 108.0f * s, w - 32.0f * s, 18.0f * s), tipDim, false, true);
                DrawTextClipped(g, m_tipHint, pathF, Gdiplus::RectF(16.0f * s, 131.0f * s, w - 32.0f * s, 18.0f * s), tipFaint, false, true);
            }
            BitBlt(hdc, 0, 0, w, h, mem, 0, 0, SRCCOPY);
            SelectObject(mem, old);
            DeleteObject(bmp);
            DeleteDC(mem);
            EndPaint(hwnd, &ps);
            return 0;
        }
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

} // namespace sr
