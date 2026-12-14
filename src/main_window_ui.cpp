// 主窗口布局与自绘：三栏几何计算、GDI+ 面板绘制、命中测试和主面板鼠标事件。
#include "main_window.h"
#include "render.h"
#include "theme.h"
#include <algorithm>
#include <cstdio>
#include <cwchar>
#include <cmath>

namespace sr {

namespace {

inline Gdiplus::RectF GF(const RECT& r) {
    return Gdiplus::RectF((float)r.left, (float)r.top, (float)(r.right - r.left), (float)(r.bottom - r.top));
}
inline Gdiplus::RectF GF(float x, float y, float w, float h) {
    return Gdiplus::RectF(x, y, w, h);
}
inline int ClampI(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }
inline DWORD RGBD(BYTE r, BYTE g, BYTE b) { return ((DWORD)r) | ((DWORD)g << 8) | ((DWORD)b << 16); }

void DrawRight(Gdiplus::Graphics& g, const std::wstring& text, const Gdiplus::Font& font,
               const Gdiplus::RectF& rect, const Gdiplus::Color& color) {
    if (text.empty()) return;
    Gdiplus::StringFormat fmt;
    fmt.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap | Gdiplus::StringFormatFlagsLineLimit);
    fmt.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
    fmt.SetAlignment(Gdiplus::StringAlignmentFar);
    fmt.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    Gdiplus::SolidBrush br(color);
    g.DrawString(text.c_str(), (INT)text.size(), &font, rect, &fmt, &br);
}

void DrawCenter(Gdiplus::Graphics& g, const std::wstring& text, const Gdiplus::Font& font,
                const Gdiplus::RectF& rect, const Gdiplus::Color& color) {
    if (text.empty()) return;
    Gdiplus::StringFormat fmt;
    fmt.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap | Gdiplus::StringFormatFlagsLineLimit);
    fmt.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
    fmt.SetAlignment(Gdiplus::StringAlignmentCenter);
    fmt.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    Gdiplus::SolidBrush br(color);
    g.DrawString(text.c_str(), (INT)text.size(), &font, rect, &fmt, &br);
}

void DrawMiddle(Gdiplus::Graphics& g, const std::wstring& text, const Gdiplus::Font& font,
                const Gdiplus::RectF& rect, const Gdiplus::Color& color, bool wrap, bool ellipsis) {
    if (text.empty()) return;
    Gdiplus::StringFormat fmt;
    fmt.SetFormatFlags((wrap ? 0 : Gdiplus::StringFormatFlagsNoWrap) | Gdiplus::StringFormatFlagsLineLimit);
    fmt.SetTrimming(ellipsis ? Gdiplus::StringTrimmingEllipsisWord : Gdiplus::StringTrimmingNone);
    fmt.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    Gdiplus::SolidBrush br(color);
    g.DrawString(text.c_str(), (INT)text.size(), &font, rect, &fmt, &br);
}

void PaintButtonIcon(Gdiplus::Graphics& g, int kind, const Gdiplus::RectF& r, const Gdiplus::Color& color, float stroke) {
    Gdiplus::Pen pen(color, stroke);
    pen.SetStartCap(Gdiplus::LineCapRound);
    pen.SetEndCap(Gdiplus::LineCapRound);
    pen.SetLineJoin(Gdiplus::LineJoinRound);
    float x = r.X, y = r.Y, w = r.Width, h = r.Height;
    if (kind == 1) { // back arrow
        g.DrawLine(&pen, x + w * 0.66f, y + h * 0.20f, x + w * 0.28f, y + h * 0.50f);
        g.DrawLine(&pen, x + w * 0.28f, y + h * 0.50f, x + w * 0.66f, y + h * 0.80f);
        g.DrawLine(&pen, x + w * 0.30f, y + h * 0.50f, x + w * 0.86f, y + h * 0.50f);
    } else if (kind == 2) { // up arrow
        g.DrawLine(&pen, x + w * 0.20f, y + h * 0.62f, x + w * 0.50f, y + h * 0.28f);
        g.DrawLine(&pen, x + w * 0.50f, y + h * 0.28f, x + w * 0.80f, y + h * 0.62f);
        g.DrawLine(&pen, x + w * 0.50f, y + h * 0.30f, x + w * 0.50f, y + h * 0.86f);
    }
}

void DrawCategorySwatch(Gdiplus::Graphics& g, float x, float y, float size, const Gdiplus::Color& color) {
    DrawRoundedRect(g, Gdiplus::RectF(x, y, size, size), size * 0.28f, color, Gdiplus::Color(0, 0, 0, 0));
}

const FileCategory kLegendOrder[8] = { CAT_VIDEO, CAT_IMAGE, CAT_DOCUMENT, CAT_ARCHIVE, CAT_PROGRAM, CAT_SYSTEM, CAT_OTHER, CAT_FOLDER };

} // namespace

// ------------------------- geometry helpers -------------------------

// 布局常量按 96 DPI 下的逻辑像素写，绘制前统一乘 m_scale。
int MainWindow::Px(float dip) const {
    return (int)(dip * m_scale + 0.5f);
}

Gdiplus::RectF MainWindow::ToRectF(const RECT& r) {
    return Gdiplus::RectF((float)r.left, (float)r.top, (float)(r.right - r.left), (float)(r.bottom - r.top));
}

RECT MainWindow::InsetRect(const RECT& r, int d) {
    RECT o;
    o.left = r.left + d; o.top = r.top + d; o.right = r.right - d; o.bottom = r.bottom - d;
    if (o.right < o.left) o.right = o.left;
    if (o.bottom < o.top) o.bottom = o.top;
    return o;
}

void MainWindow::OnGetMinMaxInfo(MINMAXINFO* mmi) {
    // 最小 1160×780 逻辑像素，再窄三栏就挤在一起了。
    RECT rc;
    rc.left = 0; rc.top = 0;
    rc.right = Px(1160.0f);
    rc.bottom = Px(780.0f);
    AdjustWindowRectEx(&rc, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, TRUE, WS_EX_APPWINDOW);
    mmi->ptMinTrackSize.x = rc.right - rc.left;
    mmi->ptMinTrackSize.y = rc.bottom - rc.top;
}

void MainWindow::OnSize(int w, int h) {
    m_clientW = w;
    m_clientH = h;
    LayoutChildren();
    UpdateChrome();
}

// ------------------------- layout / chrome -------------------------

