#pragma once
#include "treemap.h"
#include "theme.h"
#include <string>

namespace sr {

struct RenderTextInfo {
    std::wstring title;
    std::wstring subtitle;
    std::wstring tooltip;
    RenderTextInfo() {}
};

// Build name/size strings for a scene item, usable by the screen renderer and tooltip.
std::wstring SceneItemName(const TreemapScene& scene, const ViewTree& view, const ScanResult& scan, const TreemapItem& item);
std::wstring SceneItemSizeText(const TreemapScene& scene, const ViewTree& view, const ScanResult& scan, const TreemapItem& item, bool useLogical);
const Node* SceneItemNode(const TreemapScene& scene, const ViewTree& view, const ScanResult& scan, const TreemapItem& item);

// 绘制整张场景（不含悬浮高亮）；悬浮框由 DrawHoverHighlight 单独叠画。
void RenderTreemap(Gdiplus::Graphics& g, const TreemapScene& scene, const ViewTree& view,
                   const ScanResult& scan, bool useLogical, float scale);
void DrawHoverHighlight(Gdiplus::Graphics& g, const TreemapScene& scene, int sceneIndex, float scale);
bool ExportTreemapPng(const TreemapScene& scene, const ViewTree& view, const ScanResult& scan,
                      bool useLogical, float scale, const std::wstring& path, std::wstring* errorOut);

// Shared GDI+ helpers for custom UI drawing.
const wchar_t* UiFontName();
void DrawRoundedRect(Gdiplus::Graphics& g, const Gdiplus::RectF& r, float radius, const Gdiplus::Color& fill,
                     const Gdiplus::Color& border, float borderWidth = 1.0f);
void DrawCard(Gdiplus::Graphics& g, const Gdiplus::RectF& r, float radius);
void DrawTextClipped(Gdiplus::Graphics& g, const std::wstring& text, const Gdiplus::Font& font,
                     const Gdiplus::RectF& rect, const Gdiplus::Color& color, bool wrap = false, bool ellipsis = true);
float MeasureTextWidth(Gdiplus::Graphics& g, const std::wstring& text, const Gdiplus::Font& font);
std::wstring EllipsizeText(Gdiplus::Graphics& g, const std::wstring& text, const Gdiplus::Font& font, float maxWidth);

} // namespace sr
