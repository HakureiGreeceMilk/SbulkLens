#pragma once
#include "filter.h"
#include <vector>
#include <string>

namespace sr {

struct RectF {
    float x;
    float y;
    float w;
    float h;
    RectF() : x(0), y(0), w(0), h(0) {}
    RectF(float xx, float yy, float ww, float hh) : x(xx), y(yy), w(ww), h(hh) {}
    bool contains(float px, float py) const { return px >= x && py >= y && px < x + w && py < y + h; }
    float area() const { return w > 0 && h > 0 ? w * h : 0; }
};

struct TreemapItem {
    int viewIndex;          // real view node, or -1 for UI display aggregate
    int parentView;         // real parent view node
    int depth;
    RectF rect;             // includes header for expanded directories
    RectF content;          // area occupied by children (expanded dirs) or rect
    u64 size;               // active metric size
    u64 syntheticLogical;
    u64 syntheticAllocated;
    u64 syntheticCount;     // window.DrawString count for synthetic, file count otherwise
    bool synthetic;
    bool expanded;
    bool isDirectory;
    bool canDrill;
    FileCategory category;
    TreemapItem()
        : viewIndex(-1), parentView(-1), depth(0), size(0), syntheticLogical(0), syntheticAllocated(0),
          syntheticCount(0), synthetic(false), expanded(false), isDirectory(false), canDrill(false),
          category(CAT_OTHER) {}
};

struct TreemapScene {
    RectF bounds;
    int rootView;
    std::vector<TreemapItem> items;
    bool hasDisplayAggregate;
    TreemapScene() : rootView(-1), hasDisplayAggregate(false) {}
    void Clear() { items.clear(); hasDisplayAggregate = false; bounds = RectF(); rootView = -1; }
};

struct SceneOptions {
    bool useLogical;
    float scale;
    int maxChildrenPerLevel;    // 0 表示不聚合；>=2 时每层只保留较大项，其余合成“其他”项
    int maxDepth;
    SceneOptions() : useLogical(true), scale(1.0f), maxChildrenPerLevel(0), maxDepth(6) {}
};

// 返回与 values 等长的矩形数组，按原下标对应；非正数或 NaN 项留空。
std::vector<RectF> SquarifyValues(const std::vector<double>& values, const RectF& bounds);
void BuildTreemapScene(const ViewTree& view, int rootView, const RectF& bounds, const SceneOptions& options, TreemapScene& out);
int HitTestScene(const TreemapScene& scene, float x, float y);
RectF ShrinkRect(const RectF& r, float d);

inline u64 ViewSizeMetric(const ViewNode& v, bool useLogical) { return useLogical ? v.logicalSize : v.allocatedSize; }

} // namespace sr
