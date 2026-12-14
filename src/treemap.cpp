// Treemap 场景布局：squarify 切分、目录展开与命中测试。
#include "treemap.h"
#include <algorithm>
#include <cmath>
#include <cfloat>

namespace sr {

RectF ShrinkRect(const RectF& r, float d) {
    RectF o(r.x + d, r.y + d, r.w - 2 * d, r.h - 2 * d);
    if (o.w < 0) o.w = 0;
    if (o.h < 0) o.h = 0;
    return o;
}

std::vector<RectF> SquarifyValues(const std::vector<double>& values, const RectF& bounds) {
    size_t n = values.size();
    std::vector<RectF> out(n);
    if (n == 0 || bounds.w <= 0 || bounds.h <= 0) return out;

    struct Entry { size_t idx; double value; };
    std::vector<Entry> entries;
    entries.reserve(n);
    double total = 0.0;
    for (size_t i = 0; i < n; ++i) {
        if (values[i] > 0.0 && values[i] == values[i]) {
            Entry e; e.idx = i; e.value = values[i];
            entries.push_back(e);
            total += values[i];
        }
    }
    if (total <= 0.0 || entries.empty()) return out;
    std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
        if (a.value != b.value) return a.value > b.value;
        return a.idx < b.idx;
    });

    // 先把总面积按权重摊成像素面积，再沿短边一行行切；worst 是最差长宽比，变大就收行。
    double area = (double)bounds.w * (double)bounds.h;
    std::vector<double> scaled(entries.size());
    for (size_t i = 0; i < entries.size(); ++i) scaled[i] = entries[i].value / total * area;

    double rx = bounds.x, ry = bounds.y, rw = bounds.w, rh = bounds.h;
    size_t pos = 0, m = entries.size();
    while (pos < m) {
        if (rw <= 1e-9 || rh <= 1e-9) break;
        bool vertical = rw >= rh; // strip along left (if vertical) or top
        double shortSide = vertical ? rh : rw;
        size_t rowStart = pos;
        double rowSum = 0.0, rowMin = 0.0, rowMax = 0.0, bestWorst = DBL_MAX;
        while (pos < m && shortSide > 1e-12) {
            double a = scaled[pos];
            double nsum = rowSum + a;
            double nmin = (pos == rowStart) ? a : std::min(rowMin, a);
            double nmax = (pos == rowStart) ? a : std::max(rowMax, a);
            double t = nsum / shortSide;
            double worst = std::max((t * t) / (nmin > 0 ? nmin : 1e-30), nmax / (t * t > 0 ? t * t : 1e-30));
            if (pos > rowStart && worst > bestWorst * (1.0 + 1e-12)) break;
            bestWorst = worst;
            rowSum = nsum; rowMin = nmin; rowMax = nmax;
            ++pos;
        }
        if (pos == rowStart) { ++pos; continue; } // safety
        double t = rowSum / shortSide;
        if (!(t > 0.0)) { ++pos; continue; }
        if (vertical) {
            if (t > rw) t = rw;
            double y = ry;
            for (size_t k = rowStart; k < pos; ++k) {
                double h = (k + 1 == pos) ? (ry + rh - y) : scaled[k] / t;
                double remainH = (ry + rh) - y;
                if (h > remainH) h = remainH;
                if (h < 0) h = 0;
                out[entries[k].idx] = RectF((float)rx, (float)y, (float)t, (float)h);
                y += h;
            }
            rx += t;
            rw -= t;
            if (rw < 0) rw = 0;
        } else {
            if (t > rh) t = rh;
            double x = rx;
            for (size_t k = rowStart; k < pos; ++k) {
                double w = (k + 1 == pos) ? (rx + rw - x) : scaled[k] / t;
                double remainW = (rx + rw) - x;
                if (w > remainW) w = remainW;
                if (w < 0) w = 0;
                out[entries[k].idx] = RectF((float)x, (float)ry, (float)w, (float)t);
                x += w;
            }
            ry += t;
            rh -= t;
            if (rh < 0) rh = 0;
        }
    }
    return out;
}

