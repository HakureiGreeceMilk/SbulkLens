#include "render.h"
#include <algorithm>
#include <cstdio>
#include <vector>
#include <memory>

namespace sr {

const wchar_t* UiFontName() {
    static std::wstring chosen;
    if (!chosen.empty()) return chosen.c_str();
    const wchar_t* candidates[] = { L"Microsoft YaHei UI", L"Microsoft YaHei", L"Segoe UI", L"SimSun", L"Tahoma", L"Arial" };
    for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); ++i) {
        Gdiplus::FontFamily ff(candidates[i]);
        if (ff.GetLastStatus() == Gdiplus::Ok) { chosen = candidates[i]; return chosen.c_str(); }
    }
    chosen = L"Segoe UI";
    return chosen.c_str();
}

static std::wstring Utf8PathText(const std::wstring& w) { return w; }

namespace {

Gdiplus::GraphicsPath* MakeRoundPath(const Gdiplus::RectF& r, float radius) {
    // 返回堆上的路径，调用方 delete；圆角直径超过短边时压到短边。
    Gdiplus::GraphicsPath* path = new Gdiplus::GraphicsPath();
    if (radius <= 0.01f || r.Width <= 0 || r.Height <= 0) {
        path->AddRectangle(r);
        return path;
    }
    float d = radius * 2.0f;
    if (d > r.Width) d = r.Width;
    if (d > r.Height) d = r.Height;
    float rad = d * 0.5f;
    path->AddArc(r.X, r.Y, d, d, 180.0f, 90.0f);
    path->AddArc(r.X + r.Width - d, r.Y, d, d, 270.0f, 90.0f);
    path->AddArc(r.X + r.Width - d, r.Y + r.Height - d, d, d, 0.0f, 90.0f);
    path->AddArc(r.X, r.Y + r.Height - d, d, d, 90.0f, 90.0f);
    path->CloseFigure();
    return path;
}

std::wstring BuildItemName(const TreemapScene& scene, const ViewTree& view, const ScanResult& scan, const TreemapItem& item) {
    if (item.synthetic) {
        return std::wstring(L"其他 ") + FormatCount(item.syntheticCount) + L" 项";
    }
    (void)scene;
    return ViewNodeName(view, scan, item.viewIndex);
}

} // namespace

std::wstring SceneItemName(const TreemapScene& scene, const ViewTree& view, const ScanResult& scan, const TreemapItem& item) {
    return BuildItemName(scene, view, scan, item);
}

std::wstring SceneItemSizeText(const TreemapScene& scene, const ViewTree& view, const ScanResult& scan, const TreemapItem& item, bool useLogical) {
    if (item.synthetic) return FormatBytes(useLogical ? item.syntheticLogical : item.syntheticAllocated);
    const ViewNode* vn = (item.viewIndex >= 0 && item.viewIndex < (int)view.nodes.size()) ? &view.nodes[(size_t)item.viewIndex] : NULL;
    if (!vn) return L"";
    return FormatBytes(ViewNodeSize(*vn, useLogical));
}

const Node* SceneItemNode(const TreemapScene& scene, const ViewTree& view, const ScanResult& scan, const TreemapItem& item) {
    (void)scene;
    if (item.synthetic || item.viewIndex < 0) return NULL;
    return ViewSourceNode(view, scan, item.viewIndex);
}