void MainWindow::LayoutChildren() {
    if (!m_hwnd) return;
    RECT rc;
    GetClientRect(m_hwnd, &rc);
    int W = rc.right, H = rc.bottom;
    m_clientW = W;
    m_clientH = H;
    m_toolbarH = Px(62.0f);
    m_statusH = Px(34.0f);
    if (m_toolbar.hwnd() && IsWindow(m_toolbar.hwnd())) {
        SetWindowPos(m_toolbar.hwnd(), NULL, 0, 0, W, m_toolbarH, SWP_NOZORDER | SWP_NOACTIVATE);
    }
    int margin = Px(12.0f);
    int gap = Px(10.0f);
    int mainTop = m_toolbarH + Px(10.0f);
    int mainBottom = H - m_statusH - Px(8.0f);
    int mainH = mainBottom - mainTop;
    if (mainH < Px(260.0f)) mainH = Px(260.0f);
    // 左右栏按宽度比例取值后夹到固定区间，中间 Treemap 至少留 300dip。
    int leftW = (int)(W * 0.22f);
    leftW = ClampI(leftW, Px(288.0f), Px(340.0f));
    int rightW = (int)(W * 0.21f);
    rightW = ClampI(rightW, Px(268.0f), Px(310.0f));
    if (W - leftW - rightW - margin * 2 - gap * 2 < Px(300.0f)) {
        leftW = Px(270.0f);
        rightW = Px(256.0f);
    }
    int centerX = margin + leftW + gap;
    int centerW = W - margin - rightW - gap - centerX;
    if (centerW < Px(120.0f)) centerW = Px(120.0f);
    m_treeHeaderH = Px(32.0f);
    m_topHeaderH = Px(32.0f);

    m_rcNav.left = margin; m_rcNav.top = mainTop; m_rcNav.right = margin + leftW; m_rcNav.bottom = mainTop + Px(42.0f);
    int leftTop = m_rcNav.bottom + gap;
    int topCardH = (int)(mainH * 0.285f);
    topCardH = ClampI(topCardH, Px(178.0f), Px(238.0f));
    int treeCardH = mainH - Px(42.0f) - gap * 2 - topCardH;
    // 树卡片至少 150dip，不够时从 Top 卡片借高度。
    if (treeCardH < Px(150.0f)) {
        int deficit = Px(150.0f) - treeCardH;
        topCardH -= deficit;
        if (topCardH < Px(150.0f)) topCardH = Px(150.0f);
        treeCardH = mainH - Px(42.0f) - gap * 2 - topCardH;
        if (treeCardH < Px(80.0f)) treeCardH = Px(80.0f);
    }
    m_rcTreeCard.left = margin; m_rcTreeCard.top = leftTop; m_rcTreeCard.right = margin + leftW; m_rcTreeCard.bottom = leftTop + treeCardH;
    m_rcTree.left = m_rcTreeCard.left + Px(1.0f);
    m_rcTree.top = m_rcTreeCard.top + m_treeHeaderH;
    m_rcTree.right = m_rcTreeCard.right - Px(1.0f);
    m_rcTree.bottom = m_rcTreeCard.bottom - Px(1.0f);
    m_rcTopCard.left = margin; m_rcTopCard.top = m_rcTreeCard.bottom + gap; m_rcTopCard.right = margin + leftW; m_rcTopCard.bottom = m_rcTopCard.top + topCardH;

    m_topRows = (int)((topCardH - m_topHeaderH - Px(8.0f)) / Px(26.0f));
    if (m_topRows < 0) m_topRows = 0;

    bool showTree = HasResult() && m_scan && !m_view.nodes.empty() && !IsBusy();
    if (m_tree && IsWindow(m_tree)) {
        int tw = m_rcTree.right - m_rcTree.left, th = m_rcTree.bottom - m_rcTree.top;
        if (tw < 0) tw = 0;
        if (th < 0) th = 0;
        SetWindowPos(m_tree, NULL, m_rcTree.left, m_rcTree.top, tw, th, SWP_NOZORDER | SWP_NOACTIVATE);
        ShowWindow(m_tree, showTree ? SW_SHOWNA : SW_HIDE);
    }

    m_rcTreemapCard.left = centerX; m_rcTreemapCard.top = mainTop; m_rcTreemapCard.right = centerX + centerW; m_rcTreemapCard.bottom = mainTop + mainH;
    if (m_treemap && m_treemap->hwnd() && IsWindow(m_treemap->hwnd())) {
        int inset = Px(1.0f);
        SetWindowPos(m_treemap->hwnd(), NULL, m_rcTreemapCard.left + inset, m_rcTreemapCard.top + inset,
                     centerW - inset * 2, mainH - inset * 2, SWP_NOZORDER | SWP_NOACTIVATE);
    }

    int rx = W - margin - rightW;
    m_rcSummary.left = rx; m_rcSummary.top = mainTop; m_rcSummary.right = rx + rightW; m_rcSummary.bottom = mainTop + Px(232.0f);
    m_rcLegend.left = rx; m_rcLegend.right = rx + rightW; m_rcLegend.bottom = mainBottom; m_rcLegend.top = mainBottom - Px(162.0f);
    m_rcDetails.left = rx; m_rcDetails.right = rx + rightW; m_rcDetails.top = m_rcSummary.bottom + gap; m_rcDetails.bottom = m_rcLegend.top - gap;
    if (m_rcDetails.bottom < m_rcDetails.top) m_rcDetails.bottom = m_rcDetails.top;
}

void MainWindow::UpdateRangeLabels(std::wstring& title, std::wstring& sub, bool& hasRange) const {
    title.clear();
    sub.clear();
    hasRange = false;
    if (m_rangeKind == RANGE_DRIVE) {
        const DriveInfo* d = FindDrive(m_selectedDrive);
        if (!d) {
            title = L"未选择磁盘";
            sub = L"请选择盘符，或添加文件夹";
            return;
        }
        std::wstring letter;
        letter.push_back(d->letter);
        letter += L":";
        title = letter + (d->system ? L"  系统盘" : L"");
        title += L"  ·  ";
        title += d->volume.label.empty() ? d->volume.typeName : (d->volume.typeName + L" · " + d->volume.label);
        if (d->ready) {
            sub = FormatBytes(d->volume.freeBytes) + L" 可用 / " + FormatBytes(d->volume.totalBytes);
            hasRange = true;
        } else {
            sub = L"无媒体或不可用";
        }
        return;
    }
    if (m_rangeKind == RANGE_ALL) {
        int count = 0;
        u64 total = 0, freeB = 0;
        for (size_t i = 0; i < m_drives.size(); ++i) {
            if (m_drives[i].ready) { ++count; total += m_drives[i].volume.totalBytes; freeB += m_drives[i].volume.freeBytes; }
        }
        title = L"所有本地磁盘（汇总）";
        if (count > 0) {
            sub = IntStr(count) + L" 个磁盘  ·  " + FormatBytes(freeB) + L" 可用 / " + FormatBytes(total);
            hasRange = true;
        } else {
            sub = L"未检测到可用磁盘";
        }
        return;
    }
    // custom
    if (m_customRoots.empty()) {
        title = L"未配置自定义扫描根";
        sub = L"点击“添加文件夹”选择多个扫描根";
        return;
    }
    title = L"自定义扫描根（" + UIntStr((unsigned)m_customRoots.size()) + L" 个）";
    sub = m_customRoots[0].path;
    if (m_customRoots.size() > 1) sub += L" 等";
    hasRange = true;
}

void MainWindow::UpdateTitle() {
    std::wstring t = L"SbulkLens — ";
    switch (m_phase) {
        case PHASE_SCANNING: t += L"正在扫描…"; break;
        case PHASE_PAUSED: t += L"已暂停扫描"; break;
        case PHASE_CANCELLING: t += L"正在取消扫描…"; break;
        case PHASE_COMPLETED:
            if (!m_snapshotLabel.empty()) t += m_snapshotLabel;
            else if (m_scan && !m_scan->nodes.empty()) t += m_scan->nodes[0].name;
            else t += L"扫描完成";
            break;
        case PHASE_CANCELLED: t += L"扫描已取消"; break;
        case PHASE_FAILED: t += L"扫描失败"; break;
        default: t += L"可视化磁盘分析"; break;
    }
    if (m_hwnd) SetWindowTextW(m_hwnd, t.c_str());
}

void MainWindow::UpdateMenuState() {
    if (!m_menu) return;
    bool busy = IsBusy();
    bool hasRes = HasResult();
    auto en = [&](int id, bool e) {
        EnableMenuItem(m_menu, (UINT)id, MF_BYCOMMAND | (e ? MF_ENABLED : MF_GRAYED));
    };
    en(MENU_FILE_ADDFOLDER, !busy);
    en(MENU_FILE_CLEAR_CUSTOM, !busy && !m_customRoots.empty());
    en(MENU_FILE_VIEW_CSV, !busy && hasRes && !m_view.nodes.empty());
    en(MENU_FILE_VIEW_JSON, !busy && hasRes && !m_view.nodes.empty());
    en(MENU_FILE_FULL_CSV, !busy && hasRes);
    en(MENU_FILE_FULL_JSON, !busy && hasRes);
    en(MENU_FILE_PNG, !busy && hasRes);
    en(MENU_FILE_SNAPSHOT_SAVE, !busy && hasRes);
    en(MENU_FILE_SNAPSHOT_LOAD, !busy);
    en(MENU_FILE_OPEN_LOGS, true);
    en(MENU_FILE_EXIT, true);

    bool hasRange = false;
    std::wstring t, s;
    UpdateRangeLabels(t, s, hasRange);
    en(MENU_SCAN_START, !busy && hasRange);
    en(MENU_SCAN_PAUSE, m_phase == PHASE_SCANNING || m_phase == PHASE_PAUSED);
    en(MENU_SCAN_CANCEL, (m_phase == PHASE_SCANNING || m_phase == PHASE_PAUSED));
    en(MENU_SCAN_REFRESH, !busy);
    en(MENU_SCAN_ALL, !busy);
    en(MENU_SCAN_SYSTEM, !busy);
    en(MENU_SCAN_FILTER, !busy);
    en(MENU_SCAN_CLEAR_FILTER, !busy && m_filter.anyActive());
    en(MENU_SCAN_TOGGLE_METRIC, !busy);
    ModifyMenuW(m_menu, MENU_SCAN_PAUSE, MF_BYCOMMAND | MF_STRING, MENU_SCAN_PAUSE,
                m_phase == PHASE_PAUSED ? L"继续扫描(&P)" : L"暂停扫描(&P)");
    en(MENU_VIEW_BACK, !busy && hasRes && !m_backStack.empty());
    en(MENU_VIEW_UP, !busy && hasRes && !m_view.nodes.empty() && m_zoomRoot != 0);
    DrawMenuBar(m_hwnd);
}