namespace {

struct ChildEntry {
    int view;
    bool synthetic;
    double sortSize;
    u64 size;
    u64 logical;
    u64 allocated;
    u64 count;
};

struct BuildCtx {
    const ViewTree* view;
    const SceneOptions* options;
    TreemapScene* scene;
    int maxChildren;
    int maxDepth;
    float scale;
};

void LayoutChildren(BuildCtx& ctx, int parentView, const RectF& area, int depth) {
    if (area.w < 0.5f || area.h < 0.5f) return;
    const ViewTree& view = *ctx.view;
    if (parentView < 0 || parentView >= (int)view.nodes.size()) return;

    std::vector<int> children;
    {
        int c = view.nodes[(size_t)parentView].firstChild;
        while (c >= 0) {
            if (ViewSizeMetric(view.nodes[(size_t)c], ctx.options->useLogical) > 0) children.push_back(c);
            c = view.nodes[(size_t)c].nextSibling;
        }
    }
    if (children.empty()) return;
    std::sort(children.begin(), children.end(), [&](int a, int b) {
        u64 sa = ViewSizeMetric(view.nodes[(size_t)a], ctx.options->useLogical);
        u64 sb = ViewSizeMetric(view.nodes[(size_t)b], ctx.options->useLogical);
        if (sa != sb) return sa > sb;
        return a < b;
    });

    size_t keepCount = children.size();
    bool makeAggregate = false;
    // ctx.maxChildren == 0 means no display aggregation.
    if (ctx.maxChildren > 0 && (int)children.size() > ctx.maxChildren) {
        keepCount = (size_t)(ctx.maxChildren > 1 ? ctx.maxChildren - 1 : 1);
        makeAggregate = true;
    }

    std::vector<ChildEntry> ents;
    ents.reserve(keepCount + (makeAggregate ? 1 : 0));
    for (size_t i = 0; i < keepCount && i < children.size(); ++i) {
        int v = children[i];
        const ViewNode& vn = view.nodes[(size_t)v];
        ChildEntry e;
        e.view = v; e.synthetic = false; e.sortSize = (double)ViewSizeMetric(vn, ctx.options->useLogical);
        e.size = ViewSizeMetric(vn, ctx.options->useLogical);
        e.logical = vn.logicalSize; e.allocated = vn.allocatedSize; e.count = vn.fileCount;
        ents.push_back(e);
    }
    // 超出上限的子项合成一个不可下钻的“其他”项，只影响显示；两种口径和文件数都累加。
    if (makeAggregate && children.size() > keepCount) {
        ChildEntry agg;
        agg.view = -1; agg.synthetic = true; agg.sortSize = 0; agg.size = 0; agg.logical = 0; agg.allocated = 0; agg.count = 0;
        for (size_t i = keepCount; i < children.size(); ++i) {
            const ViewNode& vn = view.nodes[(size_t)children[i]];
            u64 sz = ViewSizeMetric(vn, ctx.options->useLogical);
            agg.sortSize += (double)sz;
            agg.size += sz;
            agg.logical += vn.logicalSize;
            agg.allocated += vn.allocatedSize;
            agg.count += vn.isDirectory() ? (vn.fileCount > 0 ? vn.fileCount : 1) : vn.fileCount;
        }
        if (agg.size > 0) ents.push_back(agg);
    }
    if (ents.empty()) return;

    std::vector<double> values;
    values.reserve(ents.size());
    for (size_t i = 0; i < ents.size(); ++i) values.push_back(ents[i].sortSize);
    std::vector<RectF> rects = SquarifyValues(values, area);

    // 目录块要够大才画标题栏并展开子项；阈值随缩放走，太小就只当普通块。
    float scale = ctx.scale;
    float halfGap = 0.6f * scale;
    float minExpandW = 76.0f * scale;
    float minExpandH = 62.0f * scale;
    float headerH = 20.0f * scale;
    float pad = 1.5f * scale;
    bool syntheticInThisLevel = false;

    for (size_t i = 0; i < ents.size(); ++i) {
        const ChildEntry& e = ents[i];
        if (i >= rects.size()) break;
        RectF outer = rects[i];
        if (outer.w <= 0.1f || outer.h <= 0.1f) continue;
        RectF inner = ShrinkRect(outer, halfGap);
        if (inner.w < 0.4f || inner.h < 0.4f) inner = outer;

        TreemapItem item;
        item.depth = depth;
        item.rect = inner;
        item.content = inner;
        item.size = e.size;
        item.parentView = parentView;
        if (e.synthetic) {
            item.viewIndex = -1;
            item.synthetic = true;
            item.isDirectory = false;
            item.canDrill = false;
            item.category = CAT_OTHER;
            item.syntheticLogical = e.logical;
            item.syntheticAllocated = e.allocated;
            item.syntheticCount = e.count;
            syntheticInThisLevel = true;
            ctx.scene->items.push_back(item);
        } else {
            const ViewNode& vn = view.nodes[(size_t)e.view];
            item.viewIndex = e.view;
            item.synthetic = false;
            item.isDirectory = vn.isDirectory();
            item.canDrill = vn.isDirectory() && vn.firstChild >= 0;
            item.category = vn.isDirectory() ? CAT_FOLDER : vn.category;
            item.syntheticCount = vn.fileCount;
            bool didExpand = false;
            if (vn.isDirectory() && vn.firstChild >= 0 && depth < ctx.maxDepth &&
                inner.w >= minExpandW && inner.h >= minExpandH) {
                RectF content(inner.x + pad, inner.y + headerH, inner.w - 2.0f * pad, inner.h - headerH - pad);
                if (content.w >= 14.0f * scale && content.h >= 14.0f * scale) {
                    item.expanded = true;
                    item.content = content;
                    // 先压入目录自身再递归子项，items 保持前序；后画的子项自然盖住父目录。
                    ctx.scene->items.push_back(item);
                    LayoutChildren(ctx, e.view, content, depth + 1);
                    didExpand = true;
                }
            }
            if (!didExpand) {
                item.expanded = false;
                item.content = inner;
                ctx.scene->items.push_back(item);
            }
        }
    }
    if (syntheticInThisLevel) ctx.scene->hasDisplayAggregate = true;
}

} // namespace

