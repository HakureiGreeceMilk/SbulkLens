#pragma once
#include "util.h"
#include <vector>
#include <string>

namespace sr {

// 分类值会写进快照，读取时用 CAT_COUNT 做合法性检查；新增分类要放在 CAT_COUNT 前面。
enum FileCategory {
    CAT_VIDEO = 0,
    CAT_IMAGE = 1,
    CAT_DOCUMENT = 2,
    CAT_ARCHIVE = 3,
    CAT_PROGRAM = 4,
    CAT_SYSTEM = 5,
    CAT_OTHER = 6,
    CAT_FOLDER = 7,
    CAT_COUNT = 8
};

const wchar_t* CategoryName(FileCategory c);
const wchar_t* CategoryKey(FileCategory c);
FileCategory ClassifyExtension(const std::wstring& extLower, DWORD attrs);

enum NodeFlags {
    NF_NONE = 0,
    NF_VIRTUAL_ROOT = 1,
    NF_DIRECTORY = 2,
    NF_ERROR = 4,
    NF_AGGREGATED = 8,
    NF_DELETED = 16
};

// 节点存放在连续数组里，父子用下标关联；父节点下标始终小于子节点，倒序汇总依赖这一点。
struct Node {
    std::wstring name;
    std::wstring path;
    std::wstring ext;
    u64 logicalSize;
    u64 allocatedSize;
    u64 fileCount;
    u64 dirCount;
    FILETIME lastWrite;
    DWORD attributes;
    FileCategory category;
    int parent;
    std::vector<int> children;
    uint32_t flags;
    // 节点触顶后没有建节点的文件，按目录累计在这里，收尾时合成聚合节点。
    u64 overflowCount;
    u64 overflowLogical;
    u64 overflowAllocated;

    Node()
        : logicalSize(0), allocatedSize(0), fileCount(0), dirCount(0),
          attributes(0), category(CAT_OTHER), parent(-1), flags(NF_NONE),
          overflowCount(0), overflowLogical(0), overflowAllocated(0) {
        lastWrite.dwLowDateTime = 0;
        lastWrite.dwHighDateTime = 0;
    }
    bool isDirectory() const { return (flags & NF_DIRECTORY) != 0; }
    bool isVirtual() const { return (flags & NF_VIRTUAL_ROOT) != 0; }
    bool isError() const { return (flags & NF_ERROR) != 0; }
    bool isAggregated() const { return (flags & NF_AGGREGATED) != 0; }
    bool isDeleted() const { return (flags & NF_DELETED) != 0; }
};

struct RootSpec {
    std::wstring path;
    bool isDrive;
    RootSpec() : isDrive(false) {}
    RootSpec(const std::wstring& p, bool d) : path(p), isDrive(d) {}
};

struct ScanError {
    std::wstring path;
    DWORD code;
    std::wstring message;
    std::wstring context;
    ScanError() : code(0) {}
};

// 线程数会被夹到 1-32；maxNodes 为 0 表示不限制，非 0 至少按 1000 处理。
struct ScanOptions {
    int threads;
    u64 maxNodes;
    std::vector<std::wstring> excludeDirPatterns;
    bool collectAllocated;
    ScanOptions() : threads(4), maxNodes(0), collectAllocated(true) {}
};

struct ScanSummary {
    u64 logicalBytes;
    u64 allocatedBytes;
    u64 fileCount;
    u64 dirCount;
    u64 errorCount;
    u64 accessErrorCount;
    u64 skippedReparse;
    u64 excludedDirs;
    u64 aggregatedFiles;
    u64 aggregatedBytes;
    u64 nodes;
    u64 rootCount;
    double elapsedSeconds;
    double bytesPerSecond;
    bool nodeCapReached;
    bool virtualRoot;
    ScanSummary()
        : logicalBytes(0), allocatedBytes(0), fileCount(0), dirCount(0),
          errorCount(0), accessErrorCount(0), skippedReparse(0), excludedDirs(0),
          aggregatedFiles(0), aggregatedBytes(0), nodes(0), rootCount(0),
          elapsedSeconds(0), bytesPerSecond(0), nodeCapReached(false), virtualRoot(false) {}
};

struct ScanResult {
    std::vector<Node> nodes;
    std::vector<RootSpec> roots;
    std::vector<VolumeInfo> volumes;
    std::vector<ScanError> errors;
    std::vector<std::wstring> skippedSamples;
    std::vector<std::wstring> excludedSamples;
    ScanSummary summary;
    ScanOptions options;
    std::wstring virtualName;
    std::wstring logPath;
    bool completed;
    ScanResult() : completed(false) {}
    int rootNode() const { return nodes.empty() ? -1 : 0; }
};

inline u64 NodeSizeForMetric(const Node& n, bool useLogical) {
    return useLogical ? n.logicalSize : n.allocatedSize;
}

} // namespace sr
