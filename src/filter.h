#pragma once
#include "model.h"
#include <vector>
#include <string>

namespace sr {

struct FilterOptions {
    u64 minFileSize;
    std::vector<std::wstring> includeExt;
    std::vector<std::wstring> excludeExt;
    bool showHidden;
    bool showSystem;
    // 本地时间的 YYYYMMDD，0 表示不限。
    int fromYmd;
    int toYmd;

    FilterOptions()
        : minFileSize(0), showHidden(true), showSystem(true), fromYmd(0), toYmd(0) {}

    bool fileFiltersActive() const {
        return minFileSize > 0 || !includeExt.empty() || !excludeExt.empty() || fromYmd > 0 || toYmd > 0;
    }
    bool visibilityFilterActive() const { return !showHidden || !showSystem; }
    bool anyActive() const { return fileFiltersActive() || visibilityFilterActive(); }
    std::wstring Describe() const;
};

std::vector<std::wstring> NormalizeExtensionList(const std::wstring& text);
bool FilePassesFilter(const Node& n, const FilterOptions& f, bool useLogical);

struct ViewNode {
    int source;   // scan.nodes 下标
    int parent;
    int firstChild;
    int lastChild;
    int nextSibling;
    int childCount;
    u64 logicalSize;
    u64 allocatedSize;
    u64 fileCount;
    u64 dirCount;
    FileCategory category;
    DWORD attributes;
    FILETIME lastWrite;
    uint32_t flags;
    ViewNode()
        : source(-1), parent(-1), firstChild(-1), lastChild(-1), nextSibling(-1), childCount(0),
          logicalSize(0), allocatedSize(0), fileCount(0), dirCount(0), category(CAT_OTHER),
          attributes(0), flags(NF_NONE) {
        lastWrite.dwLowDateTime = 0;
        lastWrite.dwHighDateTime = 0;
    }
    bool isDirectory() const { return (flags & NF_DIRECTORY) != 0; }
    bool isVirtual() const { return (flags & NF_VIRTUAL_ROOT) != 0; }
    bool isAggregated() const { return (flags & NF_AGGREGATED) != 0; }
};

struct ViewTree {
    std::vector<ViewNode> nodes;
    std::vector<int> sourceToView;   // scan 下标 -> view 下标，未保留的为 -1
    ViewTree() {}
    int root() const { return nodes.empty() ? -1 : 0; }
};

void BuildViewTree(const ScanResult& scan, const FilterOptions& filter, bool useLogical, ViewTree& out);
const Node* ViewSourceNode(const ViewTree& view, const ScanResult& scan, int viewIndex);
std::wstring ViewNodeName(const ViewTree& view, const ScanResult& scan, int viewIndex);
inline u64 ViewNodeSize(const ViewNode& v, bool useLogical) { return useLogical ? v.logicalSize : v.allocatedSize; }
std::vector<int> TopViewItems(const ViewTree& view, const ScanResult& scan, int rootView, bool useLogical, int maxCount);
bool RemoveSourceSubtree(ScanResult& scan, int sourceIndex);
int CountViewDescendants(const ViewTree& view, int rootView);
u64 ViewSubtreeNodes(const ViewTree& view, int rootView);

} // namespace sr
