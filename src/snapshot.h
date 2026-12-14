#pragma once
#include "model.h"
#include <memory>
#include <string>

namespace sr {

// 快照为固定字段顺序的二进制格式，带魔数和版本号；读写两侧的字段顺序必须一致。
bool SaveSnapshot(const ScanResult& result, const std::wstring& path, std::wstring* errorOut);
std::unique_ptr<ScanResult> LoadSnapshot(const std::wstring& path, std::wstring* errorOut);

} // namespace sr
