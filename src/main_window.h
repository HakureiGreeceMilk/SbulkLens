// 主窗口类声明。窗口逻辑在 main_window.cpp，布局与自绘面板在 main_window_ui.cpp。
#pragma once
#include "util.h"
#include "model.h"
#include "scanner.h"
#include "filter.h"
#include "treemap.h"
#include "toolbar.h"
#include "treemap_window.h"
#include "render.h"
#include "filter_dialog.h"
#include "commands.h"
#include <commctrl.h>
#include <memory>
#include <vector>
#include <string>
#include <chrono>

namespace sr {

const UINT WM_APP_QUERY_STATE = WM_APP + 1;
const UINT WM_APP_AUTOSCAN = WM_APP + 2;

// UI 侧扫描阶段：取消请求发出后先进入 CANCELLING，等扫描线程真正结束才到 CANCELLED。
enum UiPhase {
    PHASE_IDLE = 0,
    PHASE_SCANNING = 1,
    PHASE_PAUSED = 2,
    PHASE_CANCELLING = 3,
    PHASE_COMPLETED = 4,
    PHASE_CANCELLED = 5,
    PHASE_FAILED = 6
};

enum RangeKind {
    RANGE_DRIVE = 0,
    RANGE_ALL = 1,
    RANGE_CUSTOM = 2
};

struct CrumbHit {
    RECT rect;
    int viewIndex;
    bool enabled;
    std::wstring label;
    CrumbHit() : viewIndex(-1), enabled(false) { rect.left = rect.top = rect.right = rect.bottom = 0; }
};

struct TopHit {
    RECT rect;
    int viewIndex;
    bool live;
    TopHit() : viewIndex(-1), live(false) { rect.left = rect.top = rect.right = rect.bottom = 0; }
};

struct MainHover {
    int kind; // 0 none, 1 back, 2 up, 3 crumb, 4 top list
    int index;
    MainHover() : kind(0), index(-1) {}
};

class MainWindow : public TreemapHost {
public:
    MainWindow(HINSTANCE instance);
    ~MainWindow();

    bool Create(int nCmdShow);
    HWND hwnd() const { return m_hwnd; }
    void AutoScanFolder(const std::wstring& path);

