// 自绘工具栏：按钮、图标和扫描范围框都走 GDI+ 绘制，点击区域在 Layout 里统一算好。
#include "toolbar.h"
#include "commands.h"
#include "render.h"
#include <windowsx.h>
#include <algorithm>
#include <cstdio>

namespace sr {

namespace {
const wchar_t* kToolbarClass = L"SbulkLensToolbar";

enum IconKind {
    ICON_PLAY = 0, ICON_PAUSE, ICON_STOP, ICON_PLUS, ICON_FUNNEL, ICON_EXPORT, ICON_REFRESH
};

struct ButtonDef {
    int cmd;
    std::wstring label;
    int icon;
    std::wstring style;
    float widthDip;
};

void RoundRectPath(Gdiplus::GraphicsPath& p, const Gdiplus::RectF& r, float radius) {
    // GDI+ 没有圆角矩形，用四段 90° 弧拼；半径过大时把直径压到短边，避免弧线错位。
    float d = radius * 2.0f;
    if (r.Width <= 0 || r.Height <= 0) return;
    if (d > r.Width) d = r.Width;
    if (d > r.Height) d = r.Height;
    p.AddArc(r.X, r.Y, d, d, 180.0f, 90.0f);
    p.AddArc(r.X + r.Width - d, r.Y, d, d, 270.0f, 90.0f);
    p.AddArc(r.X + r.Width - d, r.Y + r.Height - d, d, d, 0.0f, 90.0f);
    p.AddArc(r.X, r.Y + r.Height - d, d, d, 90.0f, 90.0f);
    p.CloseFigure();
}

} // namespace

Toolbar::Toolbar()
    : m_hwnd(NULL), m_instance(NULL), m_parent(NULL), m_width(0), m_height(0),
      m_hoverCmd(0), m_pressedCmd(0), m_tracking(false), m_scale(1.0f), m_fontData(NULL) {
    m_state.scale = 1.0f;
}

Toolbar::~Toolbar() {}

bool Toolbar::ButtonEnabled(int cmd) const {
    // 可用性集中在这里判断：扫描中只留暂停/取消，忙时其他入口统一禁用。
    bool busy = m_state.scanning || m_state.cancelling;
    switch (cmd) {
        case CMD_SCAN: return m_state.hasRange && !busy;
        case CMD_PAUSE_TOGGLE: return m_state.scanning && !m_state.cancelling;
        case CMD_CANCEL_SCAN: return m_state.scanning && !m_state.cancelling;
        case CMD_ADD_FOLDER: return !busy;
        case CMD_FILTER_DIALOG: return !busy;
        case CMD_EXPORT_MENU: return !busy && m_state.hasResult;
        case CMD_REFRESH: return !busy;
        case CMD_RANGE_SELECT: return !busy && m_state.hasRange;
        default: return false;
    }
}

void Toolbar::Layout(int width, int height) {
    m_hits.clear();
    m_width = width;
    m_height = height;
    float s = m_scale > 0.1f ? m_scale : 1.0f;
    float pad = 14.0f * s;
    float gap = 7.0f * s;
    float top = 7.0f * s;
    float bh = height - 14.0f * s;
    // 范围框初始宽度取窗口的 22.5%，限制在 230~320 DIP。
    float rangeW = width * 0.225f;
    if (rangeW < 230.0f * s) rangeW = 230.0f * s;
    if (rangeW > 320.0f * s) rangeW = 320.0f * s;

    std::vector<ButtonDef> defs;
    {
        ButtonDef b; b.cmd = CMD_SCAN; b.label = L"扫描"; b.icon = ICON_PLAY; b.style = L"primary"; b.widthDip = 78.0f; defs.push_back(b);
        b.cmd = CMD_PAUSE_TOGGLE; b.label = m_state.paused ? L"继续" : L"暂停"; b.icon = m_state.paused ? ICON_PLAY : ICON_PAUSE; b.style = m_state.paused ? L"soft" : L"secondary"; b.widthDip = 78.0f; defs.push_back(b);
        b.cmd = CMD_CANCEL_SCAN; b.label = L"取消"; b.icon = ICON_STOP; b.style = L"danger"; b.widthDip = 74.0f; defs.push_back(b);
        b.cmd = CMD_ADD_FOLDER; b.label = L"添加文件夹"; b.icon = ICON_PLUS; b.style = L"secondary"; b.widthDip = 106.0f; defs.push_back(b);
        b.cmd = CMD_FILTER_DIALOG; b.label = L"过滤"; b.icon = ICON_FUNNEL; b.style = m_state.filterActive ? L"soft" : L"secondary"; b.widthDip = 76.0f; defs.push_back(b);
        b.cmd = CMD_EXPORT_MENU; b.label = L"导出"; b.icon = ICON_EXPORT; b.style = L"secondary"; b.widthDip = 76.0f; defs.push_back(b);
        b.cmd = CMD_REFRESH; b.label = L"刷新"; b.icon = ICON_REFRESH; b.style = L"secondary"; b.widthDip = 76.0f; defs.push_back(b);
    }
    float total = pad * 2.0f + rangeW + gap;
    for (size_t i = 0; i < defs.size(); ++i) total += defs[i].widthDip * s + (i + 1 < defs.size() ? gap : 0.0f);
    bool compact = total > width;
    if (compact) {
        // 窗口窄时把后四个次要按钮切成纯图标，宽度固定 40 DIP。
        for (int i = 3; i < 7; ++i) { defs[(size_t)i].label.clear(); defs[(size_t)i].widthDip = 40.0f; }
        total = pad * 2.0f + rangeW + gap;
        for (size_t i = 0; i < defs.size(); ++i) total += defs[i].widthDip * s + (i + 1 < defs.size() ? gap : 0.0f);
    }
    if (total > width) {
        // 图标模式还放不下就继续压范围框，最低 150 DIP；再窄只能溢出。
        rangeW = width - (total - rangeW);
        if (rangeW < 150.0f * s) rangeW = 150.0f * s;
    }

    float x = pad;
    Hit rh;
    rh.cmd = CMD_RANGE_SELECT;
    rh.rect.left = (LONG)(x + 0.5f);
    rh.rect.top = (LONG)(top + 0.5f);
    rh.rect.right = (LONG)(x + rangeW + 0.5f);
    rh.rect.bottom = (LONG)(top + bh + 0.5f);
    rh.enabled = ButtonEnabled(CMD_RANGE_SELECT);
    m_hits.push_back(rh);
    x += rangeW + gap;

    // 命中区只记命令、可用性和矩形；按钮文案和图标在 Paint 里按同一套 defs 重新生成。
    for (size_t i = 0; i < defs.size(); ++i) {
        float bw = defs[i].widthDip * s;
        Hit h;
        h.cmd = defs[i].cmd;
        h.rect.left = (LONG)(x + 0.5f);
        h.rect.top = rh.rect.top;
        h.rect.right = (LONG)(x + bw + 0.5f);
        h.rect.bottom = rh.rect.bottom;
        h.enabled = ButtonEnabled(defs[i].cmd);
        m_hits.push_back(h);
        x += bw + (i + 1 < defs.size() ? gap : 0.0f);
    }
}

void Toolbar::Resize(int w, int h) {
    Layout(w, h);
    Invalidate();
}

void Toolbar::SetState(const ToolbarState& state) {
    float newScale = state.scale > 0.1f ? state.scale : 1.0f;
    // 只有缩放、按钮样式或可用性变化才重排；范围标题这类纯文字变化只重绘。
    bool needLayout = (newScale != m_scale) || (state.paused != m_state.paused) || (state.filterActive != m_state.filterActive) ||
                      (state.scanning != m_state.scanning) || (state.cancelling != m_state.cancelling) ||
                      (state.hasRange != m_state.hasRange) || (state.hasResult != m_state.hasResult);
    m_state = state;
    m_state.scale = newScale;
    m_scale = newScale;
    if (needLayout) Layout(m_width, m_height);
    Invalidate();
}

void Toolbar::Invalidate() {
    if (m_hwnd) InvalidateRect(m_hwnd, NULL, FALSE);
}

RECT Toolbar::GetButtonRect(int cmd) const {
    RECT r;
    r.left = r.top = r.right = r.bottom = 0;
    for (size_t i = 0; i < m_hits.size(); ++i) {
        if (m_hits[i].cmd == cmd) { r = m_hits[i].rect; return r; }
    }
    return r;
}

int Toolbar::HitTest(int x, int y) const {
    POINT pt; pt.x = x; pt.y = y;
    for (size_t i = 0; i < m_hits.size(); ++i) {
        if (PtInRect(&m_hits[i].rect, pt)) return m_hits[i].cmd;
    }
    return 0;
}

HWND Toolbar::Create(HWND parent, HINSTANCE instance, float scale) {
    m_parent = parent;
    m_instance = instance;
    m_scale = scale;
    m_state.scale = scale;
    WNDCLASSEXW wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = &Toolbar::WndProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = NULL;
    wc.lpszClassName = kToolbarClass;
    RegisterClassExW(&wc);
    m_hwnd = CreateWindowExW(0, kToolbarClass, L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS, 0, 0, 10, 10, parent, NULL, instance, this);
    return m_hwnd;
}

LRESULT CALLBACK Toolbar::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    Toolbar* self = NULL;
    if (msg == WM_NCCREATE) {
        CREATESTRUCTW* cs = (CREATESTRUCTW*)lp;
        self = (Toolbar*)cs->lpCreateParams;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)self);
        if (self) self->m_hwnd = hwnd;
    } else {
        self = (Toolbar*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    }
    if (self) return self->HandleMessage(hwnd, msg, wp, lp);
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT Toolbar::HandleMessage(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_SIZE:
            Resize(LOWORD(lp), HIWORD(lp));
            return 0;
        case WM_ERASEBKGND:
            // 背景在 Paint 里整块铺，这里跳过擦除；绘制走内存位图双缓冲，悬停重绘不闪。
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc; GetClientRect(hwnd, &rc);
            int w = rc.right - rc.left, h = rc.bottom - rc.top;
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
        case WM_MOUSEMOVE: {
            // 首次移动时注册 TME_LEAVE，否则移出窗口收不到 WM_MOUSELEAVE；悬停和手型只对可用按钮生效。
            if (!m_tracking) {
                TRACKMOUSEEVENT tme;
                tme.cbSize = sizeof(tme);
                tme.dwFlags = TME_LEAVE;
                tme.hwndTrack = hwnd;
                tme.dwHoverTime = 0;
                TrackMouseEvent(&tme);
                m_tracking = true;
            }
            int cmd = HitTest(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
            bool enabled = cmd != 0 && ButtonEnabled(cmd);
            int newHover = enabled ? cmd : 0;
            if (newHover != m_hoverCmd) { m_hoverCmd = newHover; Invalidate(); }
            if (cmd != 0) SetCursor(LoadCursor(NULL, enabled ? IDC_HAND : IDC_ARROW));
            else SetCursor(LoadCursor(NULL, IDC_ARROW));
            return 0;
        }
        case WM_MOUSELEAVE:
            m_tracking = false;
            if (m_hoverCmd != 0) { m_hoverCmd = 0; Invalidate(); }
            return 0;
        case WM_LBUTTONDOWN: {
            int cmd = HitTest(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
            if (cmd != 0 && ButtonEnabled(cmd)) {
                m_pressedCmd = cmd;
                SetCapture(hwnd);
                Invalidate();
            }
            return 0;
        }
        case WM_LBUTTONUP: {
            int cmd = HitTest(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
            int pressed = m_pressedCmd;
            m_pressedCmd = 0;
            if (GetCapture() == hwnd) ReleaseCapture();
            Invalidate();
            // 按下和抬起必须在同一个按钮上才发命令，拖出去松开就当取消。
            if (pressed != 0 && cmd == pressed && ButtonEnabled(cmd)) {
                SendMessageW(GetParent(hwnd), WM_COMMAND, MAKEWPARAM(cmd, 0), (LPARAM)hwnd);
            }
            return 0;
        }
        case WM_CAPTURECHANGED:
            if (m_pressedCmd != 0) { m_pressedCmd = 0; Invalidate(); }
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

void Toolbar::DrawIcon(Gdiplus::Graphics& g, int iconKind, const Gdiplus::RectF& r, const Gdiplus::Color& color, float stroke) {
    Gdiplus::SmoothingMode old = g.GetSmoothingMode();
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    Gdiplus::Pen pen(color, stroke);
    pen.SetStartCap(Gdiplus::LineCapRound);
    pen.SetEndCap(Gdiplus::LineCapRound);
    pen.SetLineJoin(Gdiplus::LineJoinRound);
    Gdiplus::SolidBrush br(color);
    float x = r.X, y = r.Y, w = r.Width, h = r.Height;
    switch (iconKind) {
        case ICON_PLAY: {
            Gdiplus::PointF pts[3] = { Gdiplus::PointF(x + w * 0.24f, y + h * 0.14f), Gdiplus::PointF(x + w * 0.84f, y + h * 0.50f), Gdiplus::PointF(x + w * 0.24f, y + h * 0.86f) };
            g.FillPolygon(&br, pts, 3);
            break;
        }
        case ICON_PAUSE: {
            g.FillRectangle(&br, x + w * 0.24f, y + h * 0.18f, w * 0.20f, h * 0.64f);
            g.FillRectangle(&br, x + w * 0.56f, y + h * 0.18f, w * 0.20f, h * 0.64f);
            break;
        }
        case ICON_STOP: {
            g.FillRectangle(&br, x + w * 0.25f, y + h * 0.25f, w * 0.50f, h * 0.50f);
            break;
        }
        case ICON_PLUS: {
            g.DrawLine(&pen, x + w * 0.50f, y + h * 0.16f, x + w * 0.50f, y + h * 0.84f);
            g.DrawLine(&pen, x + w * 0.16f, y + h * 0.50f, x + w * 0.84f, y + h * 0.50f);
            break;
        }
        case ICON_FUNNEL: {
            Gdiplus::GraphicsPath path;
            path.AddLine(x + w * 0.12f, y + h * 0.16f, x + w * 0.88f, y + h * 0.16f);
            path.AddLine(x + w * 0.88f, y + h * 0.16f, x + w * 0.58f, y + h * 0.52f);
            path.AddLine(x + w * 0.58f, y + h * 0.52f, x + w * 0.58f, y + h * 0.84f);
            path.AddLine(x + w * 0.58f, y + h * 0.84f, x + w * 0.42f, y + h * 0.72f);
            path.AddLine(x + w * 0.42f, y + h * 0.72f, x + w * 0.42f, y + h * 0.52f);
            path.AddLine(x + w * 0.42f, y + h * 0.52f, x + w * 0.12f, y + h * 0.16f);
            path.CloseFigure();
            g.DrawPath(&pen, &path);
            break;
        }
        case ICON_EXPORT: {
            // 托盘上方的箭头
            g.DrawLine(&pen, x + w * 0.50f, y + h * 0.72f, x + w * 0.50f, y + h * 0.16f);
            g.DrawLine(&pen, x + w * 0.28f, y + h * 0.36f, x + w * 0.50f, y + h * 0.14f);
            g.DrawLine(&pen, x + w * 0.72f, y + h * 0.36f, x + w * 0.50f, y + h * 0.14f);
            g.DrawLine(&pen, x + w * 0.16f, y + h * 0.60f, x + w * 0.16f, y + h * 0.84f);
            g.DrawLine(&pen, x + w * 0.16f, y + h * 0.84f, x + w * 0.84f, y + h * 0.84f);
            g.DrawLine(&pen, x + w * 0.84f, y + h * 0.84f, x + w * 0.84f, y + h * 0.60f);
            break;
        }
        case ICON_REFRESH: {
            g.DrawArc(&pen, x + w * 0.16f, y + h * 0.16f, w * 0.68f, h * 0.68f, 35.0f, 290.0f);
            g.DrawLine(&pen, x + w * 0.68f, y + h * 0.10f, x + w * 0.84f, y + h * 0.28f);
            g.DrawLine(&pen, x + w * 0.84f, y + h * 0.28f, x + w * 0.64f, y + h * 0.34f);
            break;
        }
        default: break;
    }
    g.SetSmoothingMode(old);
}

void Toolbar::DrawRange(Gdiplus::Graphics& g, const RECT& r, bool hover) {
    float s = m_scale;
    Gdiplus::RectF rr((float)r.left + 0.5f, (float)r.top + 0.5f, (float)(r.right - r.left) - 1.0f, (float)(r.bottom - r.top) - 1.0f);
    Gdiplus::Color fill = hover ? theme::C(241, 246, 253) : theme::C(248, 250, 252);
    Gdiplus::Color border = hover ? theme::C(191, 211, 255) : theme::Border();
    if (!ButtonEnabled(CMD_RANGE_SELECT)) { fill = theme::C(246, 248, 251); border = theme::Border(); }
    DrawRoundedRect(g, rr, 10.0f * s, fill, border, 1.0f);
    g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);
    Gdiplus::Font small(UiFontName(), 9.5f * s, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::Font title(UiFontName(), 12.5f * s, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::Font sub(UiFontName(), 9.5f * s, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    float left = rr.X + 13.0f * s;
    float rightPad = 28.0f * s;
    float avail = rr.Width - 13.0f * s - rightPad;
    DrawTextClipped(g, L"扫描范围", small, Gdiplus::RectF(left, rr.Y + 3.0f * s, 80.0f * s, 12.0f * s), theme::Muted(), false, false);
    Gdiplus::Color tcol = ButtonEnabled(CMD_RANGE_SELECT) ? theme::Text() : theme::Subtle();
    DrawTextClipped(g, m_state.rangeTitle.empty() ? L"未选择范围" : m_state.rangeTitle, title,
                    Gdiplus::RectF(left, rr.Y + 15.0f * s, avail, 17.0f * s), tcol, false, true);
    DrawTextClipped(g, m_state.rangeSub, sub, Gdiplus::RectF(left, rr.Y + 32.0f * s, avail, 13.0f * s), theme::Muted(), false, true);
    // 下拉箭头
    Gdiplus::Pen pen(ButtonEnabled(CMD_RANGE_SELECT) ? theme::Muted() : theme::Subtle(), 1.6f * s);
    pen.SetStartCap(Gdiplus::LineCapRound);
    pen.SetEndCap(Gdiplus::LineCapRound);
    float cx = rr.X + rr.Width - 17.0f * s, cy = rr.Y + rr.Height * 0.5f;
    g.DrawLine(&pen, cx - 5.0f * s, cy - 2.5f * s, cx, cy + 2.5f * s);
    g.DrawLine(&pen, cx + 5.0f * s, cy - 2.5f * s, cx, cy + 2.5f * s);
}

void Toolbar::DrawButton(Gdiplus::Graphics& g, const RECT& hi, int cmd, const std::wstring& label, int iconKind,
                         const std::wstring& style, bool enabled, bool hover, bool pressed) {
    // 按钮按 primary/soft/danger/普通四档上色，再叠 hover/pressed/disabled 状态。
    float s = m_scale;
    Gdiplus::RectF r((float)hi.left + 0.5f, (float)hi.top + 0.5f, (float)(hi.right - hi.left) - 1.0f, (float)(hi.bottom - hi.top) - 1.0f);
    Gdiplus::Color fill = theme::Card(), border = theme::BorderStrong(), text = theme::Text();
    float radius = 9.0f * s;
    if (style == L"primary") {
        fill = enabled ? theme::Accent() : theme::C(224, 232, 252);
        border = fill;
        text = enabled ? theme::C(255, 255, 255) : theme::C(155, 170, 205);
        if (enabled && pressed) fill = theme::C(30, 64, 175);
        else if (enabled && hover) fill = theme::AccentDark();
    } else if (style == L"soft") {
        fill = theme::AccentSoft();
        border = theme::C(191, 211, 255);
        text = theme::Accent();
        if (enabled && pressed) fill = theme::C(219, 232, 255);
        else if (enabled && hover) fill = theme::C(224, 236, 255);
    } else if (style == L"danger") {
        fill = theme::Card(); border = enabled ? theme::C(252, 165, 165) : theme::Border(); text = enabled ? theme::Danger() : theme::Subtle();
        if (!enabled) { fill = theme::C(249, 250, 252); }
        else if (pressed) fill = theme::C(254, 226, 226);
        else if (hover) { fill = theme::C(254, 242, 242); border = theme::Danger(); }
    } else {
        fill = theme::Card(); border = enabled ? theme::BorderStrong() : theme::Border(); text = enabled ? theme::Text() : theme::Subtle();
        if (!enabled) fill = theme::C(249, 250, 252);
        else if (pressed) fill = theme::AccentSoft();
        else if (hover) { fill = theme::C(245, 248, 253); border = theme::C(191, 211, 255); }
    }
    DrawRoundedRect(g, r, radius, fill, border, 1.0f);
    Gdiplus::Font font(UiFontName(), 12.0f * s, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    float iconSize = 15.0f * s;
    float labelW = label.empty() ? 0.0f : MeasureTextWidth(g, label, font);
    float contentW = iconSize + (label.empty() ? 0.0f : 6.0f * s + labelW);
    float startX = r.X + (r.Width - contentW) * 0.5f;
    float cy = r.Y + r.Height * 0.5f;
    Gdiplus::RectF ir(startX, cy - iconSize * 0.5f, iconSize, iconSize);
    DrawIcon(g, iconKind, ir, text, 1.7f * s);
    if (!label.empty()) {
        Gdiplus::RectF tr(startX + iconSize + 6.0f * s, r.Y + (r.Height - 17.0f * s) * 0.5f, labelW + 4.0f * s, 17.0f * s);
        Gdiplus::StringFormat fmt;
        fmt.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
        fmt.SetAlignment(Gdiplus::StringAlignmentNear);
        fmt.SetLineAlignment(Gdiplus::StringAlignmentCenter);
        Gdiplus::SolidBrush tb(text);
        g.DrawString(label.c_str(), (INT)label.size(), &font, tr, &fmt, &tb);
    }
    if (cmd == CMD_FILTER_DIALOG && m_state.filterActive) {
        Gdiplus::SolidBrush dot(theme::Accent());
        g.FillEllipse(&dot, r.X + r.Width - 9.0f * s, r.Y + 6.0f * s, 4.5f * s, 4.5f * s);
    }
    if (cmd == CMD_CANCEL_SCAN && enabled) {
        // 取消按钮暂不加额外标记。
    }
}

void Toolbar::Paint(HDC hdc, int width, int height) {
    Gdiplus::Graphics g(hdc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);
    Gdiplus::SolidBrush bg(theme::Card());
    g.FillRectangle(&bg, 0, 0, width, height);
    Gdiplus::Pen line(theme::Border(), 1.0f);
    g.DrawLine(&line, 0.0f, (float)height - 0.5f, (float)width, (float)height - 0.5f);

    std::vector<ButtonDef> defs;
    {
        ButtonDef b; b.cmd = CMD_SCAN; b.label = L"扫描"; b.icon = ICON_PLAY; b.style = L"primary"; b.widthDip = 78.0f; defs.push_back(b);
        b.cmd = CMD_PAUSE_TOGGLE; b.label = m_state.paused ? L"继续" : L"暂停"; b.icon = m_state.paused ? ICON_PLAY : ICON_PAUSE; b.style = m_state.paused ? L"soft" : L"secondary"; b.widthDip = 78.0f; defs.push_back(b);
        b.cmd = CMD_CANCEL_SCAN; b.label = L"取消"; b.icon = ICON_STOP; b.style = L"danger"; b.widthDip = 74.0f; defs.push_back(b);
        b.cmd = CMD_ADD_FOLDER; b.label = L"添加文件夹"; b.icon = ICON_PLUS; b.style = L"secondary"; b.widthDip = 106.0f; defs.push_back(b);
        b.cmd = CMD_FILTER_DIALOG; b.label = L"过滤"; b.icon = ICON_FUNNEL; b.style = m_state.filterActive ? L"soft" : L"secondary"; b.widthDip = 76.0f; defs.push_back(b);
        b.cmd = CMD_EXPORT_MENU; b.label = L"导出"; b.icon = ICON_EXPORT; b.style = L"secondary"; b.widthDip = 76.0f; defs.push_back(b);
        b.cmd = CMD_REFRESH; b.label = L"刷新"; b.icon = ICON_REFRESH; b.style = L"secondary"; b.widthDip = 76.0f; defs.push_back(b);
    }
    // Layout 里 compact 模式改过按钮宽度，这里按命中区宽度判断是否藏掉文案。
    for (size_t i = 0; i < defs.size(); ++i) {
        RECT r = GetButtonRect(defs[i].cmd);
        int bw = r.right - r.left;
        if (bw > 0 && bw < (LONG)(defs[i].widthDip * m_scale * 0.75f)) defs[i].label.clear();
    }
    for (size_t i = 0; i < m_hits.size(); ++i) {
        const Hit& h = m_hits[i];
        if (h.cmd == CMD_RANGE_SELECT) {
            DrawRange(g, h.rect, m_hoverCmd == h.cmd);
            continue;
        }
        const ButtonDef* def = NULL;
        for (size_t k = 0; k < defs.size(); ++k) if (defs[k].cmd == h.cmd) { def = &defs[k]; break; }
        if (!def) continue;
        DrawButton(g, h.rect, def->cmd, def->label, def->icon, def->style, h.enabled,
                   m_hoverCmd == h.cmd, m_pressedCmd == h.cmd);
    }
}

} // namespace sr
