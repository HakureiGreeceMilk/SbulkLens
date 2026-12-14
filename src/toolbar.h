#pragma once
#include "util.h"
#include "theme.h"
#include <string>
#include <vector>

namespace sr {

// 主窗口状态快照；按钮可用性、暂停/过滤样式和范围标题都从这里取。
struct ToolbarState {
    float scale;
    bool hasRange;
    bool scanning;
    bool paused;
    bool cancelling;
    bool hasResult;
    bool filterActive;
    std::wstring rangeTitle;
    std::wstring rangeSub;
    ToolbarState()
        : scale(1.0f), hasRange(false), scanning(false), paused(false), cancelling(false),
          hasResult(false), filterActive(false) {}
};

class Toolbar {
public:
    Toolbar();
    ~Toolbar();
    HWND Create(HWND parent, HINSTANCE instance, float scale);
    HWND hwnd() const { return m_hwnd; }
    void Resize(int w, int h);
    void SetState(const ToolbarState& state);
    const ToolbarState& State() const { return m_state; }
    RECT GetButtonRect(int cmd) const; // 客户区坐标
    void Invalidate();

private:
    struct Hit {
        RECT rect;
        int cmd;
        bool enabled;
        Hit() : cmd(0), enabled(false) { rect.left = rect.top = rect.right = rect.bottom = 0; }
    };
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT HandleMessage(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    void Layout(int width, int height);
    void Paint(HDC hdc, int width, int height);
    bool ButtonEnabled(int cmd) const;
    int HitTest(int x, int y) const;
    void DrawRange(Gdiplus::Graphics& g, const RECT& r, bool hover);
    void DrawButton(Gdiplus::Graphics& g, const RECT& r, int cmd, const std::wstring& label, int iconKind, const std::wstring& style, bool enabled, bool hover, bool pressed);
    void DrawIcon(Gdiplus::Graphics& g, int iconKind, const Gdiplus::RectF& r, const Gdiplus::Color& color, float stroke);

    HWND m_hwnd;
    HINSTANCE m_instance;
    HWND m_parent;
    ToolbarState m_state;
    std::vector<Hit> m_hits;   // Layout 生成的命中区，绘制也按这个顺序走
    int m_width;
    int m_height;
    int m_hoverCmd;
    int m_pressedCmd;
    bool m_tracking;
    float m_scale;
    void* m_fontData;
};

} // namespace sr