void BuildTreemapScene(const ViewTree& view, int rootView, const RectF& bounds, const SceneOptions& options, TreemapScene& out) {
    out.Clear();
    out.bounds = bounds;
    out.rootView = rootView;
    if (view.nodes.empty() || rootView < 0 || rootView >= (int)view.nodes.size()) return;
    if (bounds.w <= 0 || bounds.h <= 0) return;

    BuildCtx ctx;
    ctx.view = &view;
    ctx.options = &options;
    ctx.scene = &out;
    ctx.maxChildren = options.maxChildrenPerLevel;
    if (ctx.maxChildren < 0) ctx.maxChildren = 0;
    if (ctx.maxChildren > 0 && ctx.maxChildren < 2) ctx.maxChildren = 2;
    ctx.maxDepth = options.maxDepth;
    if (ctx.maxDepth < 0) ctx.maxDepth = 0;
    ctx.scale = options.scale > 0.1f ? options.scale : 1.0f;

    // 根节点本身不入场景，从它的子项开始铺；depth 0 是根的直接子项。
    LayoutChildren(ctx, rootView, bounds, 0);
}

int HitTestScene(const TreemapScene& scene, float x, float y) {
    // 反向扫描：后入的子项优先于父目录；返回 items 下标，-1 表示没命中。
    for (int i = (int)scene.items.size() - 1; i >= 0; --i) {
        if (scene.items[(size_t)i].rect.contains(x, y)) return i;
    }
    return -1;
}

} // namespace sr
