// .srap 快照二进制读写：固定字段顺序，带魔数、版本号和长度上限，读取时逐项校验。
#include "snapshot.h"
#include <cstring>
#include <cstdio>
#include <vector>

namespace sr {

namespace {

const char kMagic[8] = { 'S', 'R', 'A', 'P', 'S', 'N', 'A', 'P' };
const uint32_t kVersion = 1;
// 读取时用这些上限挡住坏文件里的超大长度，避免按假长度分配内存。
const uint32_t kMaxNodes = 5000000;
const uint32_t kMaxStringBytes = 32 * 1024 * 1024;
const uint32_t kMaxList = 2000000;

// 字段按固定顺序原样写出，不写填充字节；Reader 的读取顺序必须与 Writer 严格一致。
class Writer {
public:
    explicit Writer(FileSink& s) : sink(s) {}
    void U8(unsigned char v) { sink.Write(&v, 1); }
    void U32(uint32_t v) { sink.Write(&v, 4); }
    void I32(int32_t v) { sink.Write(&v, 4); }
    void U64(uint64_t v) { sink.Write(&v, 8); }
    void Dbl(double v) { sink.Write(&v, 8); }
    // 字符串写成 UTF-8 字节数 + 内容，读取时按同样格式还原。
    void Str(const std::wstring& s) {
        std::string u8 = WideToUtf8(s);
        U32((uint32_t)u8.size());
        sink.Write(u8);
    }
private:
    FileSink& sink;
};

class Reader {
public:
    explicit Reader(FileSource& s) : src(s) {}
    bool U8(unsigned char& v) { return src.Read(&v, 1); }
    bool U32(uint32_t& v) { return src.Read(&v, 4); }
    bool I32(int32_t& v) { return src.Read(&v, 4); }
    bool U64(uint64_t& v) { return src.Read(&v, 8); }
    bool Dbl(double& v) { return src.Read(&v, 8); }
    bool Str(std::wstring& out) {
        uint32_t n = 0;
        if (!U32(n)) return false;
        if (n > kMaxStringBytes) return false;
        if (n == 0) { out.clear(); return true; }
        std::vector<char> buf(n);
        if (!src.Read(&buf[0], n)) return false;
        out = Utf8ToWide(std::string(&buf[0], n));
        return true;
    }
    bool Skip(size_t n) {
        std::vector<char> tmp(n);
        return n == 0 || src.Read(&tmp[0], n);
    }
private:
    FileSource& src;
};

void SetError(std::wstring* out, const std::wstring& msg) { if (out) *out = msg; }

} // namespace

bool SaveSnapshot(const ScanResult& result, const std::wstring& path, std::wstring* errorOut) {
    if (result.nodes.empty()) { SetError(errorOut, L"没有可保存的扫描结果"); return false; }
    if (result.nodes.size() > kMaxNodes) { SetError(errorOut, L"扫描结果过大，无法保存快照"); return false; }
    FileSink sink;
    if (!sink.Open(path, false)) { SetError(errorOut, L"无法创建快照文件（请检查路径与权限）"); return false; }
    Writer w(sink);
    sink.Write(kMagic, 8);
    w.U32(kVersion);

    w.I32(result.options.threads);
    w.U64(result.options.maxNodes);
    w.U8(result.options.collectAllocated ? 1 : 0);
    w.U32((uint32_t)result.options.excludeDirPatterns.size());
    for (size_t i = 0; i < result.options.excludeDirPatterns.size(); ++i) w.Str(result.options.excludeDirPatterns[i]);
    w.Str(result.virtualName);
    w.Str(result.logPath);
    w.U8(result.completed ? 1 : 0);

    const ScanSummary& s = result.summary;
    w.U64(s.logicalBytes); w.U64(s.allocatedBytes); w.U64(s.fileCount); w.U64(s.dirCount);
    w.U64(s.errorCount); w.U64(s.accessErrorCount); w.U64(s.skippedReparse); w.U64(s.excludedDirs);
    w.U64(s.aggregatedFiles); w.U64(s.aggregatedBytes); w.U64(s.nodes); w.U64(s.rootCount);
    w.Dbl(s.elapsedSeconds); w.Dbl(s.bytesPerSecond);
    w.U8(s.nodeCapReached ? 1 : 0); w.U8(s.virtualRoot ? 1 : 0);

    w.U32((uint32_t)result.roots.size());
    for (size_t i = 0; i < result.roots.size(); ++i) { w.Str(result.roots[i].path); w.U8(result.roots[i].isDrive ? 1 : 0); }
    w.U32((uint32_t)result.volumes.size());
    for (size_t i = 0; i < result.volumes.size(); ++i) {
        const VolumeInfo& v = result.volumes[i];
        w.Str(v.rootPath); w.Str(v.label); w.Str(v.typeName); w.U64(v.totalBytes); w.U64(v.freeBytes); w.U32(v.driveType);
    }
    w.U32((uint32_t)result.errors.size());
    for (size_t i = 0; i < result.errors.size(); ++i) {
        const ScanError& e = result.errors[i];
        w.Str(e.path); w.U32(e.code); w.Str(e.message); w.Str(e.context);
    }
    w.U32((uint32_t)result.skippedSamples.size());
    for (size_t i = 0; i < result.skippedSamples.size(); ++i) w.Str(result.skippedSamples[i]);
    w.U32((uint32_t)result.excludedSamples.size());
    for (size_t i = 0; i < result.excludedSamples.size(); ++i) w.Str(result.excludedSamples[i]);

    // 节点按数组顺序写出，parent 下标一定小于子节点，加载时按此校验。
    w.U32((uint32_t)result.nodes.size());
    for (size_t i = 0; i < result.nodes.size(); ++i) {
        const Node& n = result.nodes[i];
        w.Str(n.name); w.Str(n.path); w.Str(n.ext);
        w.U64(n.logicalSize); w.U64(n.allocatedSize); w.U64(n.fileCount); w.U64(n.dirCount);
        w.U32(n.flags); w.I32(n.parent); w.U32(n.attributes); w.U32((uint32_t)n.category);
        w.U32(n.lastWrite.dwLowDateTime); w.U32(n.lastWrite.dwHighDateTime);
        w.U32((uint32_t)n.children.size());
        for (size_t k = 0; k < n.children.size(); ++k) w.I32(n.children[k]);
        if (!sink.ok()) break;
    }
    if (!sink.ok()) { SetError(errorOut, L"写入快照时发生磁盘写入错误"); return false; }
    if (!sink.Close()) { SetError(errorOut, L"保存快照失败"); return false; }
    return true;
}

std::unique_ptr<ScanResult> LoadSnapshot(const std::wstring& path, std::wstring* errorOut) {
    FileSource src;
    if (!src.Open(path)) { SetError(errorOut, L"无法打开快照文件"); return std::unique_ptr<ScanResult>(); }
    Reader r(src);
    char magic[8];
    if (!src.Read(magic, 8) || memcmp(magic, kMagic, 8) != 0) { SetError(errorOut, L"不是 SbulkLens 快照文件"); return std::unique_ptr<ScanResult>(); }
    uint32_t ver = 0;
    if (!r.U32(ver) || ver != kVersion) { SetError(errorOut, L"快照版本不受支持"); return std::unique_ptr<ScanResult>(); }

    std::unique_ptr<ScanResult> res(new ScanResult());
    ScanOptions& opt = res->options;
    int32_t threads = 1;
    unsigned char allocU8 = 0;
    if (!r.I32(threads) || !r.U64(opt.maxNodes) || !r.U8(allocU8)) { SetError(errorOut, L"快照文件已损坏"); return std::unique_ptr<ScanResult>(); }
    opt.threads = threads;
    opt.collectAllocated = allocU8 != 0;
    uint32_t cnt = 0;
    if (!r.U32(cnt) || cnt > kMaxList) { SetError(errorOut, L"快照文件已损坏（选项列表）"); return std::unique_ptr<ScanResult>(); }
    for (uint32_t i = 0; i < cnt; ++i) {
        std::wstring s;
        if (!r.Str(s)) { SetError(errorOut, L"快照文件已损坏（选项字符串）"); return std::unique_ptr<ScanResult>(); }
        opt.excludeDirPatterns.push_back(s);
    }
    unsigned char completedByte = 0;
    if (!r.Str(res->virtualName) || !r.Str(res->logPath) || !r.U8(completedByte)) { SetError(errorOut, L"快照文件已损坏"); return std::unique_ptr<ScanResult>(); }

    ScanSummary& s = res->summary;
    if (!r.U64(s.logicalBytes) || !r.U64(s.allocatedBytes) || !r.U64(s.fileCount) || !r.U64(s.dirCount) ||
        !r.U64(s.errorCount) || !r.U64(s.accessErrorCount) || !r.U64(s.skippedReparse) || !r.U64(s.excludedDirs) ||
        !r.U64(s.aggregatedFiles) || !r.U64(s.aggregatedBytes) || !r.U64(s.nodes) || !r.U64(s.rootCount) ||
        !r.Dbl(s.elapsedSeconds) || !r.Dbl(s.bytesPerSecond)) { SetError(errorOut, L"快照文件已损坏（摘要）"); return std::unique_ptr<ScanResult>(); }
    unsigned char capU8 = 0, virtU8 = 0;
    if (!r.U8(capU8) || !r.U8(virtU8)) { SetError(errorOut, L"快照文件已损坏（摘要标记）"); return std::unique_ptr<ScanResult>(); }
    s.nodeCapReached = capU8 != 0;
    s.virtualRoot = virtU8 != 0;

    if (!r.U32(cnt) || cnt > kMaxList) { SetError(errorOut, L"快照文件已损坏（根列表）"); return std::unique_ptr<ScanResult>(); }
    for (uint32_t i = 0; i < cnt; ++i) {
        RootSpec rs;
        unsigned char d = 0;
        if (!r.Str(rs.path) || !r.U8(d)) { SetError(errorOut, L"快照文件已损坏（根）"); return std::unique_ptr<ScanResult>(); }
        rs.isDrive = d != 0;
        res->roots.push_back(rs);
    }
    if (!r.U32(cnt) || cnt > kMaxList) { SetError(errorOut, L"快照文件已损坏（卷列表）"); return std::unique_ptr<ScanResult>(); }
    for (uint32_t i = 0; i < cnt; ++i) {
        VolumeInfo v;
        if (!r.Str(v.rootPath) || !r.Str(v.label) || !r.Str(v.typeName) || !r.U64(v.totalBytes) || !r.U64(v.freeBytes) || !r.U32(v.driveType)) {
            SetError(errorOut, L"快照文件已损坏（卷）"); return std::unique_ptr<ScanResult>();
        }
        res->volumes.push_back(v);
    }
    if (!r.U32(cnt) || cnt > kMaxList) { SetError(errorOut, L"快照文件已损坏（错误列表）"); return std::unique_ptr<ScanResult>(); }
    for (uint32_t i = 0; i < cnt; ++i) {
        ScanError e;
        uint32_t code = 0;
        if (!r.Str(e.path) || !r.U32(code) || !r.Str(e.message) || !r.Str(e.context)) {
            SetError(errorOut, L"快照文件已损坏（错误条目）"); return std::unique_ptr<ScanResult>();
        }
        e.code = (DWORD)code;
        res->errors.push_back(e);
    }
    if (!r.U32(cnt) || cnt > 100000) { SetError(errorOut, L"快照文件已损坏（跳过样例）"); return std::unique_ptr<ScanResult>(); }
    for (uint32_t i = 0; i < cnt; ++i) { std::wstring x; if (!r.Str(x)) { SetError(errorOut, L"快照文件已损坏（跳过样例）"); return std::unique_ptr<ScanResult>(); } res->skippedSamples.push_back(x); }
    if (!r.U32(cnt) || cnt > 100000) { SetError(errorOut, L"快照文件已损坏（排除样例）"); return std::unique_ptr<ScanResult>(); }
    for (uint32_t i = 0; i < cnt; ++i) { std::wstring x; if (!r.Str(x)) { SetError(errorOut, L"快照文件已损坏（排除样例）"); return std::unique_ptr<ScanResult>(); } res->excludedSamples.push_back(x); }

    uint32_t nodeCount = 0;
    if (!r.U32(nodeCount) || nodeCount == 0 || nodeCount > kMaxNodes) { SetError(errorOut, L"快照文件已损坏（节点数量）"); return std::unique_ptr<ScanResult>(); }
    res->nodes.reserve(nodeCount);
    for (uint32_t i = 0; i < nodeCount; ++i) {
        Node n;
        uint32_t cc = 0, catVal = 0, attrsVal = 0, ftLow = 0, ftHigh = 0;
        if (!r.Str(n.name) || !r.Str(n.path) || !r.Str(n.ext) ||
            !r.U64(n.logicalSize) || !r.U64(n.allocatedSize) || !r.U64(n.fileCount) || !r.U64(n.dirCount) ||
            !r.U32(n.flags) || !r.I32(n.parent) || !r.U32(attrsVal) || !r.U32(catVal) ||
            !r.U32(ftLow) || !r.U32(ftHigh) || !r.U32(cc)) {
            SetError(errorOut, L"快照文件已损坏（节点）"); return std::unique_ptr<ScanResult>();
        }
        n.attributes = (DWORD)attrsVal;
        n.lastWrite.dwLowDateTime = (DWORD)ftLow;
        n.lastWrite.dwHighDateTime = (DWORD)ftHigh;
        if (catVal >= (uint32_t)CAT_COUNT) catVal = (uint32_t)CAT_OTHER;
        n.category = (FileCategory)catVal;
        if (cc > nodeCount) { SetError(errorOut, L"快照文件已损坏（子节点数量）"); return std::unique_ptr<ScanResult>(); }
        n.children.resize(cc);
        for (uint32_t k = 0; k < cc; ++k) {
            int32_t child = -1;
            if (!r.I32(child) || child < 0 || (uint32_t)child >= nodeCount) {
                SetError(errorOut, L"快照文件已损坏（子节点索引）"); return std::unique_ptr<ScanResult>();
            }
            n.children[k] = child;
        }
        // parent 只能是 -1 或指向更早的节点，防止坏文件造出倒序或环。
        if (n.parent < -1 || (n.parent >= 0 && (uint32_t)n.parent >= i)) {
            SetError(errorOut, L"快照文件已损坏（父节点索引）"); return std::unique_ptr<ScanResult>();
        }
        res->nodes.push_back(n);
    }
    // 加载成功的快照按已完成结果使用，保存的 completed 字节目前不参与判断。
    res->completed = true;
    if (!src.ok()) { SetError(errorOut, L"快照文件读取失败"); return std::unique_ptr<ScanResult>(); }
    return res;
}

} // namespace sr
