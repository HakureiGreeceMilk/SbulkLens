#pragma once
#include "filter.h"
#include <string>

namespace sr {

// 视图导出从指定视图根沿 ViewTree 输出，完整导出遍历整棵扫描树；filter 只写入 JSON 头部。
bool ExportViewCsv(const ScanResult& scan, const ViewTree& view, int rootView, const FilterOptions& filter,
                   bool useLogical, const std::wstring& path, std::wstring* errorOut);
bool ExportViewJson(const ScanResult& scan, const ViewTree& view, int rootView, const FilterOptions& filter,
                    bool useLogical, const std::wstring& path, std::wstring* errorOut);
bool ExportFullCsv(const ScanResult& scan, bool useLogical, const std::wstring& path, std::wstring* errorOut);
bool ExportFullJson(const ScanResult& scan, bool useLogical, const std::wstring& path, std::wstring* errorOut);

} // namespace sr