    // TreemapHost
    virtual const ViewTree* TmView() const { return m_view.nodes.empty() ? NULL : &m_view; }
    virtual const ScanResult* TmScan() const { return m_scan.get(); }
    virtual bool TmUseLogical() const { return m_useLogical; }
    virtual int TmZoomRoot() const { return m_zoomRoot; }
    virtual bool TmScanning() const { return m_phase == PHASE_SCANNING || m_phase == PHASE_PAUSED || m_phase == PHASE_CANCELLING; }
    virtual ScanProgress TmProgress() const { return m_progress; }
    virtual std::wstring TmScanTitle() const;
    virtual float TmScale() const { return m_scale; }
    virtual int TmMaxChildren() const { return m_displayMaxChildren; }
    virtual void TmOnHover(int sceneIndex);
    virtual void TmOnSelect(int sceneIndex);
    virtual void TmOnDrill(int sceneIndex);
    virtual void TmOnContext(int sceneIndex, POINT screenPt);

private:
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT HandleMessage(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    // lifecycle / layout
    void OnCreate();
    void OnDestroy();
    void OnSize(int w, int h);
    void OnGetMinMaxInfo(MINMAXINFO* mmi);
    void LayoutChildren();
    void UpdateChrome();
    void UpdateTitle();
    void UpdateMenuState();
    void BuildMenu();
    int TranslateMenuCommand(int id) const;
    int Px(float dip) const;
    static Gdiplus::RectF ToRectF(const RECT& r);
    static RECT InsetRect(const RECT& r, int d);

    // scanning
    void StartScan(bool useLastSource);
    void PollScan();
    void FinishCancelled();
    void TogglePause();
    void CancelScan();
    std::wstring PhaseScanTitle() const;
    bool IsBusy() const { return m_phase == PHASE_SCANNING || m_phase == PHASE_PAUSED || m_phase == PHASE_CANCELLING; }
    bool HasResult() const { return m_phase == PHASE_COMPLETED && m_scan.get() != NULL; }

    // ranges
    void RefreshDrives();
    void InitDefaultRange();
    const DriveInfo* FindDrive(const std::wstring& root) const;
    void UpdateRangeLabels(std::wstring& title, std::wstring& sub, bool& hasRange) const;
    bool BuildRootsForSelection(std::vector<RootSpec>& roots, std::wstring& virtualName, bool& forceVirtual, std::wstring& desc) const;
    void ShowRangeMenu();
    void ShowExportMenu();
    void SelectDriveByIndex(size_t idx);
    void SelectAllDisks();
    void SelectSystemDrive();
    void SelectCustomRoots();
    void AddFolderRoot();
    void AddCustomRoot(const std::wstring& path, bool startScanAfter);
    void ClearCustomRoots();
    bool PickFolderPath(std::wstring& out, const std::wstring& title);
    bool PickSavePath(const std::wstring& title, const std::wstring& filterLabel, const std::wstring& defExt,
                      const std::wstring& defaultName, std::wstring& out);
    bool PickOpenPath(const std::wstring& title, const std::wstring& filterLabel, const std::wstring& defExt, std::wstring& out);

    // view / zoom / tree
    void ApplyFilterChange(bool preserveZoom);
    void ClearViewFilter();
    void ToggleMetric();
    int CurrentZoomSource() const;
    void RebuildViewAndUi(int preferredZoomSource, bool locateBySource, bool resetBackStack);
    void ResetToRootAndRebuild();
    void SetZoom(int viewIdx, bool pushHistory);
    void DoBack();
    void DoUp();
    void RecomputeTopItems();
    void RebuildTreeView();
    void EnsureTreeChildren(int viewIdx);
    void SyncTreeToZoom();
    int GetTopVisibleCount() const;
    void ActivateTopItem(int viewIndex);
    bool LocateSourceInApp(int sourceIndex, bool zoomIntoDirectory, const std::wstring& notice);

    // commands
    void OnCommand(int id);
    void ShowFilterSettings();
    void DoExportView(bool json);
    void DoExportFull(bool json);
    void DoExportPng();
    void DoSnapshotSave();
    void DoSnapshotLoad();
    void OpenLogsFolder();
    void ShowHelp();
    void ShowAbout();
    const Node* ContextNode() const;

    // context menu / file ops
    void HandleContextCommand(int cmd);
    void CopyToClipboard(const std::wstring& text);
    bool RecycleSourceNode(int sourceIndex);
    void AfterSourceRemoved(int removedSource, int preferredZoomSource);

    // exports / dialogs
    void ShowInfo(const std::wstring& text, const std::wstring& title = L"SbulkLens", UINT flags = MB_OK | MB_ICONINFORMATION);
    bool ShowConfirm(const std::wstring& text, const std::wstring& title);

    // painting
    void PaintMain(HDC hdc, int w, int h);
    void PaintNav(Gdiplus::Graphics& g);
    void PaintTreeArea(Gdiplus::Graphics& g);
    void PaintTopList(Gdiplus::Graphics& g);
    void PaintSummary(Gdiplus::Graphics& g);
    void PaintDetails(Gdiplus::Graphics& g);
    void PaintLegend(Gdiplus::Graphics& g);
    void PaintStatus(Gdiplus::Graphics& g, int w, int h);
    void BuildCrumbHits(Gdiplus::Graphics& g, int availableX, int availableW, int centerY);
    void OnMainMouseMove(int x, int y);
    void OnMainMouseLeave();
    void OnMainLButtonDown(int x, int y);
    void UpdateMainHover(int kind, int index);
    const TreemapItem* DetailsItem() const;
    std::wstring CurrentPathDisplay() const;

    HINSTANCE m_instance;
    HWND m_hwnd;
    HWND m_tree;
    HDC m_screenDC;
    float m_scale;
    HFONT m_fontTree;
    UINT m_dpi;
    std::unique_ptr<TreemapWindow> m_treemap;
    Toolbar m_toolbar;

    // data
    std::unique_ptr<Scanner> m_scanner;
    std::unique_ptr<ScanResult> m_scan;
    ViewTree m_view;
    UiPhase m_phase;
    FilterOptions m_filter;
    bool m_useLogical;
    int m_threadCount;
    u64 m_maxNodes;             // 0 = unlimited
    int m_displayMaxChildren;   // 0 = no display aggregation
    std::vector<std::wstring> m_excludeDirs;
    ScanProgress m_progress;
    std::vector<TopFile> m_liveTop;
    std::vector<int> m_topItems;
    int m_zoomRoot;
    std::vector<int> m_backStack;
    // 场景项下标（可能指向合成项）；m_selectedView 是对应的 view 下标，-1 表示无。
    int m_hoverScene;
    int m_selectedScene;
    int m_selectedView;
    std::wstring m_snapshotLabel;
    std::wstring m_notice;
    // 上次扫描实际使用的根与描述，F5 刷新时复用；加载快照后也会回填。
    std::vector<RootSpec> m_sourceRoots;
    std::wstring m_sourceVirtualName;
    bool m_sourceForceVirtual;
    std::wstring m_sourceDesc;

    // ranges
    std::vector<DriveInfo> m_drives;
    RangeKind m_rangeKind;
    std::wstring m_selectedDrive;
    std::vector<RootSpec> m_customRoots;

    // tree view state
    // 树懒加载：m_treeMap 存 view 下标到 HTREEITEM 的映射，m_treeLoaded 标记已插入过子项。
    std::vector<HTREEITEM> m_treeMap;
    std::vector<unsigned char> m_treeLoaded;
    bool m_treeSyncing;
    bool m_treeHoverTracking;

    // layout
    RECT m_rcNav;
    RECT m_rcTreeCard;
    RECT m_rcTree;
    RECT m_rcTopCard;
    RECT m_rcTreemapCard;
    RECT m_rcSummary;
    RECT m_rcDetails;
    RECT m_rcLegend;
    RECT m_rcBackBtn;
    RECT m_rcUpBtn;
    int m_toolbarH;
    int m_statusH;
    int m_treeHeaderH;
    int m_topHeaderH;
    int m_topRows;
    std::vector<CrumbHit> m_crumbHits;
    std::vector<TopHit> m_topHits;
    MainHover m_mainHover;
    bool m_mainTracking;
    int m_clientW;
    int m_clientH;

    // menus
    HMENU m_menu;
    HICON m_iconBig;
    HICON m_iconSmall;
};

} // namespace sr