void MainWindow::UpdateChrome() {
    if (!m_hwnd) return;
    // 工具栏、标题、菜单和整窗重绘都从这里统一刷新，状态变化后调它即可。
    ToolbarState st;
    st.scale = m_scale;
    st.scanning = IsBusy();
    st.paused = m_phase == PHASE_PAUSED;
    st.cancelling = m_phase == PHASE_CANCELLING;
    st.hasResult = HasResult();
    st.filterActive = m_filter.anyActive();
    UpdateRangeLabels(st.rangeTitle, st.rangeSub, st.hasRange);
    m_toolbar.SetState(st);
    UpdateTitle();
    UpdateMenuState();
    InvalidateRect(m_hwnd, NULL, FALSE);
}

// ------------------------- hover / mouse on custom panels -------------------------

void MainWindow::BuildCrumbHits(Gdiplus::Graphics& g, int availableX, int availableW, int centerY) {
    m_crumbHits.clear();
    // 面包屑宽度取决于文字测量，命中区在绘制时生成，鼠标事件直接复用。
    if (!HasResult() || !m_scan || m_view.nodes.empty() || availableW <= 0) return;
    Gdiplus::Font regular(UiFontName(), 11.5f * m_scale, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::Font bold(UiFontName(), 11.5f * m_scale, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    struct Seg { int v; std::wstring label; bool ellipsis; };
    std::vector<Seg> segs;
    int v = m_zoomRoot;
    while (v >= 0 && v < (int)m_view.nodes.size()) {
        Seg s;
        s.v = v; s.label = ViewNodeName(m_view, *m_scan, v); s.ellipsis = false;
        segs.push_back(s);
        v = m_view.nodes[(size_t)v].parent;
    }
    std::reverse(segs.begin(), segs.end());
    if (segs.empty()) return;
    float arrowW = (float)Px(15.0f);
    float padX = (float)Px(5.0f);
    float avail = (float)availableW;
    auto segFont = [&](const Seg& s) -> Gdiplus::Font& { return (s.v == m_zoomRoot && !s.ellipsis) ? bold : regular; };
    auto widthOf = [&](const Seg& s) -> float { return MeasureTextWidth(g, s.label, segFont(s)) + padX * 2.0f; };
    std::vector<Seg> disp;
    bool needEllipsis = false;
    auto totalWidth = [&](const std::vector<Seg>& d) -> float {
        float total = 0;
        for (size_t i = 0; i < d.size(); ++i) { total += widthOf(d[i]); if (i + 1 < d.size()) total += arrowW; }
        return total;
    };
    if (totalWidth(segs) <= avail) {
        disp = segs;
    } else if (segs.size() == 1) {
        Seg s = segs[0];
        s.label = EllipsizeText(g, s.label, bold, avail - padX * 2.0f);
        disp.push_back(s);
    } else {
        Seg ell; ell.v = -1; ell.label = L"…"; ell.ellipsis = true;
        // 优先保留根和当前路径尾部，先丢中间几级；仍放不下再连根一起丢。
        bool found = false;
        std::vector<Seg> cand;
        for (size_t start = 1; start < segs.size(); ++start) {
            cand.clear();
            cand.push_back(segs[0]);
            if (start > 1) cand.push_back(ell);
            for (size_t k = start; k < segs.size(); ++k) cand.push_back(segs[k]);
            if (totalWidth(cand) <= avail) { disp = cand; found = true; break; }
        }
        if (!found) {
            // 连根节点也去掉，只留路径尾部。
            for (size_t start = segs.size() - 1; start >= 1; --start) {
                cand.clear();
                if (start > 0) cand.push_back(ell);
                for (size_t k = start; k < segs.size(); ++k) cand.push_back(segs[k]);
                if (totalWidth(cand) <= avail) { disp = cand; found = true; break; }
                if (start == 1) break;
            }
        }
        if (!found) {
            Seg s = segs.back();
            float maxLabel = avail - padX * 2.0f;
            if (maxLabel < 8.0f * m_scale) maxLabel = 8.0f * m_scale;
            s.label = EllipsizeText(g, s.label, bold, maxLabel);
            disp.clear(); disp.push_back(s);
        }
    }
    int x = availableX;
    int top = centerY - Px(11.0f);
    for (size_t i = 0; i < disp.size(); ++i) {
        int w = (int)(MeasureTextWidth(g, disp[i].label, segFont(disp[i])) + padX * 2.0f + 0.5f);
        CrumbHit h;
        h.rect.left = x; h.rect.top = top; h.rect.right = x + w; h.rect.bottom = top + Px(22.0f);
        h.viewIndex = disp[i].v;
        h.enabled = !disp[i].ellipsis && disp[i].v >= 0;
        h.label = disp[i].label;
        m_crumbHits.push_back(h);
        x += w + (int)arrowW;
    }
}

void MainWindow::PaintNav(Gdiplus::Graphics& g) {
    DrawCard(g, ToRectF(m_rcNav), 11.0f * m_scale);
    bool hasRes = HasResult();
    bool canBackNow = !IsBusy() && hasRes && !m_backStack.empty();
    bool canUpNow = !IsBusy() && hasRes && m_view.nodes.size() > 0 && m_zoomRoot != 0;
    int btn = Px(28.0f);
    m_rcBackBtn.left = m_rcNav.left + Px(7.0f);
    m_rcBackBtn.top = m_rcNav.top + (m_rcNav.bottom - m_rcNav.top - btn) / 2;
    m_rcBackBtn.right = m_rcBackBtn.left + btn;
    m_rcBackBtn.bottom = m_rcBackBtn.top + btn;
    m_rcUpBtn.left = m_rcBackBtn.right + Px(3.0f);
    m_rcUpBtn.top = m_rcBackBtn.top;
    m_rcUpBtn.right = m_rcUpBtn.left + btn;
    m_rcUpBtn.bottom = m_rcBackBtn.bottom;
    if (m_mainHover.kind == 1 && canBackNow) DrawRoundedRect(g, ToRectF(m_rcBackBtn), 7.0f * m_scale, theme::HoverBg(), Gdiplus::Color(0, 0, 0, 0));
    if (m_mainHover.kind == 2 && canUpNow) DrawRoundedRect(g, ToRectF(m_rcUpBtn), 7.0f * m_scale, theme::HoverBg(), Gdiplus::Color(0, 0, 0, 0));
    PaintButtonIcon(g, 1, GF((float)m_rcBackBtn.left + Px(5), (float)m_rcBackBtn.top + Px(5), (float)Px(18), (float)Px(18)),
                    canBackNow ? theme::Text() : theme::Subtle(), 1.7f * m_scale);
    PaintButtonIcon(g, 2, GF((float)m_rcUpBtn.left + Px(5), (float)m_rcUpBtn.top + Px(5), (float)Px(18), (float)Px(18)),
                    canUpNow ? theme::Text() : theme::Subtle(), 1.7f * m_scale);

    int ax = m_rcUpBtn.right + Px(8.0f);
    int aw = m_rcNav.right - ax - Px(10.0f);
    int cy = (m_rcNav.bottom - m_rcNav.top) / 2 + m_rcNav.top;
    if (!hasRes) {
        Gdiplus::Font f(UiFontName(), 11.0f * m_scale, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        std::wstring t, s;
        bool hr = false;
        UpdateRangeLabels(t, s, hr);
        DrawTextClipped(g, hr ? std::wstring(L"尚未扫描 · 当前选择：") + t : std::wstring(L"尚未扫描 · 请选择扫描范围"),
                        f, GF((float)ax, (float)m_rcNav.top + Px(11.0f), (float)aw, (float)Px(22.0f)), theme::Muted(), false, true);
        return;
    }
    BuildCrumbHits(g, ax, aw, cy);
    Gdiplus::Font regular(UiFontName(), 11.5f * m_scale, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::Font bold(UiFontName(), 11.5f * m_scale, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    for (size_t i = 0; i < m_crumbHits.size(); ++i) {
        const CrumbHit& h = m_crumbHits[i];
        bool current = h.enabled && h.viewIndex == m_zoomRoot;
        bool hover = m_mainHover.kind == 3 && m_mainHover.index == (int)i && h.enabled;
        if (hover) {
            DrawRoundedRect(g, GF((float)h.rect.left, (float)h.rect.top, (float)(h.rect.right - h.rect.left), (float)(h.rect.bottom - h.rect.top)),
                            6.0f * m_scale, theme::AccentSoft(), Gdiplus::Color(0, 0, 0, 0));
        }
        Gdiplus::Color col = !h.enabled ? theme::Subtle() : (current ? theme::Text() : (hover ? theme::Accent() : theme::Muted()));
        Gdiplus::RectF tr((float)h.rect.left + Px(4.0f), (float)h.rect.top, (float)(h.rect.right - h.rect.left) - Px(8.0f), (float)(h.rect.bottom - h.rect.top));
        DrawMiddle(g, h.label, current ? bold : regular, tr, col, false, true);
        if (i + 1 < m_crumbHits.size()) {
            const CrumbHit& n = m_crumbHits[i + 1];
            int gapL = h.rect.right, gapR = n.rect.left;
            Gdiplus::Font ar(UiFontName(), 11.0f * m_scale, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
            DrawCenter(g, L"›", ar, GF((float)gapL, (float)(h.rect.top), (float)(gapR - gapL), (float)(h.rect.bottom - h.rect.top)), theme::Subtle());
        }
    }
}

void MainWindow::PaintTreeArea(Gdiplus::Graphics& g) {
    DrawCard(g, ToRectF(m_rcTreeCard), 11.0f * m_scale);
    Gdiplus::Font title(UiFontName(), 12.5f * m_scale, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::Font small(UiFontName(), 10.0f * m_scale, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    float x = (float)m_rcTreeCard.left + Px(14.0f);
    float y = (float)m_rcTreeCard.top + Px(8.0f);
    DrawTextClipped(g, L"目录树", title, GF(x, y, 120.0f * m_scale, 18.0f * m_scale), theme::Text(), false, false);
    std::wstring rightText;
    if (IsBusy()) rightText = L"扫描中，完成后显示";
    else if (HasResult() && !m_view.nodes.empty()) {
        rightText = FormatCount(m_view.nodes[0].dirCount) + L" 个目录";
    } else rightText = L"空";
    DrawRight(g, rightText, small, GF((float)m_rcTreeCard.right - Px(150.0f), y, 136.0f * m_scale, 18.0f * m_scale), theme::Muted());
    // 目录树是原生 TreeView 子控件；有结果时由它盖住这片区域，这里只画标题和空态提示。
    bool showTree = HasResult() && m_scan && !m_view.nodes.empty() && !IsBusy();
    if (showTree) return;
    std::wstring msg;
    if (IsBusy()) msg = L"正在扫描目录…";
    else if (HasResult() && m_scan) msg = L"当前过滤条件下没有可显示的目录\n调整过滤条件后可重新查看目录树";
    else msg = L"扫描完成后在此显示目录树\n点击目录项可与右侧 Treemap 联动";
    Gdiplus::RectF tr((float)m_rcTree.left + Px(16.0f), (float)m_rcTree.top + Px(20.0f), (float)(m_rcTree.right - m_rcTree.left) - Px(32.0f), (float)(m_rcTree.bottom - m_rcTree.top) - Px(40.0f));
    if (tr.Height > Px(40.0f)) {
        Gdiplus::StringFormat fmt;
        fmt.SetAlignment(Gdiplus::StringAlignmentCenter);
        fmt.SetLineAlignment(Gdiplus::StringAlignmentCenter);
        fmt.SetTrimming(Gdiplus::StringTrimmingEllipsisWord);
        fmt.SetFormatFlags(Gdiplus::StringFormatFlagsLineLimit);
        Gdiplus::SolidBrush br(theme::Subtle());
        Gdiplus::Font f(UiFontName(), 11.0f * m_scale, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        g.DrawString(msg.c_str(), -1, &f, tr, &fmt, &br);
    }
}

void MainWindow::PaintTopList(Gdiplus::Graphics& g) {
    DrawCard(g, ToRectF(m_rcTopCard), 11.0f * m_scale);
    m_topHits.clear();
    Gdiplus::Font title(UiFontName(), 12.5f * m_scale, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::Font small(UiFontName(), 9.5f * m_scale, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::Font rowFont(UiFontName(), 11.5f * m_scale, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::Font rowBold(UiFontName(), 11.5f * m_scale, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    float x = (float)m_rcTopCard.left + Px(14.0f);
    float y = (float)m_rcTopCard.top + Px(8.0f);
    DrawTextClipped(g, L"最大文件", title, GF(x, y, 100.0f * m_scale, 18.0f * m_scale), theme::Text(), false, false);
    // 扫描中显示进度快照里的实时 Top（不记录命中区、不可点），完成后切到当前视图 Top 项。
    bool live = IsBusy();
    bool hasRes = HasResult();
    DrawRight(g, live ? L"实时 · Top 文件" : (hasRes ? L"当前视图" : L"空"), small,
              GF((float)m_rcTopCard.right - Px(130.0f), y, 116.0f * m_scale, 18.0f * m_scale), live ? theme::Accent() : theme::Muted());

    float rowH = (float)Px(26.0f);
    float startY = (float)m_rcTopCard.top + m_topHeaderH + Px(2.0f);
    float left = (float)m_rcTopCard.left + Px(10.0f);
    float right = (float)m_rcTopCard.right - Px(12.0f);
    int rows = std::max(0, m_topRows);
    if (rows == 0) return;
    if (live) {
        int count = std::min((int)m_liveTop.size(), rows);
        if (count == 0) {
            Gdiplus::Font f(UiFontName(), 11.0f * m_scale, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
            DrawTextClipped(g, L"正在发现较大的文件…", f, GF(left + Px(4.0f), startY + Px(4.0f), right - left, rowH), theme::Subtle(), false, true);
            return;
        }
        for (int i = 0; i < count; ++i) {
            const TopFile& tf = m_liveTop[(size_t)i];
            float ry = startY + rowH * i;
            std::wstring rank = FormatCount((u64)(i + 1));
            DrawTextClipped(g, rank, small, GF(left, ry, Px(18.0f), rowH), theme::Subtle(), false, false);
            std::wstring ext = ExtractExtensionLower(tf.name);
            FileCategory cat = ClassifyExtension(ext, 0);
            Gdiplus::Color dot = theme::CategoryColor(cat);
            Gdiplus::SolidBrush sb(dot);
            g.FillEllipse(&sb, left + Px(20.0f), ry + (rowH - Px(8.0f)) * 0.5f, (float)Px(8.0f), (float)Px(8.0f));
            std::wstring sizeText = FormatBytes(tf.size);
            float sizeW = MeasureTextWidth(g, sizeText, rowBold);
            float nameX = left + Px(34.0f);
            float nameW = right - sizeW - Px(8.0f) - nameX;
            if (nameW > Px(20.0f)) DrawTextClipped(g, tf.name, rowFont, GF(nameX, ry, nameW, rowH), theme::Text(), false, true);
            DrawRight(g, sizeText, rowBold, GF(right - sizeW - Px(2.0f), ry, sizeW + Px(4.0f), rowH), theme::Text());
        }
        return;
    }
    if (!hasRes || !m_scan) {
        Gdiplus::Font f(UiFontName(), 11.0f * m_scale, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        DrawTextClipped(g, L"扫描完成后显示当前视图中最大的文件", f, GF(left + Px(4.0f), startY + Px(4.0f), right - left, rowH * 2.0f), theme::Subtle(), true, true);
        return;
    }
    int count = std::min((int)m_topItems.size(), rows);
    if (count == 0) {
        Gdiplus::Font f(UiFontName(), 11.0f * m_scale, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        DrawTextClipped(g, L"当前视图没有非零大小的文件", f, GF(left + Px(4.0f), startY + Px(4.0f), right - left, rowH), theme::Subtle(), false, true);
        return;
    }
    for (int i = 0; i < count; ++i) {
        int vi = m_topItems[(size_t)i];
        if (vi < 0 || vi >= (int)m_view.nodes.size()) continue;
        const ViewNode& vn = m_view.nodes[(size_t)vi];
        std::wstring name = ViewNodeName(m_view, *m_scan, vi);
        std::wstring sizeText = FormatBytes(ViewNodeSize(vn, m_useLogical));
        float ry = startY + rowH * i;
        TopHit th;
        th.rect.left = (LONG)left; th.rect.top = (LONG)ry; th.rect.right = (LONG)right; th.rect.bottom = (LONG)(ry + rowH);
        th.viewIndex = vi; th.live = false;
        m_topHits.push_back(th);
        if (m_mainHover.kind == 4 && m_mainHover.index == i) {
            DrawRoundedRect(g, GF(left, ry + 1.0f, right - left, rowH - 2.0f), 6.0f * m_scale, theme::HoverBg(), Gdiplus::Color(0, 0, 0, 0));
        }
        std::wstring rank = FormatCount((u64)(i + 1));
        DrawTextClipped(g, rank, small, GF(left, ry, Px(18.0f), rowH), theme::Subtle(), false, false);
        Gdiplus::Color dot = theme::CategoryColor(vn.isDirectory() ? CAT_FOLDER : vn.category);
        Gdiplus::SolidBrush sb(dot);
        g.FillEllipse(&sb, left + Px(20.0f), ry + (rowH - Px(8.0f)) * 0.5f, (float)Px(8.0f), (float)Px(8.0f));
        float sizeW = MeasureTextWidth(g, sizeText, rowBold);
        float nameX = left + Px(34.0f);
        float nameW = right - sizeW - Px(8.0f) - nameX;
        if (nameW > Px(20.0f)) DrawTextClipped(g, name, rowFont, GF(nameX, ry, nameW, rowH), theme::Text(), false, true);
        DrawRight(g, sizeText, rowBold, GF(right - sizeW - Px(2.0f), ry, sizeW + Px(4.0f), rowH), theme::Text());
    }
}

// 悬浮项优先于选中项；鼠标移开后回落到选中项。
const TreemapItem* MainWindow::DetailsItem() const {
    if (!m_treemap || !m_scan || !HasResult()) return NULL;
    const TreemapScene& sc = m_treemap->Scene();
    if (sc.items.empty()) return NULL;
    if (m_hoverScene >= 0 && m_hoverScene < (int)sc.items.size()) return &sc.items[(size_t)m_hoverScene];
    if (m_selectedScene >= 0 && m_selectedScene < (int)sc.items.size()) return &sc.items[(size_t)m_selectedScene];
    return NULL;
}

void MainWindow::PaintSummary(Gdiplus::Graphics& g) {
    Gdiplus::GraphicsState st = g.Save();
    g.SetClip(ToRectF(m_rcSummary));
    DrawCard(g, ToRectF(m_rcSummary), 11.0f * m_scale);
    float s = m_scale;
    float x0 = (float)m_rcSummary.left + 16.0f * s;
    float x1 = (float)m_rcSummary.right - 16.0f * s;
    float T = (float)m_rcSummary.top;
    float W = x1 - x0;
    Gdiplus::Font title(UiFontName(), 12.5f * s, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::Font small(UiFontName(), 9.5f * s, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::Font mid(UiFontName(), 11.0f * s, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::Font big(UiFontName(), 24.0f * s, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::Font statVal(UiFontName(), 13.5f * s, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    DrawTextClipped(g, L"扫描摘要", title, GF(x0, T + 12.0f * s, 120.0f * s, 20.0f * s), theme::Text(), false, false);

    if (IsBusy()) {
        bool paused = m_phase == PHASE_PAUSED;
        bool cancelling = m_phase == PHASE_CANCELLING;
        DrawRoundedRect(g, GF(x1 - 72.0f * s, T + 11.0f * s, 72.0f * s, 22.0f * s), 11.0f * s,
                        paused ? Gdiplus::Color(254, 243, 199) : (cancelling ? Gdiplus::Color(254, 226, 226) : theme::AccentSoft()),
                        Gdiplus::Color(0, 0, 0, 0));
        DrawCenter(g, paused ? L"已暂停" : (cancelling ? L"取消中" : L"扫描中"), small,
                   GF(x1 - 72.0f * s, T + 11.0f * s, 72.0f * s, 22.0f * s),
                   paused ? Gdiplus::Color(180, 83, 9) : (cancelling ? theme::Danger() : theme::Accent()));
        DrawTextClipped(g, L"已发现大小", small, GF(x0, T + 40.0f * s, W, 16.0f * s), theme::Muted(), false, false);
        DrawTextClipped(g, FormatBytes(m_progress.logicalBytes), big, GF(x0, T + 53.0f * s, W, 34.0f * s), theme::Text(), false, false);
        std::wstring rangeText = m_sourceDesc.empty() ? (m_progress.currentPath.empty() ? std::wstring(L"—") : m_progress.currentPath) : m_sourceDesc;
        DrawTextClipped(g, L"当前范围：" + rangeText, small, GF(x0, T + 88.0f * s, W, 17.0f * s), theme::Muted(), false, true);
        float colW = W / 3.0f;
        DrawTextClipped(g, L"文件数", small, GF(x0, T + 112.0f * s, colW, 15.0f * s), theme::Muted(), false, false);
        DrawTextClipped(g, L"目录数", small, GF(x0 + colW, T + 112.0f * s, colW, 15.0f * s), theme::Muted(), false, false);
        DrawTextClipped(g, L"读取错误", small, GF(x0 + colW * 2.0f, T + 112.0f * s, colW, 15.0f * s), theme::Muted(), false, false);
        DrawTextClipped(g, FormatCount(m_progress.files), statVal, GF(x0, T + 126.0f * s, colW, 21.0f * s), theme::Text(), false, true);
        DrawTextClipped(g, FormatCount(m_progress.dirs), statVal, GF(x0 + colW, T + 126.0f * s, colW, 21.0f * s), theme::Text(), false, true);
        DrawTextClipped(g, FormatCount(m_progress.errors), statVal, GF(x0 + colW * 2.0f, T + 126.0f * s, colW, 21.0f * s), m_progress.errors > 0 ? theme::Danger() : theme::Text(), false, true);
        double speed = m_progress.elapsedSeconds > 0.05 ? (double)m_progress.logicalBytes / m_progress.elapsedSeconds : 0.0;
        std::wstring perf = L"耗时 " + FormatDuration(m_progress.elapsedSeconds) + L"   ·   平均速度 " + FormatBytes((u64)speed) + L"/s";
        DrawTextClipped(g, perf, mid, GF(x0, T + 154.0f * s, W, 18.0f * s), theme::Muted(), false, true);
        std::wstring skipped = L"已跳过重解析点 " + FormatCount(m_progress.skippedReparse) + L"   ·   排除目录 " + FormatCount(m_progress.excludedDirs);
        DrawTextClipped(g, skipped, small, GF(x0, T + 178.0f * s, W, 16.0f * s), theme::Muted(), false, true);
        if (m_progress.aggregatedFiles > 0) {
            DrawTextClipped(g, L"节点上限：聚合 " + FormatCount(m_progress.aggregatedFiles) + L" 个文件", small, GF(x0, T + 198.0f * s, W, 16.0f * s), theme::Muted(), false, true);
        }
        g.Restore(st);
        return;
    }

    if (HasResult() && m_scan && !m_view.nodes.empty()) {
        const ScanResult& scan = *m_scan;
        u64 viewSize = ViewNodeSize(m_view.nodes[0], m_useLogical);
        u64 originalSize = NodeSizeForMetric(scan.nodes[0], m_useLogical);
        // 没开过滤但视图比原始小，说明是回收站删除后裁剪过内存视图。
        bool filtered = m_filter.anyActive() || viewSize != originalSize;
        if (!m_snapshotLabel.empty()) {
            DrawRoundedRect(g, GF(x1 - 52.0f * s, T + 11.0f * s, 52.0f * s, 22.0f * s), 11.0f * s, theme::AccentSoft(), Gdiplus::Color(0, 0, 0, 0));
            DrawCenter(g, L"快照", small, GF(x1 - 52.0f * s, T + 11.0f * s, 52.0f * s, 22.0f * s), theme::Accent());
        } else {
            DrawRoundedRect(g, GF(x1 - 62.0f * s, T + 11.0f * s, 62.0f * s, 22.0f * s), 11.0f * s, theme::C(240, 253, 244), Gdiplus::Color(0, 0, 0, 0));
            DrawCenter(g, L"实时扫描", small, GF(x1 - 62.0f * s, T + 11.0f * s, 62.0f * s, 22.0f * s), theme::Success());
        }
        DrawTextClipped(g, filtered ? L"当前视图大小" : L"已扫描大小", small, GF(x0, T + 39.0f * s, W, 15.0f * s), theme::Muted(), false, false);
        DrawTextClipped(g, FormatBytes(viewSize), big, GF(x0, T + 51.0f * s, W, 34.0f * s), theme::Text(), false, false);
        std::wstring line;
        if (m_filter.anyActive()) {
            line = L"原始 " + FormatBytes(originalSize) + L"  ·  过滤：" + m_filter.Describe();
        } else if (filtered) {
            line = L"原始扫描 " + FormatBytes(originalSize) + L"（已移除项目后更新）";
        } else {
            line = L"节点 " + FormatCount((u64)m_view.nodes.size()) + L" 个  ·  扫描根 " + FormatCount(scan.summary.rootCount) + L" 个";
        }
        DrawTextClipped(g, line, small, GF(x0, T + 88.0f * s, W, 16.0f * s), theme::Muted(), false, true);
        float colW = W / 3.0f;
        DrawTextClipped(g, L"文件数", small, GF(x0, T + 110.0f * s, colW, 15.0f * s), theme::Muted(), false, false);
        DrawTextClipped(g, L"目录数", small, GF(x0 + colW, T + 110.0f * s, colW, 15.0f * s), theme::Muted(), false, false);
        DrawTextClipped(g, L"读取错误", small, GF(x0 + colW * 2.0f, T + 110.0f * s, colW, 15.0f * s), theme::Muted(), false, false);
        DrawTextClipped(g, FormatCount(m_view.nodes[0].fileCount), statVal, GF(x0, T + 124.0f * s, colW, 21.0f * s), theme::Text(), false, true);
        DrawTextClipped(g, FormatCount(m_view.nodes[0].dirCount), statVal, GF(x0 + colW, T + 124.0f * s, colW, 21.0f * s), theme::Text(), false, true);
        DrawTextClipped(g, FormatCount(scan.summary.errorCount), statVal, GF(x0 + colW * 2.0f, T + 124.0f * s, colW, 21.0f * s), scan.summary.errorCount > 0 ? theme::Danger() : theme::Text(), false, true);
        line = L"耗时 " + FormatDuration(scan.summary.elapsedSeconds) + L"  ·  均速 " +
               FormatBytes((u64)scan.summary.bytesPerSecond) + L"/s  ·  跳过链接 " + FormatCount(scan.summary.skippedReparse);
        DrawTextClipped(g, line, mid, GF(x0, T + 151.0f * s, W, 18.0f * s), theme::Muted(), false, true);
        // disk usage
        if (!scan.volumes.empty()) {
            u64 total = 0, freeB = 0;
            for (size_t i = 0; i < scan.volumes.size(); ++i) { total += scan.volumes[i].totalBytes; freeB += scan.volumes[i].freeBytes; }
            double usedRatio = total > 0 ? (double)(total - freeB) / (double)total : 0.0;
            std::wstring prefix = scan.volumes.size() == 1 ? (L"磁盘 " + scan.volumes[0].rootPath) : std::wstring(L"磁盘合计");
            line = prefix + L"  " + FormatBytes(total) + L"  ·  可用 " + FormatBytes(freeB) + L"  ·  已用 " + FormatPercent(usedRatio, 0);
            DrawTextClipped(g, line, small, GF(x0, T + 173.0f * s, W, 16.0f * s), theme::Text(), false, true);
            Gdiplus::RectF track(x0, T + 192.0f * s, W, 5.0f * s);
            DrawRoundedRect(g, track, 2.5f * s, theme::C(226, 232, 240), Gdiplus::Color(0, 0, 0, 0));
            float fillW = (float)(track.Width * usedRatio);
            if (fillW > 1.0f) DrawRoundedRect(g, Gdiplus::RectF(track.X, track.Y, fillW, track.Height), 2.5f * s, theme::Accent(), Gdiplus::Color(0, 0, 0, 0));
        }
        std::wstring footer;
        if (scan.summary.errorCount > 0) footer = L"读取错误 " + FormatCount(scan.summary.errorCount) + L" 个 · 详情见 logs 目录扫描日志";
        else if (scan.summary.nodeCapReached) footer = L"达到节点上限：聚合 " + FormatCount(scan.summary.aggregatedFiles) + L" 个文件为“其他”";
        else if (scan.summary.skippedReparse > 0) footer = L"已跳过重解析点 " + FormatCount(scan.summary.skippedReparse) + L" 个（不跟随符号链接/junction）";
        else if (scan.summary.excludedDirs > 0) footer = L"已按设置排除目录 " + FormatCount(scan.summary.excludedDirs) + L" 个";
        else if (!m_snapshotLabel.empty()) footer = m_snapshotLabel + L" · 只读加载";
        else footer = L"扫描完成，未发现读取错误";
        DrawTextClipped(g, footer, small, GF(x0, T + 203.0f * s, W, 16.0f * s), scan.summary.errorCount > 0 ? theme::Danger() : theme::Muted(), false, true);
        g.Restore(st);
        return;
    }

    // Idle / cancelled / failed
    std::wstring status;
    if (m_phase == PHASE_CANCELLED) status = L"上次扫描已取消";
    else if (m_phase == PHASE_FAILED) status = L"上次扫描失败";
    else status = L"尚未开始扫描";
    DrawTextClipped(g, status, Gdiplus::Font(UiFontName(), 17.0f * s, Gdiplus::FontStyleBold, Gdiplus::UnitPixel),
                    GF(x0, T + 52.0f * s, W, 30.0f * s), theme::Text(), false, true);
    std::wstring msg = L"选择扫描范围后点击“扫描”按钮。\n可扫描整个盘符、汇总所有本地磁盘，或添加多个文件夹作为扫描根。\n\n扫描采用后台线程池，界面可拖动、可暂停/继续、可随时取消。";
    DrawMiddle(g, msg, Gdiplus::Font(UiFontName(), 11.0f * s, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel),
               GF(x0, T + 96.0f * s, W, 108.0f * s), theme::Muted(), true, true);
    if (!m_notice.empty()) {
        DrawTextClipped(g, m_notice, small, GF(x0, T + 202.0f * s, W, 16.0f * s), theme::Muted(), false, true);
    }
    g.Restore(st);
}

void MainWindow::PaintDetails(Gdiplus::Graphics& g) {
    Gdiplus::GraphicsState st = g.Save();
    g.SetClip(ToRectF(m_rcDetails));
    DrawCard(g, ToRectF(m_rcDetails), 11.0f * m_scale);
    float s = m_scale;
    float x0 = (float)m_rcDetails.left + 16.0f * s;
    float x1 = (float)m_rcDetails.right - 16.0f * s;
    float T = (float)m_rcDetails.top;
    float W = x1 - x0;
    Gdiplus::Font title(UiFontName(), 12.5f * s, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::Font small(UiFontName(), 9.5f * s, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::Font body(UiFontName(), 11.0f * s, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::Font nameFont(UiFontName(), 13.5f * s, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::Font big(UiFontName(), 20.0f * s, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    DrawTextClipped(g, L"项目详情", title, GF(x0, T + 12.0f * s, 120.0f * s, 20.0f * s), theme::Text(), false, false);

    const TreemapItem* item = DetailsItem();
    if (!item) {
        DrawTextClipped(g, L"将鼠标悬浮在矩形上查看名称、完整路径、大小和占比。\n\n单击目录矩形下钻；右键可打开、复制路径、查看属性或移到回收站。",
                        body, GF(x0, T + 42.0f * s, W, (float)(m_rcDetails.bottom - m_rcDetails.top) - 58.0f * s), theme::Muted(), true, true);
        g.Restore(st);
        return;
    }
    const ViewTree& view = m_view;
    const ScanResult& scan = *m_scan;
    bool synthetic = item->synthetic;
    const Node* srcNode = synthetic ? NULL : ViewSourceNode(view, scan, item->viewIndex);
    const ViewNode* vn = (!synthetic && item->viewIndex >= 0 && item->viewIndex < (int)view.nodes.size()) ? &view.nodes[(size_t)item->viewIndex] : NULL;
    std::wstring name = SceneItemName(m_treemap->Scene(), view, scan, *item);
    std::wstring path;
    bool isDir = false;
    std::wstring typeText;
    FileCategory cat = CAT_OTHER;
    u64 fileCount = 0, dirCount = 0;
    FILETIME modified;
    modified.dwLowDateTime = 0; modified.dwHighDateTime = 0;
    // synthetic 是界面聚合出的“其他”项，没有 source 节点，路径借父节点拼出来。
    if (synthetic) {
        const Node* pn = ViewSourceNode(view, scan, item->parentView);
        path = pn ? pn->path + L"  ›  更小项目汇总" : L"";
        typeText = L"界面聚合（显示用）";
        cat = CAT_OTHER;
        fileCount = item->syntheticCount;
        dirCount = 0;
    } else {
        if (!srcNode) { g.Restore(st); return; }
        path = srcNode->path;
        isDir = srcNode->isDirectory();
        cat = isDir ? CAT_FOLDER : srcNode->category;
        if (srcNode->isVirtual()) typeText = L"虚拟根（汇总）";
        else if (srcNode->isAggregated()) typeText = L"聚合节点（节点上限）";
        else if (isDir) typeText = L"文件夹";
        else typeText = std::wstring(L"文件  ·  ") + CategoryName(srcNode->category);
        fileCount = vn ? vn->fileCount : srcNode->fileCount;
        dirCount = vn ? vn->dirCount : srcNode->dirCount;
        modified = srcNode->lastWrite;
    }
    // dot + type
    Gdiplus::SolidBrush dot(theme::CategoryColor(cat));
    g.FillEllipse(&dot, x0, T + 43.0f * s, 8.0f * s, 8.0f * s);
    DrawTextClipped(g, typeText, small, GF(x0 + 14.0f * s, T + 38.0f * s, W - 14.0f * s, 18.0f * s), theme::Muted(), false, true);
    // name
    DrawTextClipped(g, name, nameFont, GF(x0, T + 58.0f * s, W, 38.0f * s), theme::Text(), true, true);
    // path
    DrawTextClipped(g, path, small, GF(x0, T + 100.0f * s, W, 44.0f * s), theme::Muted(), true, true);
    // divider
    Gdiplus::Pen sep(theme::Border(), 1.0f);
    g.DrawLine(&sep, x0, T + 148.0f * s, x1, T + 148.0f * s);
    // size + percent
    std::wstring sizeText = SceneItemSizeText(m_treemap->Scene(), view, scan, *item, m_useLogical);
    double parentPct = 0.0;
    if (synthetic) {
        if (item->parentView >= 0 && item->parentView < (int)view.nodes.size()) {
            u64 ps = ViewNodeSize(view.nodes[(size_t)item->parentView], m_useLogical);
            if (ps > 0) parentPct = (double)item->size / (double)ps;
        }
    } else if (vn && vn->parent >= 0) {
        u64 ps = ViewNodeSize(view.nodes[(size_t)vn->parent], m_useLogical);
        if (ps > 0) parentPct = (double)ViewNodeSize(*vn, m_useLogical) / (double)ps;
    }
    DrawTextClipped(g, sizeText, big, GF(x0, T + 156.0f * s, W, 26.0f * s), theme::Text(), false, true);
    DrawRight(g, L"占父级 " + FormatPercent(parentPct), small, GF(x0 + W * 0.45f, T + 159.0f * s, W * 0.55f, 22.0f * s), theme::Muted());
    std::wstring line;
    if (synthetic) {
        line = FormatCount(fileCount) + L" 个更小项目  ·  界面显示聚合";
    } else if (isDir) {
        line = L"文件 " + FormatCount(fileCount) + L" 个  ·  子目录 " + FormatCount(dirCount) + L" 个";
    } else if (srcNode && srcNode->isAggregated()) {
        line = FormatCount(fileCount) + L" 个文件（节点上限聚合）";
    } else {
        std::wstring extLine = (srcNode && !srcNode->ext.empty()) ? (L"扩展名 ." + srcNode->ext + L"  ·  ") : std::wstring();
        std::wstring mod = L"修改于 " + FormatDateTime(modified);
        line = extLine + mod;
    }
    DrawTextClipped(g, line, small, GF(x0, T + 186.0f * s, W, 16.0f * s), theme::Muted(), false, true);
    if (synthetic) {
        DrawTextClipped(g, L"更小项目因数量过多被合并显示；过滤后可查看单项。", small, GF(x0, T + 204.0f * s, W, 16.0f * s), theme::Subtle(), false, true);
    } else if (isDir) {
        DrawTextClipped(g, L"修改于 " + FormatDateTime(modified), small, GF(x0, T + 204.0f * s, W, 16.0f * s), theme::Muted(), false, true);
    } else if (srcNode && srcNode->isAggregated()) {
        DrawTextClipped(g, L"聚合节点不参与扩展名与日期过滤", small, GF(x0, T + 204.0f * s, W, 16.0f * s), theme::Subtle(), false, true);
    }
    g.Restore(st);
}

void MainWindow::PaintLegend(Gdiplus::Graphics& g) {
    Gdiplus::GraphicsState st = g.Save();
    g.SetClip(ToRectF(m_rcLegend));
    DrawCard(g, ToRectF(m_rcLegend), 11.0f * m_scale);
    float s = m_scale;
    float x0 = (float)m_rcLegend.left + 16.0f * s;
    float T = (float)m_rcLegend.top;
    float W = (float)(m_rcLegend.right - m_rcLegend.left) - 32.0f * s;
    Gdiplus::Font title(UiFontName(), 12.5f * s, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::Font body(UiFontName(), 10.5f * s, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    DrawTextClipped(g, L"颜色图例", title, GF(x0, T + 12.0f * s, 120.0f * s, 20.0f * s), theme::Text(), false, false);
    float colW = W * 0.5f;
    for (int i = 0; i < 8; ++i) {
        int col = i % 2, row = i / 2;
        float x = x0 + colW * col;
        float y = T + 42.0f * s + row * 22.0f * s;
        DrawCategorySwatch(g, x, y + 4.0f * s, 10.0f * s, theme::CategoryColor(kLegendOrder[i]));
        DrawTextClipped(g, CategoryName(kLegendOrder[i]), body, GF(x + 17.0f * s, y, colW - 20.0f * s, 20.0f * s), theme::Text(), false, true);
    }
    // 侧栏最底部的一行小字。
    Gdiplus::Font footer(UiFontName(), 10.0f * s, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::StringFormat footerFmt;
    footerFmt.SetAlignment(Gdiplus::StringAlignmentCenter);
    footerFmt.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
    Gdiplus::SolidBrush footerBrush(theme::Muted());
    Gdiplus::RectF footerRect((float)m_rcLegend.left + 8.0f * s, T + 132.0f * s,
                              (float)(m_rcLegend.right - m_rcLegend.left) - 16.0f * s, 18.0f * s);
    g.DrawString(L"少女祈祷中....", -1, &footer, footerRect, &footerFmt, &footerBrush);
    g.Restore(st);
}

std::wstring MainWindow::CurrentPathDisplay() const {
    if (HasResult() && m_scan && !m_view.nodes.empty()) {
        const Node* n = ViewSourceNode(m_view, *m_scan, m_zoomRoot);
        if (n) return n->path.empty() ? n->name : n->path;
    }
    if (IsBusy()) {
        if (!m_progress.currentPath.empty()) return m_progress.currentPath;
        return L"正在准备扫描根目录…";
    }
    std::wstring t, s;
    bool hr = false;
    UpdateRangeLabels(t, s, hr);
    return hr ? t : L"准备就绪";
}

void MainWindow::PaintStatus(Gdiplus::Graphics& g, int w, int h) {
    float s = m_scale;
    float statusTop = (float)h - (float)m_statusH;
    Gdiplus::SolidBrush bg(theme::Card());
    g.FillRectangle(&bg, 0.0f, statusTop, (float)w, (float)m_statusH);
    Gdiplus::Pen top(theme::Border(), 1.0f);
    g.DrawLine(&top, 0.0f, statusTop + 0.5f, (float)w, statusTop + 0.5f);

    Gdiplus::Font pathFont(UiFontName(), 10.5f * s, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::Font fieldFont(UiFontName(), 10.5f * s, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::Font valFont(UiFontName(), 10.5f * s, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::Font pctFont(UiFontName(), 9.5f * s, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);

    bool busy = IsBusy();
    bool hasRes = HasResult();
    std::wstring leftText;
    // 空闲时优先显示操作提示（m_notice），扫描中始终显示当前路径。
    if (!m_notice.empty() && !busy) leftText = m_notice;
    else leftText = CurrentPathDisplay();
    u64 files = 0, bytes = 0, errors = 0;
    double elapsed = 0.0, speed = 0.0;
    if (busy) {
        files = m_progress.files;
        bytes = m_progress.logicalBytes;
        errors = m_progress.errors;
        elapsed = m_progress.elapsedSeconds;
        speed = elapsed > 0.05 ? (double)bytes / elapsed : 0.0;
    } else if (hasRes && m_scan) {
        files = m_scan->summary.fileCount;
        bytes = NodeSizeForMetric(m_scan->nodes[0], m_useLogical);
        errors = m_scan->summary.errorCount;
        elapsed = m_scan->summary.elapsedSeconds;
        speed = m_scan->summary.bytesPerSecond;
    }

    float rowH = (float)m_statusH;
    float cy = statusTop;
    float rightEdge = (float)w - 14.0f * s;
    float barW = 112.0f * s;
    float pctW = 50.0f * s;
    float barX = rightEdge - pctW - barW;
    float barY = statusTop + rowH * 0.5f - 2.5f * s;
    Gdiplus::RectF track(barX, barY, barW, 5.0f * s);
    DrawRoundedRect(g, track, 2.5f * s, theme::C(226, 232, 240), Gdiplus::Color(0, 0, 0, 0));
    std::wstring pctText;
    if (hasRes) {
        DrawRoundedRect(g, track, 2.5f * s, theme::Accent(), Gdiplus::Color(0, 0, 0, 0));
        pctText = L"100%";
    } else if (busy) {
        float pillW = track.Width * 0.34f;
        float pos = 0.0f;
        // 扫描阶段没有确定进度，画一个 1.6s 循环的滑块；暂停时停在 1/3 处。
        if (m_phase == PHASE_PAUSED) pos = track.Width * 0.33f;
        else {
            ULONGLONG tick = GetTickCount64();
            float period = 1600.0f;
            float t = (float)(tick % (ULONGLONG)period) / period;
            pos = (track.Width + pillW) * t - pillW;
        }
        if (pos < 0) pos = 0;
        if (pos + pillW > track.Width) pillW = track.Width - pos;
        if (pillW > 0.5f) {
            Gdiplus::Color c = m_phase == PHASE_PAUSED ? Gdiplus::Color(245, 158, 11) : (m_phase == PHASE_CANCELLING ? theme::Danger() : theme::Accent());
            DrawRoundedRect(g, Gdiplus::RectF(track.X + pos, barY, pillW, track.Height), 2.5f * s, c, Gdiplus::Color(0, 0, 0, 0));
        }
        pctText = m_phase == PHASE_PAUSED ? L"已暂停" : (m_phase == PHASE_CANCELLING ? L"取消中" : L"扫描中");
    } else {
        pctText = L"0%";
    }
    DrawTextClipped(g, pctText, pctFont, GF(barX + barW + 7.0f * s, cy, pctW, rowH), hasRes ? theme::Accent() : (busy ? theme::Accent() : theme::Subtle()), false, false);
    float fieldsRight = barX - 18.0f * s;

    struct Field { std::wstring text; };
    Field fields[5];
    std::wstring fBytes = FormatBytes(bytes);
    fields[0].text = L"错误 " + FormatCount(errors);
    fields[1].text = L"速度 " + FormatBytes((u64)speed) + L"/s";
    fields[2].text = L"耗时 " + FormatDuration(elapsed);
    fields[3].text = L"大小 " + fBytes;
    fields[4].text = L"文件 " + FormatCount(files);
    // 先量出右侧 5 个字段的总宽，剩余空间留给左边路径。
    float fx = fieldsRight;
    for (int i = 0; i < 5; ++i) {
        float fw = MeasureTextWidth(g, fields[i].text, fieldFont) + 4.0f * s;
        fx -= fw + 14.0f * s;
    }
    float pathRight = fx + 14.0f * s;
    float pathWidth = pathRight - 14.0f * s - 16.0f * s;
    if (pathWidth < 120.0f * s) pathWidth = 120.0f * s;
    if (hasRes || busy) {
        // draw fields only when path area has enough room
        float xx = fx + 14.0f * s;
        for (int i = 0; i < 5; ++i) {
            float fw = MeasureTextWidth(g, fields[i].text, fieldFont);
            Gdiplus::Color c = (i == 0 && errors > 0) ? theme::Danger() : theme::Muted();
            DrawTextClipped(g, fields[i].text, fieldFont, GF(xx, cy, fw + 8.0f * s, rowH), c, false, false);
            xx += fw + 14.0f * s;
        }
    }
    Gdiplus::SolidBrush pb(theme::Text());
    DrawTextClipped(g, leftText, busy ? pathFont : pathFont, GF(14.0f * s, cy, pathWidth, rowH), m_notice.empty() || busy ? theme::Muted() : theme::Text(), false, true);
}

void MainWindow::PaintMain(HDC hdc, int w, int h) {
    Gdiplus::Graphics g(hdc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
    Gdiplus::SolidBrush bg(theme::Bg());
    g.FillRectangle(&bg, 0, 0, w, h);

    float s = m_scale;
    // cards
    DrawCard(g, ToRectF(m_rcNav), 11.0f * s);
    DrawCard(g, ToRectF(m_rcTreeCard), 11.0f * s);
    DrawCard(g, ToRectF(m_rcTopCard), 11.0f * s);
    DrawCard(g, ToRectF(m_rcSummary), 11.0f * s);
    DrawCard(g, ToRectF(m_rcDetails), 11.0f * s);
    DrawCard(g, ToRectF(m_rcLegend), 11.0f * s);
    // center treemap card (rounded border behind child)
    Gdiplus::RectF tc = ToRectF(m_rcTreemapCard);
    DrawRoundedRect(g, Gdiplus::RectF(tc.X, tc.Y + 2.0f, tc.Width, tc.Height), 12.0f * s, Gdiplus::Color(18, 15, 23, 42), Gdiplus::Color(0, 0, 0, 0));
    DrawRoundedRect(g, tc, 12.0f * s, theme::TreemapBg(), theme::Border(), 1.0f);

    PaintTreeArea(g);
    PaintTopList(g);
    PaintNav(g);
    PaintSummary(g);
    PaintDetails(g);
    PaintLegend(g);
    PaintStatus(g, w, h);
}

// ------------------------- main panel mouse -------------------------

void MainWindow::UpdateMainHover(int kind, int index) {
    if (m_mainHover.kind == kind && m_mainHover.index == index) return;
    m_mainHover.kind = kind;
    m_mainHover.index = index;
    if (m_hwnd) InvalidateRect(m_hwnd, NULL, FALSE);
}

void MainWindow::OnMainMouseMove(int x, int y) {
    // WM_MOUSELEAVE 只上报一次，进入窗口时重新注册 TrackMouseEvent。
    if (!m_mainTracking) {
        TRACKMOUSEEVENT tme;
        tme.cbSize = sizeof(tme);
        tme.dwFlags = TME_LEAVE;
        tme.hwndTrack = m_hwnd;
        tme.dwHoverTime = 0;
        TrackMouseEvent(&tme);
        m_mainTracking = true;
    }
    int kind = 0, index = -1;
    bool enabled = false;
    POINT pt; pt.x = x; pt.y = y;
    bool busy = IsBusy();
    if (PtInRect(&m_rcBackBtn, pt)) {
        enabled = !busy && HasResult() && !m_backStack.empty();
        if (enabled) { kind = 1; index = 0; }
    } else if (PtInRect(&m_rcUpBtn, pt)) {
        enabled = !busy && HasResult() && m_zoomRoot != 0;
        if (enabled) { kind = 2; index = 0; }
    } else {
        for (size_t i = 0; i < m_crumbHits.size(); ++i) {
            if (m_crumbHits[i].enabled && PtInRect(&m_crumbHits[i].rect, pt)) { kind = 3; index = (int)i; enabled = true; break; }
        }
        if (kind == 0) {
            for (size_t i = 0; i < m_topHits.size(); ++i) {
                if (PtInRect(&m_topHits[i].rect, pt)) { kind = 4; index = (int)i; enabled = true; break; }
            }
        }
    }
    UpdateMainHover(kind, index);
    SetCursor(LoadCursor(NULL, kind != 0 && enabled ? IDC_HAND : IDC_ARROW));
}

void MainWindow::OnMainMouseLeave() {
    m_mainTracking = false;
    UpdateMainHover(0, -1);
}

void MainWindow::OnMainLButtonDown(int x, int y) {
    POINT pt; pt.x = x; pt.y = y;
    if (PtInRect(&m_rcBackBtn, pt)) {
        if (!IsBusy() && HasResult() && !m_backStack.empty()) DoBack();
        return;
    }
    if (PtInRect(&m_rcUpBtn, pt)) {
        if (!IsBusy() && HasResult() && m_zoomRoot != 0) DoUp();
        return;
    }
    for (size_t i = 0; i < m_crumbHits.size(); ++i) {
        if (m_crumbHits[i].enabled && PtInRect(&m_crumbHits[i].rect, pt)) {
            if (!IsBusy() && HasResult()) SetZoom(m_crumbHits[i].viewIndex, true);
            return;
        }
    }
    for (size_t i = 0; i < m_topHits.size(); ++i) {
        if (PtInRect(&m_topHits[i].rect, pt)) {
            if (!IsBusy() && HasResult() && m_topHits[i].viewIndex >= 0) ActivateTopItem(m_topHits[i].viewIndex);
            return;
        }
    }
}

} // namespace sr
