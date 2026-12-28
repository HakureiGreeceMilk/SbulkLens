#pragma once
#include "treemap.h"
#include "theme.h"
#include "scanner.h"
#include <string>
#include <vector>

namespace sr {

// 宿主接口：MainWindow 提供当前视图、扫描结果和显示配置，并接收悬停/选中/下钻/右键回调。
class TreemapHost {
public:
    virtual ~TreemapHost() {}
    virtual const ViewTree* TmView() const = 0;
    virtual const ScanResult* TmScan() const = 0;
    virtual bool TmUseLogical() const = 0;
    virtual int TmZoomRoot() const = 0;
    virtual bool TmScanning() const = 0;
    virtual ScanProgress TmProgress() const = 0;
    virtual std::wstring TmScanTitle() const = 0;
    virtual float TmScale() const = 0;
    virtual int TmMaxChildren() const = 0;
    virtual void TmOnHover(int sceneIndex) = 0;
    virtual void TmOnSelect(int sceneIndex) = 0;
    virtual void TmOnDrill(int sceneIndex) = 0;
    virtual void TmOnContext(int sceneIndex, POINT screenPt) = 0;
};

class TreemapWindow {
public:
    explicit TreemapWindow(TreemapHost* host);
    ~TreemapWindow();

    HWND Create(HWND parent, HINSTANCE instance, float scale);
    HWND hwnd() const { return m_hwnd; }
    void ReloadScene();
    void ClearScene();
    float Scale() const { return m_scale; }
    void SetScale(float scale);
    const TreemapScene& Scene() const { return m_scene; }
    int HoverIndex() const { return m_hover; }
    void HideTip();
    bool ExportCurrentPng(const std::wstring& path, std::wstring* errorOut);
    void Invalidate();

private:
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    static LRESULT CALLBACK TipWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT HandleMessage(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT HandleTipMessage(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    void OnSize(int w, int h);
    void RebuildCache();
    void DestroyCache();
    void Paint(HDC hdc, int w, int h);
    void DrawEmpty(Gdiplus::Graphics& g, int w, int h);
    void DrawScanning(Gdiplus::Graphics& g, int w, int h);
    void OnMouseMove(int x, int y);
    void OnMouseLeave();
    void OnLeftClick(int x, int y);
    void OnRightClick(int x, int y);
    void UpdateTip(int sceneIndex);
    void PlaceTip();
    void EnsureTipWindow();
    void UpdateCursor(int sceneIndex);
    void InvalidateHoverRegion(int oldIndex, int newIndex);

    TreemapHost* m_host;
    HWND m_hwnd;
    // 提示窗首次悬停时创建，内容缓存在下面几个字符串里；命中项不变时只移动窗口。
    HWND m_tip;
    HINSTANCE m_instance;
    float m_scale;
    TreemapScene m_scene;
    // 场景缓存：内存 DC、DIB 与选入前的旧位图；DestroyCache 先还原再释放，悬浮描边不写回缓存。
    HDC m_cacheDC;
    HBITMAP m_cacheBmp;
    HBITMAP m_cacheOld;
    int m_cacheW;
    int m_cacheH;
    int m_hover;
    int m_cursorKind;
    bool m_tracking;
    std::wstring m_tipTitle;
    std::wstring m_tipPath;
    std::wstring m_tipSize;
    std::wstring m_tipMeta;
    std::wstring m_tipHint;
    Gdiplus::Color m_tipAccent;
};

} // namespace sr
