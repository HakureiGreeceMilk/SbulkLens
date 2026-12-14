// 过滤视图：按条件裁剪扫描树，并提供 Top 文件查询与内存移除子树。
#include "filter.h"
#include <algorithm>
#include <cstdio>

namespace sr {

std::wstring FilterOptions::Describe() const {
    std::wstring s;
    auto add = [&s](const std::wstring& part) {
        if (!s.empty()) s += L" · ";
        s += part;
    };
    if (minFileSize > 0) add(L"≥ " + FormatBytes(minFileSize));
    if (!includeExt.empty()) {
        std::wstring t = L"仅 ";
        for (size_t i = 0; i < includeExt.size() && i < 4; ++i) { if (i) t += L","; t += includeExt[i]; }
        if (includeExt.size() > 4) t += L"…";
        add(t);
    }
    if (!excludeExt.empty()) {
        std::wstring t = L"排除 ";
        for (size_t i = 0; i < excludeExt.size() && i < 4; ++i) { if (i) t += L","; t += excludeExt[i]; }
        if (excludeExt.size() > 4) t += L"…";
        add(t);
    }
    if (!showHidden) add(L"不含隐藏");
    if (!showSystem) add(L"不含系统");
    if (fromYmd > 0 || toYmd > 0) {
        add(L"日期 " + (fromYmd > 0 ? FormatYmd(fromYmd) : std::wstring(L"最早")) + L"~" + (toYmd > 0 ? FormatYmd(toYmd) : std::wstring(L"最新")));
    }
    return s;
}

std::vector<std::wstring> NormalizeExtensionList(const std::wstring& text) {
    // 支持 "*.mp4; .jpg, PNG" 这类写法，统一成小写、去掉前导点/星号后去重排序。
    std::vector<std::wstring> raw = SplitList(text);
    std::vector<std::wstring> out;
    for (size_t i = 0; i < raw.size(); ++i) {
        std::wstring e = ToLower(raw[i]);
        while (!e.empty() && (e[0] == L'.' || e[0] == L'*')) e.erase(0, 1);
        if (!e.empty()) out.push_back(e);
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

static bool ExtInList(const std::wstring& ext, const std::vector<std::wstring>& list) {
    for (size_t i = 0; i < list.size(); ++i) if (ext == list[i]) return true;
    return false;
}

bool FilePassesFilter(const Node& n, const FilterOptions& f, bool useLogical) {
    if (!f.showHidden && (n.attributes & FILE_ATTRIBUTE_HIDDEN)) return false;
    if (!f.showSystem && (n.attributes & FILE_ATTRIBUTE_SYSTEM)) return false;
    if (f.minFileSize > 0 && NodeSizeForMetric(n, useLogical) < f.minFileSize) return false;
    if (n.isAggregated()) {
        // 聚合节点没有单文件扩展名和修改时间，过了大小门槛就保留，扩展名/日期过滤对它无效。
        return true;
    }
    if (!f.includeExt.empty() && !ExtInList(n.ext, f.includeExt)) return false;
    if (!f.excludeExt.empty() && ExtInList(n.ext, f.excludeExt)) return false;
    if (f.fromYmd > 0 || f.toYmd > 0) {
        int ymd = FileTimeToLocalYmd(n.lastWrite);
        // 按本地时间 YYYYMMDD 整数比较，起止都包含；没有有效时间戳的直接排除。
        if (ymd == 0) return false;
        if (f.fromYmd > 0 && ymd < f.fromYmd) return false;
        if (f.toYmd > 0 && ymd > f.toYmd) return false;
    }
    return true;
}

void BuildViewTree(const ScanResult& scan, const FilterOptions& filter, bool useLogical, ViewTree& out) {
    out.nodes.clear();
    out.sourceToView.clear();
    if (scan.nodes.empty()) return;
    size_t n = scan.nodes.size();
    out.sourceToView.assign(n, -1);

    bool fileLevel = filter.fileFiltersActive();
    std::vector<unsigned char> blocked(n, 0);
    std::vector<unsigned char> include(n, 0);

    // 先自上而下把隐藏/系统目录和整棵子树标成 blocked，根节点始终放行。
    for (size_t i = 0; i < n; ++i) {
        const Node& nd = scan.nodes[i];
        bool parentBlocked = nd.parent >= 0 ? blocked[(size_t)nd.parent] != 0 : false;
        bool selfBlocked = false;
        if (i != 0 && nd.isDirectory() && !nd.isVirtual()) {
            if (!filter.showHidden && (nd.attributes & FILE_ATTRIBUTE_HIDDEN)) selfBlocked = true;
            if (!filter.showSystem && (nd.attributes & FILE_ATTRIBUTE_SYSTEM)) selfBlocked = true;
        }
        blocked[i] = (parentBlocked || selfBlocked) ? 1 : 0;
    }

    // 自下而上筛：文件按过滤规则判断；目录在文件级过滤生效时至少留一个子项才保留，
    // 只按隐藏/系统过滤时不做空目录裁剪。父节点下标总小于子节点。
    for (int ii = (int)n - 1; ii >= 0; --ii) {
        const Node& nd = scan.nodes[(size_t)ii];
        if (blocked[(size_t)ii] || nd.isDeleted()) { include[(size_t)ii] = 0; continue; }
        if (!nd.isDirectory()) {
            include[(size_t)ii] = FilePassesFilter(nd, filter, useLogical) ? 1 : 0;
        } else {
            if (ii == 0 || !fileLevel) {
                include[(size_t)ii] = 1;
            } else {
                bool any = false;
                for (size_t k = 0; k < nd.children.size(); ++k) {
                    int c = nd.children[k];
                    if (c >= 0 && c < (int)n && include[(size_t)c]) { any = true; break; }
                }
                include[(size_t)ii] = any ? 1 : 0;
            }
        }
    }

    size_t keep = 0;
    for (size_t i = 0; i < n; ++i) if (include[i]) ++keep;
    if (keep == 0) return;
    out.nodes.reserve(keep);

    // 根节点始终可见，即使一个文件都没匹配；大小和文件数先清零，再由保留的子节点累加回来。
    ViewNode root;
    {
        const Node& s = scan.nodes[0];
        root.source = 0;
        root.logicalSize = s.logicalSize;
        root.allocatedSize = s.allocatedSize;
        root.fileCount = s.fileCount;
        root.dirCount = s.dirCount;
        root.category = s.category;
        root.attributes = s.attributes;
        root.lastWrite = s.lastWrite;
        root.flags = s.flags;
        root.parent = -1;
        if (s.isDirectory()) { root.logicalSize = 0; root.allocatedSize = 0; root.fileCount = 0; root.dirCount = s.isVirtual() ? 0 : 1; }
    }
    include[0] = 1;
    out.nodes.push_back(root);
    out.sourceToView[0] = 0;

    size_t head = 0;
    while (head < out.nodes.size()) {
        int pv = (int)head++;
        int ps = out.nodes[(size_t)pv].source;
        const Node& pnode = scan.nodes[(size_t)ps];
        for (size_t k = 0; k < pnode.children.size(); ++k) {
            int c = pnode.children[k];
            if (c < 0 || c >= (int)n || !include[(size_t)c]) continue;
            const Node& cn = scan.nodes[(size_t)c];
            ViewNode vn;
            vn.source = c;
            vn.parent = pv;
            vn.category = cn.category;
            vn.attributes = cn.attributes;
            vn.lastWrite = cn.lastWrite;
            vn.flags = cn.flags;
            if (cn.isDirectory()) {
                vn.logicalSize = 0;
                vn.allocatedSize = 0;
                vn.fileCount = 0;
                vn.dirCount = cn.isVirtual() ? 0 : 1;
            } else {
                vn.logicalSize = cn.logicalSize;
                vn.allocatedSize = cn.allocatedSize;
                vn.fileCount = cn.fileCount;
                vn.dirCount = 0;
            }
            int cv = (int)out.nodes.size();
            out.nodes.push_back(vn);
            // push_back 后 out.nodes 可能重新分配，父子链接都按索引重新取。
            out.nodes[(size_t)pv].childCount += 1;
            if (out.nodes[(size_t)pv].firstChild < 0) out.nodes[(size_t)pv].firstChild = cv;
            else out.nodes[(size_t)out.nodes[(size_t)pv].lastChild].nextSibling = cv;
            out.nodes[(size_t)pv].lastChild = cv;
            if (c >= 0 && c < (int)out.sourceToView.size()) out.sourceToView[(size_t)c] = cv;
        }
    }

    // 视图节点父先子后排列，倒序把子树大小和计数累加回父节点。
    for (int i = (int)out.nodes.size() - 1; i >= 1; --i) {
        ViewNode& vn = out.nodes[(size_t)i];
        int p = vn.parent;
        if (p < 0) continue;
        ViewNode& pn = out.nodes[(size_t)p];
        pn.logicalSize += vn.logicalSize;
        pn.allocatedSize += vn.allocatedSize;
        pn.fileCount += vn.fileCount;
        pn.dirCount += vn.dirCount;
    }
}

const Node* ViewSourceNode(const ViewTree& view, const ScanResult& scan, int viewIndex) {
    if (viewIndex < 0 || viewIndex >= (int)view.nodes.size()) return NULL;
    int s = view.nodes[(size_t)viewIndex].source;
    if (s < 0 || s >= (int)scan.nodes.size()) return NULL;
    return &scan.nodes[(size_t)s];
}

std::wstring ViewNodeName(const ViewTree& view, const ScanResult& scan, int viewIndex) {
    const Node* n = ViewSourceNode(view, scan, viewIndex);
    return n ? n->name : std::wstring();
}

std::vector<int> TopViewItems(const ViewTree& view, const ScanResult& scan, int rootView, bool useLogical, int maxCount) {
    (void)scan;
    std::vector<int> best;
    if (rootView < 0 || rootView >= (int)view.nodes.size() || maxCount <= 0) return best;
    // 用显式栈做深度优先遍历，避免深目录递归爆栈；最大文件列表只收文件和聚合叶子，
    // 目录靠目录树和 Treemap 下钻。
    std::vector<int> stack;
    int c = view.nodes[(size_t)rootView].firstChild;
    while (c >= 0) { stack.push_back(c); c = view.nodes[(size_t)c].nextSibling; }
    while (!stack.empty()) {
        int v = stack.back();
        stack.pop_back();
        u64 sz = ViewNodeSize(view.nodes[(size_t)v], useLogical);
        if (sz > 0 && !view.nodes[(size_t)v].isDirectory()) {
            if ((int)best.size() < maxCount) {
                best.push_back(v);
                if ((int)best.size() == maxCount) {
                    std::sort(best.begin(), best.end(), [&](int a, int b) { return ViewNodeSize(view.nodes[(size_t)a], useLogical) > ViewNodeSize(view.nodes[(size_t)b], useLogical); });
                }
            } else {
                int worst = 0;
                for (int i = 1; i < (int)best.size(); ++i) {
                    if (ViewNodeSize(view.nodes[(size_t)best[(size_t)i]], useLogical) < ViewNodeSize(view.nodes[(size_t)best[(size_t)worst]], useLogical)) worst = i;
                }
                if (sz > ViewNodeSize(view.nodes[(size_t)best[(size_t)worst]], useLogical)) best[(size_t)worst] = v;
            }
        }
        int ch = view.nodes[(size_t)v].firstChild;
        while (ch >= 0) { stack.push_back(ch); ch = view.nodes[(size_t)ch].nextSibling; }
    }
    std::sort(best.begin(), best.end(), [&](int a, int b) {
        u64 sa = ViewNodeSize(view.nodes[(size_t)a], useLogical), sb = ViewNodeSize(view.nodes[(size_t)b], useLogical);
        if (sa != sb) return sa > sb;
        return a < b;
    });
    if ((int)best.size() > maxCount) best.resize((size_t)maxCount);
    return best;
}

// 只从内存中的扫描结果摘除子树（不动磁盘）；根节点、虚拟根、聚合节点和已删除节点不能摘。
bool RemoveSourceSubtree(ScanResult& scan, int sourceIndex) {
    if (sourceIndex <= 0 || sourceIndex >= (int)scan.nodes.size()) return false;
    if (scan.nodes[(size_t)sourceIndex].isVirtual() || scan.nodes[(size_t)sourceIndex].isAggregated()) return false;
    if (scan.nodes[(size_t)sourceIndex].isDeleted()) return false;
    int p = scan.nodes[(size_t)sourceIndex].parent;
    if (p < 0) return false;

    // 子节点下标不一定连续，沿 children 用显式栈收集整棵子树，也避免深目录递归。
    std::vector<int> stack;
    stack.push_back(sourceIndex);
    std::vector<int> subtree;
    while (!stack.empty()) {
        int v = stack.back();
        stack.pop_back();
        Node& nd = scan.nodes[(size_t)v];
        if (nd.isDeleted()) continue;
        subtree.push_back(v);
        for (size_t k = 0; k < nd.children.size(); ++k) {
            int c = nd.children[k];
            if (c > 0 && c < (int)scan.nodes.size()) stack.push_back(c);
        }
    }
    if (subtree.empty()) return false;

    u64 files = scan.nodes[(size_t)sourceIndex].fileCount;
    u64 dirs = scan.nodes[(size_t)sourceIndex].dirCount;
    u64 lg = scan.nodes[(size_t)sourceIndex].logicalSize;
    u64 al = scan.nodes[(size_t)sourceIndex].allocatedSize;

    // 从父节点摘掉入口；子树节点都置 NF_DELETED 并释放 children，后续遍历会跳过它们。
    {
        std::vector<int>& pc = scan.nodes[(size_t)p].children;
        for (size_t k = 0; k < pc.size(); ++k) {
            if (pc[k] == sourceIndex) { pc.erase(pc.begin() + k); break; }
        }
    }
    for (size_t k = 0; k < subtree.size(); ++k) {
        int v = subtree[k];
        if (v == sourceIndex) continue;
        Node& nd = scan.nodes[(size_t)v];
        std::vector<int>().swap(nd.children);
        nd.flags |= NF_DELETED;
    }
    scan.nodes[(size_t)sourceIndex].flags |= NF_DELETED;
    std::vector<int>().swap(scan.nodes[(size_t)sourceIndex].children);

    for (int a = p; a >= 0; a = scan.nodes[(size_t)a].parent) {
        Node& an = scan.nodes[(size_t)a];
        if (an.fileCount >= files) an.fileCount -= files; else an.fileCount = 0;
        if (an.dirCount >= dirs) an.dirCount -= dirs; else an.dirCount = 0;
        if (an.logicalSize >= lg) an.logicalSize -= lg; else an.logicalSize = 0;
        if (an.allocatedSize >= al) an.allocatedSize -= al; else an.allocatedSize = 0;
    }
    if (!scan.nodes.empty()) {
        const Node& root = scan.nodes[0];
        scan.summary.logicalBytes = root.logicalSize;
        scan.summary.allocatedBytes = root.allocatedSize;
        scan.summary.fileCount = root.fileCount;
        scan.summary.dirCount = root.dirCount;
        if (scan.summary.nodes >= (u64)subtree.size()) scan.summary.nodes -= (u64)subtree.size();
    }
    return true;
}

int CountViewDescendants(const ViewTree& view, int rootView) {
    if (rootView < 0 || rootView >= (int)view.nodes.size()) return 0;
    int count = 0;
    std::vector<int> stack;
    int c = view.nodes[(size_t)rootView].firstChild;
    while (c >= 0) { stack.push_back(c); c = view.nodes[(size_t)c].nextSibling; }
    while (!stack.empty()) {
        int v = stack.back();
        stack.pop_back();
        ++count;
        int ch = view.nodes[(size_t)v].firstChild;
        while (ch >= 0) { stack.push_back(ch); ch = view.nodes[(size_t)ch].nextSibling; }
    }
    return count;
}

u64 ViewSubtreeNodes(const ViewTree& view, int rootView) {
    return (u64)CountViewDescendants(view, rootView) + 1;
}

} // namespace sr
