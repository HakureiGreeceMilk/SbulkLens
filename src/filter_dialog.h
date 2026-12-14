#pragma once
#include "filter.h"

namespace sr {

struct FilterDialogData {
    FilterOptions filter;
    bool useLogical;
    int threadCount;
    std::vector<std::wstring> excludeDirPatterns;
    u64 maxNodes;             // 0 = 不限制（不产生“其他”聚合）
    int displayMaxChildren;   // 0 = 全部显示（不做 Treemap 聚合）
    bool accepted;
    FilterDialogData() : useLogical(true), threadCount(4), maxNodes(0), displayMaxChildren(0), accepted(false) {}
};

// 模态的过滤与扫描设置窗口；用户点“应用”且校验通过才返回 true。
bool ShowFilterDialog(HWND parent, HINSTANCE instance, float scale, FilterDialogData& data);

} // namespace sr