namespace {

void FillBackground(Gdiplus::Graphics& g, const TreemapScene& scene) {
    Gdiplus::SolidBrush bg(theme::TreemapBg());
    g.FillRectangle(&bg, scene.bounds.x, scene.bounds.y, scene.bounds.w, scene.bounds.h);
}

void DrawTileFill(Gdiplus::Graphics& g, const RectF& rr, const Gdiplus::Color& base, float scale) {
    // 基色传 Color 不传画刷（SolidBrush 不可拷贝，取色得走 GetColor）；够大的块才上路径渐变，小块纯色加高光/暗边。
    Gdiplus::RectF r(rr.x, rr.y, rr.w, rr.h);
    float area = rr.w * rr.h;
    float threshold = 700.0f * scale * scale;
    if (area >= threshold && rr.w >= 18.0f * scale && rr.h >= 14.0f * scale) {
        Gdiplus::GraphicsPath path;
        path.AddRectangle(r);
        Gdiplus::PathGradientBrush pgb(&path);
        if (pgb.GetLastStatus() == Gdiplus::Ok) {
            pgb.SetCenterPoint(Gdiplus::PointF(r.X + r.Width * 0.45f, r.Y + r.Height * 0.38f));
            pgb.SetCenterColor(theme::Lighten(base, 0.34f));
            Gdiplus::Color surround = theme::Darken(base, 0.17f);
            int count = 1;
            pgb.SetSurroundColors(&surround, &count);
            Gdiplus::Status st = g.FillPath(&pgb, &path);
            if (st == Gdiplus::Ok) {
                // subtle bevel
                Gdiplus::Pen pen(theme::Darken(base, 0.38f), 1.0f);
                g.DrawRectangle(&pen, r);
                return;
            }
        }
    }
    Gdiplus::SolidBrush br(base);
    g.FillRectangle(&br, r);
    if (rr.w > 3.0f && rr.h > 3.0f) {
        Gdiplus::Pen hi(theme::C(255, 255, 255, 52), 1.0f);
        g.DrawLine(&hi, r.X + 0.5f, r.Y + 0.5f, r.X + r.Width - 0.5f, r.Y + 0.5f);
        g.DrawLine(&hi, r.X + 0.5f, r.Y + 0.5f, r.X + 0.5f, r.Y + r.Height - 0.5f);
        Gdiplus::Pen lo(theme::Darken(base, 0.45f), 1.0f);
        g.DrawRectangle(&lo, r);
    }
}

void DrawShadowedString(Gdiplus::Graphics& g, const std::wstring& text, const Gdiplus::Font& font,
                        const Gdiplus::RectF& rect, const Gdiplus::Color& color, bool wrap, bool ellipsis, bool shadow) {
    // 老 GDI+ 头里 StringFormat 的拷贝构造是私有的，格式只能就地配，没法复用现成的对象。
    Gdiplus::StringFormat fmt;
    fmt.SetFormatFlags((wrap ? 0 : Gdiplus::StringFormatFlagsNoWrap) | Gdiplus::StringFormatFlagsLineLimit);
    fmt.SetTrimming(ellipsis ? (wrap ? Gdiplus::StringTrimmingEllipsisWord : Gdiplus::StringTrimmingEllipsisCharacter) : Gdiplus::StringTrimmingNone);
    fmt.SetAlignment(Gdiplus::StringAlignmentNear);
    fmt.SetLineAlignment(Gdiplus::StringAlignmentNear);
    if (shadow) {
        Gdiplus::SolidBrush sh(Gdiplus::Color(105, 0, 0, 0));
        Gdiplus::RectF sr(rect.X + 1.0f, rect.Y + 1.0f, rect.Width, rect.Height);
        g.DrawString(text.c_str(), (INT)text.size(), &font, sr, &fmt, &sh);
    }
    Gdiplus::SolidBrush br(color);
    g.DrawString(text.c_str(), (INT)text.size(), &font, rect, &fmt, &br);
}

void DrawLeafLabel(Gdiplus::Graphics& g, const TreemapScene& scene, const ViewTree& view, const ScanResult& scan,
                   const TreemapItem& item, bool useLogical, float scale) {
    if (item.expanded) return;
    // 块太小就不画字；高度或宽度不够时只显示名称，不显示大小。
    const float minW = 34.0f * scale;
    const float minH = 15.0f * scale;
    if (item.rect.w < minW || item.rect.h < minH) return;
    float inset = 5.0f * scale;
    if (item.rect.w < inset * 2 + 8 * scale || item.rect.h < inset * 2 + 8 * scale) return;
    std::wstring name = BuildItemName(scene, view, scan, item);
    if (name.empty()) return;
    std::wstring sizeText = SceneItemSizeText(scene, view, scan, item, useLogical);
    Gdiplus::Font nameFont(UiFontName(), 12.0f * scale, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::Font sizeFont(UiFontName(), 10.5f * scale, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::RectF area(item.rect.x + inset, item.rect.y + inset, item.rect.w - inset * 2, item.rect.h - inset * 2);
    float lineH = 16.5f * scale;
    float sizeH = 14.5f * scale;
    bool showSize = area.Height >= lineH + sizeH + 1.0f * scale && area.Width >= 42.0f * scale;
    if (showSize) {
        Gdiplus::RectF nr(area.X, area.Y, area.Width, lineH);
        Gdiplus::RectF sr(area.X, area.Y + lineH, area.Width, sizeH);
        DrawShadowedString(g, name, nameFont, nr, Gdiplus::Color(245, 255, 255, 255), false, true, true);
        DrawShadowedString(g, sizeText, sizeFont, sr, Gdiplus::Color(220, 255, 255, 255), false, true, true);
    } else {
        Gdiplus::RectF nr(area.X, area.Y, area.Width, area.Height);
        DrawShadowedString(g, name, nameFont, nr, Gdiplus::Color(245, 255, 255, 255), false, true, true);
    }
}

void DrawHeaderLabel(Gdiplus::Graphics& g, const TreemapScene& scene, const ViewTree& view, const ScanResult& scan,
                     const TreemapItem& item, bool useLogical, float scale) {
    float headerH = item.content.y - item.rect.y;
    if (headerH < 12.0f * scale || item.rect.w < 36.0f * scale) return;
    std::wstring name = BuildItemName(scene, view, scan, item);
    if (name.empty()) return;
    std::wstring sizeText = SceneItemSizeText(scene, view, scan, item, useLogical);
    Gdiplus::Font font(UiFontName(), 12.0f * scale, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::Font small(UiFontName(), 10.5f * scale, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    float inset = 7.0f * scale;
    float available = item.rect.w - inset * 2;
    if (available < 10.0f * scale) return;
    Gdiplus::RectF area(item.rect.x + inset, item.rect.y + 2.0f * scale, available, headerH - 3.0f * scale);
    Gdiplus::RectF mb;
    Gdiplus::StringFormat measureFmt;
    measureFmt.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
    g.MeasureString(sizeText.c_str(), (INT)sizeText.size(), &small, Gdiplus::PointF(0, 0), &measureFmt, &mb);
    wchar_t sep[] = L"  ·  ";
    float nameW = MeasureTextWidth(g, name, font);
    float totalW = nameW + MeasureTextWidth(g, sep, small) + mb.Width;
    if (totalW <= available) {
        // draw name, separator, size with manual positions
        Gdiplus::StringFormat fmt;
        fmt.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
        fmt.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
        Gdiplus::RectF nr(area.X, area.Y, nameW + 2.0f, area.Height);
        DrawShadowedString(g, name, font, nr, Gdiplus::Color(250, 255, 255, 255), false, false, true);
        // measure actual name width for positioning
        float nw = MeasureTextWidth(g, name, font);
        Gdiplus::RectF s1(area.X + nw, area.Y + 1.0f * scale, MeasureTextWidth(g, sep, small) + 1.0f, area.Height);
        DrawShadowedString(g, sep, small, s1, Gdiplus::Color(180, 255, 255, 255), false, false, false);
        Gdiplus::RectF s2(area.X + nw + MeasureTextWidth(g, sep, small), area.Y + 1.5f * scale, mb.Width + 2.0f, area.Height);
        DrawShadowedString(g, sizeText, small, s2, Gdiplus::Color(225, 255, 255, 255), false, false, true);
    } else {
        DrawShadowedString(g, name, font, area, Gdiplus::Color(250, 255, 255, 255), false, true, true);
    }
}

void DrawSyntheticHatch(Gdiplus::Graphics& g, const RectF& r, float scale) {
    // 聚合块叠一层白色斜纹，提示这不是单个真实项目。
    if (r.w < 30.0f * scale || r.h < 24.0f * scale) return;
    Gdiplus::Pen pen(Gdiplus::Color(35, 255, 255, 255), 1.0f);
    float step = 11.0f * scale;
    g.SetClip(Gdiplus::RectF(r.x + 1, r.y + 1, r.w - 2, r.h - 2));
    for (float x = r.x - r.h; x < r.x + r.w; x += step) {
        g.DrawLine(&pen, x, r.y + r.h, x + r.h, r.y);
    }
    g.ResetClip();
}

} // namespace

void RenderTreemap(Gdiplus::Graphics& g, const TreemapScene& scene, const ViewTree& view,
                   const ScanResult& scan, bool useLogical, float scale) {
    if (scale <= 0.1f) scale = 1.0f;
    Gdiplus::SmoothingMode oldSmooth = g.GetSmoothingMode();
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);

    FillBackground(g, scene);

    for (size_t i = 0; i < scene.items.size(); ++i) {
        const TreemapItem& item = scene.items[i];
        RectF rr = item.rect;
        // 亚像素块跳过不画，但仍留在场景里；命中测试不看这个阈值，悬停时照样能命中。
        if (rr.w < 0.3f || rr.h < 0.3f) continue;
        // 真实目录统一用 CAT_FOLDER；聚合项不按类别，固定 CAT_OTHER。
        Gdiplus::Color base = item.isDirectory ? theme::CategoryColor(CAT_FOLDER) : theme::CategoryColor(item.category);
        if (item.synthetic) base = theme::CategoryColor(CAT_OTHER);

        if (item.expanded) {
            // Group background/border + header; children are painted after this group.
            Gdiplus::Color group = theme::Darken(base, 0.20f);
            Gdiplus::SolidBrush gb(group);
            g.FillRectangle(&gb, rr.x, rr.y, rr.w, rr.h);
            float headerH = item.content.y - rr.y;
            if (headerH > 0.5f) {
                Gdiplus::RectF hr(rr.x, rr.y, rr.w, headerH);
                Gdiplus::LinearGradientBrush lgb(hr, theme::Lighten(base, 0.06f), base, Gdiplus::LinearGradientModeHorizontal);
                g.FillRectangle(&lgb, hr);
                Gdiplus::Pen hp(Gdiplus::Color(70, 255, 255, 255), 1.0f);
                g.DrawLine(&hp, rr.x, rr.y + 0.5f, rr.x + rr.w, rr.y + 0.5f);
            }
            Gdiplus::Pen border(theme::Darken(base, 0.45f), 1.0f);
            g.DrawRectangle(&border, rr.x + 0.5f, rr.y + 0.5f, rr.w - 1.0f, rr.h - 1.0f);
            DrawHeaderLabel(g, scene, view, scan, item, useLogical, scale);
        } else {
            DrawTileFill(g, rr, base, scale);
            if (item.synthetic) DrawSyntheticHatch(g, rr, scale);
            DrawLeafLabel(g, scene, view, scan, item, useLogical, scale);
        }
    }

    g.SetSmoothingMode(oldSmooth);
}

void DrawHoverHighlight(Gdiplus::Graphics& g, const TreemapScene& scene, int sceneIndex, float scale) {
    if (sceneIndex < 0 || sceneIndex >= (int)scene.items.size()) return;
    const TreemapItem& it = scene.items[(size_t)sceneIndex];
    RectF r = it.rect;
    if (r.w < 1 || r.h < 1) return;
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    float inset = 1.5f + 0.5f * scale;
    Gdiplus::Pen outer(Gdiplus::Color(180, 15, 23, 42), 3.0f * scale);
    Gdiplus::Pen inner(Gdiplus::Color(255, 255, 255, 255), 1.6f * scale);
    Gdiplus::RectF ro(r.x + inset, r.y + inset, r.w - inset * 2, r.h - inset * 2);
    if (ro.Width <= 2 || ro.Height <= 2) return;
    g.DrawRectangle(&outer, ro);
    g.DrawRectangle(&inner, ro);
}

bool ExportTreemapPng(const TreemapScene& scene, const ViewTree& view, const ScanResult& scan,
                      bool useLogical, float scale, const std::wstring& path, std::wstring* errorOut) {
    int w = (int)(scene.bounds.w + 0.5f);
    int h = (int)(scene.bounds.h + 0.5f);
    if (w < 8 || h < 8) {
        if (errorOut) *errorOut = L"Treemap 画面为空，无法导出 PNG";
        return false;
    }
    Gdiplus::Bitmap bmp(w, h, PixelFormat32bppARGB);
    if (bmp.GetLastStatus() != Gdiplus::Ok) {
        if (errorOut) *errorOut = L"创建导出位图失败";
        return false;
    }
    // Graphics 放在块里先析构，Save 前确保绘制已刷进位图。
    {
        Gdiplus::Graphics g(&bmp);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.Clear(theme::TreemapBg());
        RenderTreemap(g, scene, view, scan, useLogical, scale);
    }
    CLSID pngClsid;
    ZeroMemory(&pngClsid, sizeof(pngClsid));
    UINT num = 0, size = 0;
    Gdiplus::GetImageEncodersSize(&num, &size);
    bool found = false;
    if (size > 0) {
        std::vector<BYTE> buf(size);
        Gdiplus::ImageCodecInfo* info = (Gdiplus::ImageCodecInfo*)&buf[0];
        if (Gdiplus::GetImageEncoders(num, size, info) == Gdiplus::Ok) {
            for (UINT i = 0; i < num; ++i) {
                if (info[i].MimeType && wcscmp(info[i].MimeType, L"image/png") == 0) {
                    pngClsid = info[i].Clsid;
                    found = true;
                    break;
                }
            }
        }
    }
    if (!found) {
        if (errorOut) *errorOut = L"找不到 PNG 编码器";
        return false;
    }
    Gdiplus::Status st = bmp.Save(path.c_str(), &pngClsid, NULL);
    if (st != Gdiplus::Ok) {
        if (errorOut) {
            *errorOut = L"PNG 保存失败 (GDI+ 状态 " + IntStr((int)st) + L")";
        }
        return false;
    }
    return true;
}

// ------------------------- shared UI helpers -------------------------

void DrawRoundedRect(Gdiplus::Graphics& g, const Gdiplus::RectF& r, float radius, const Gdiplus::Color& fill,
                     const Gdiplus::Color& border, float borderWidth) {
    if (r.Width <= 0 || r.Height <= 0) return;
    Gdiplus::GraphicsPath* path = MakeRoundPath(r, radius);
    if (fill.GetA() > 0) {
        Gdiplus::SolidBrush br(fill);
        g.FillPath(&br, path);
    }
    if (border.GetA() > 0) {
        Gdiplus::Pen pen(border, borderWidth);
        g.DrawPath(&pen, path);
    }
    delete path;
}

void DrawCard(Gdiplus::Graphics& g, const Gdiplus::RectF& r, float radius) {
    Gdiplus::RectF shadow(r.X, r.Y + 2.0f, r.Width, r.Height);
    DrawRoundedRect(g, shadow, radius, Gdiplus::Color(18, 15, 23, 42), Gdiplus::Color(0, 0, 0, 0));
    DrawRoundedRect(g, r, radius, theme::Card(), theme::Border(), 1.0f);
}

void DrawTextClipped(Gdiplus::Graphics& g, const std::wstring& text, const Gdiplus::Font& font,
                     const Gdiplus::RectF& rect, const Gdiplus::Color& color, bool wrap, bool ellipsis) {
    if (text.empty() || rect.Width <= 0 || rect.Height <= 0) return;
    Gdiplus::StringFormat fmt;
    fmt.SetFormatFlags((wrap ? 0 : Gdiplus::StringFormatFlagsNoWrap) | Gdiplus::StringFormatFlagsLineLimit);
    fmt.SetTrimming(ellipsis ? (wrap ? Gdiplus::StringTrimmingEllipsisWord : Gdiplus::StringTrimmingEllipsisCharacter) : Gdiplus::StringTrimmingNone);
    fmt.SetAlignment(Gdiplus::StringAlignmentNear);
    fmt.SetLineAlignment(Gdiplus::StringAlignmentNear);
    Gdiplus::SolidBrush br(color);
    g.DrawString(text.c_str(), (INT)text.size(), &font, rect, &fmt, &br);
}

float MeasureTextWidth(Gdiplus::Graphics& g, const std::wstring& text, const Gdiplus::Font& font) {
    if (text.empty()) return 0.0f;
    Gdiplus::StringFormat fmt;
    fmt.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
    Gdiplus::RectF bounds;
    g.MeasureString(text.c_str(), (INT)text.size(), &font, Gdiplus::PointF(0, 0), &fmt, &bounds);
    return bounds.Width;
}

std::wstring EllipsizeText(Gdiplus::Graphics& g, const std::wstring& text, const Gdiplus::Font& font, float maxWidth) {
    if (text.empty() || maxWidth <= 0) return std::wstring();
    if (MeasureTextWidth(g, text, font) <= maxWidth) return text;
    std::wstring ell = L"…";
    float ellW = MeasureTextWidth(g, ell, font);
    if (ellW >= maxWidth) return ell;
    size_t lo = 0, hi = text.size();
    while (lo < hi) {
        size_t mid = (lo + hi + 1) / 2;
        float w = MeasureTextWidth(g, text.substr(0, mid), font);
        if (w + ellW <= maxWidth) lo = mid; else hi = mid - 1;
    }
    return text.substr(0, lo) + ell;
}

} // namespace sr
