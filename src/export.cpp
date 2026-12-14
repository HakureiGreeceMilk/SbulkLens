// CSV/JSON 导出：视图导出沿当前 ViewTree，完整导出遍历整棵扫描树。
#include "export.h"
#include <cstdio>
#include <sstream>
#include <iomanip>
#include <vector>

namespace sr {

namespace {

std::string Num(u64 v) {
    char buf[32];
    snprintf(buf, 32, "%llu", (unsigned long long)v);
    return buf;
}

// 比例字段统一输出 0-100，保留 4 位小数，负值按 0 处理。
std::string NumPct(double ratio) {
    char buf[48];
    if (ratio < 0) ratio = 0;
    snprintf(buf, 48, "%.4f", ratio * 100.0);
    return buf;
}

// 按 UTF-8 字节逐个转义：引号、反斜杠和控制字符单独处理，多字节字符原样写出。
std::string JsonStr(const std::wstring& w) {
    std::string s = WideToUtf8(w);
    std::string out;
    out.reserve(s.size() + 16);
    out.push_back('"');
    for (size_t i = 0; i < s.size(); ++i) {
        unsigned char c = (unsigned char)s[i];
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    snprintf(buf, 8, "\\u%04x", (unsigned)c);
                    out += buf;
                } else out.push_back((char)c);
        }
    }
    out.push_back('"');
    return out;
}

// 只有含逗号、引号或换行的字段才加引号，字段内的引号写成两个。
std::string CsvField(const std::wstring& w) {
    std::string s = WideToUtf8(w);
    bool quote = false;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == ',' || s[i] == '"' || s[i] == '\r' || s[i] == '\n') { quote = true; break; }
    }
    if (!quote) return s;
    std::string out;
    out.push_back('"');
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '"') out.push_back('"');
        out.push_back(s[i]);
    }
    out.push_back('"');
    return out;
}

std::string BoolJson(bool b) { return b ? "true" : "false"; }

std::wstring TypeName(const Node& n) {
    if (n.isAggregated()) return L"聚合";
    if (n.isVirtual()) return L"虚拟根";
    if (n.isDirectory()) return L"目录";
    return L"文件";
}

std::string TypeJson(const Node& n) {
    if (n.isAggregated()) return "aggregate";
    if (n.isVirtual()) return "virtual";
    if (n.isDirectory()) return "directory";
    return "file";
}

void WriteSummaryJson(std::string& s, const ScanResult& scan) {
    const ScanSummary& sm = scan.summary;
    char buf[256];
    s += "{";
    s += "\"logicalBytes\":" + Num(sm.logicalBytes);
    s += ",\"allocatedBytes\":" + Num(sm.allocatedBytes);
    s += ",\"fileCount\":" + Num(sm.fileCount);
    s += ",\"dirCount\":" + Num(sm.dirCount);
    s += ",\"errorCount\":" + Num(sm.errorCount);
    s += ",\"accessErrorCount\":" + Num(sm.accessErrorCount);
    s += ",\"skippedReparse\":" + Num(sm.skippedReparse);
    s += ",\"excludedDirs\":" + Num(sm.excludedDirs);
    s += ",\"aggregatedFiles\":" + Num(sm.aggregatedFiles);
    s += ",\"aggregatedBytes\":" + Num(sm.aggregatedBytes);
    s += ",\"nodeCount\":" + Num(sm.nodes);
    s += ",\"rootCount\":" + Num(sm.rootCount);
    snprintf(buf, 256, ",\"elapsedSeconds\":%.4f", sm.elapsedSeconds); s += buf;
    snprintf(buf, 256, ",\"bytesPerSecond\":%.2f", sm.bytesPerSecond); s += buf;
    s += ",\"nodeCapReached\":" + BoolJson(sm.nodeCapReached);
    s += "}";
}

void WriteFilterJson(std::string& s, const FilterOptions& f) {
    s += "{";
    s += "\"active\":" + BoolJson(f.anyActive());
    s += ",\"description\":" + JsonStr(f.Describe());
    s += ",\"minFileSize\":" + Num(f.minFileSize);
    s += ",\"includeExt\":[";
    for (size_t i = 0; i < f.includeExt.size(); ++i) { if (i) s += ","; s += JsonStr(f.includeExt[i]); }
    s += "],\"excludeExt\":[";
    for (size_t i = 0; i < f.excludeExt.size(); ++i) { if (i) s += ","; s += JsonStr(f.excludeExt[i]); }
    s += "],\"showHidden\":" + BoolJson(f.showHidden);
    s += ",\"showSystem\":" + BoolJson(f.showSystem);
    s += ",\"fromDate\":" + JsonStr(FormatYmd(f.fromYmd));
    s += ",\"toDate\":" + JsonStr(FormatYmd(f.toYmd));
    s += "}";
}

// 显式栈做先序遍历，避免深目录树递归爆栈；parentSize 用于算占父级比例。
struct ExportFrame {
    int node;
    int depth;
    u64 parentSize;
    ExportFrame(int n, int d, u64 p) : node(n), depth(d), parentSize(p) {}
};

// CSV 带 UTF-8 BOM，Excel 打开中文路径不会乱码。
void WriteCsvHeader(FileSink& sink, bool view) {
    if (view) {
        sink.Write("\xEF\xBB\xBF");
        sink.Write("路径,名称,类型,扩展名,类别,大小(字节),逻辑大小(字节),占用空间(字节),文件数,子目录数,占父级比例,占视图根比例,最后修改时间,是否聚合,是否虚拟根\r\n");
    } else {
        sink.Write("\xEF\xBB\xBF");
        sink.Write("路径,名称,类型,扩展名,类别,大小(字节),逻辑大小(字节),占用空间(字节),文件数,子目录数,占父级比例,占扫描根比例,最后修改时间,是否聚合,是否虚拟根,属性\r\n");
    }
}

} // namespace

bool ExportViewCsv(const ScanResult& scan, const ViewTree& view, int rootView, const FilterOptions& filter,
                   bool useLogical, const std::wstring& path, std::wstring* errorOut) {
    // 视图已按过滤条件构建，CSV 导出不再重复应用 filter。
    (void)filter;
    if (view.nodes.empty() || rootView < 0 || rootView >= (int)view.nodes.size()) {
        if (errorOut) *errorOut = L"当前没有可导出的视图";
        return false;
    }
    FileSink sink;
    if (!sink.Open(path, false)) { if (errorOut) *errorOut = L"无法创建 CSV 文件（请检查路径与权限）"; return false; }
    WriteCsvHeader(sink, true);
    // 大小列和占父级/根比例按当前口径，逻辑大小与占用空间两列固定输出。
    u64 rootTotal = ViewNodeSize(view.nodes[(size_t)rootView], useLogical);
    std::vector<ExportFrame> stack;
    stack.push_back(ExportFrame(rootView, 0, rootTotal));
    while (!stack.empty()) {
        ExportFrame f = stack.back();
        stack.pop_back();
        const ViewNode& vn = view.nodes[(size_t)f.node];
        const Node* n = ViewSourceNode(view, scan, f.node);
        if (!n) continue;
        u64 size = ViewNodeSize(vn, useLogical);
        double pp = f.parentSize > 0 ? (double)size / (double)f.parentSize : 0.0;
        double pr = rootTotal > 0 ? (double)size / (double)rootTotal : 0.0;
        std::string line;
        line += CsvField(n->path); line += ",";
        line += CsvField(n->name); line += ",";
        line += CsvField(TypeName(*n)); line += ",";
        line += CsvField(n->ext); line += ",";
        line += CsvField(CategoryName(n->category)); line += ",";
        line += Num(size); line += ",";
        line += Num(vn.logicalSize); line += ",";
        line += Num(vn.allocatedSize); line += ",";
        line += Num(vn.fileCount); line += ",";
        line += Num(vn.dirCount); line += ",";
        line += NumPct(pp); line += ",";
        line += NumPct(pr); line += ",";
        line += CsvField(FileTimeToLocalIso(n->lastWrite)); line += ",";
        line += (n->isAggregated() ? "是" : "否"); line += ",";
        line += (n->isVirtual() ? "是" : "否"); line += "\r\n";
        sink.Write(line);
        // 子节点逆序压栈，保证先序输出。
        std::vector<int> kids;
        int c = vn.firstChild;
        while (c >= 0) { kids.push_back(c); c = view.nodes[(size_t)c].nextSibling; }
        for (int i = (int)kids.size() - 1; i >= 0; --i) stack.push_back(ExportFrame(kids[(size_t)i], f.depth + 1, size));
        if (!sink.ok()) break;
    }
    if (!sink.ok()) { if (errorOut) *errorOut = L"写入 CSV 文件失败"; return false; }
    sink.Close();
    return sink.ok();
}

bool ExportViewJson(const ScanResult& scan, const ViewTree& view, int rootView, const FilterOptions& filter,
                    bool useLogical, const std::wstring& path, std::wstring* errorOut) {
    if (view.nodes.empty() || rootView < 0 || rootView >= (int)view.nodes.size()) {
        if (errorOut) *errorOut = L"当前没有可导出的视图";
        return false;
    }
    FileSink sink;
    if (!sink.Open(path, false)) { if (errorOut) *errorOut = L"无法创建 JSON 文件（请检查路径与权限）"; return false; }
    const ViewNode& rv = view.nodes[(size_t)rootView];
    const Node* rn = ViewSourceNode(view, scan, rootView);
    u64 rootTotal = ViewNodeSize(rv, useLogical);
    // 头部一次拼好再写，节点随后逐条输出，避免整棵树再拼成一个大字符串。
    std::string header;
    header += "{\n";
    header += "  \"format\": \"sbulklens-view-v1\",\n";
    header += "  \"exportedAt\": " + JsonStr(FileTimeToLocalIso([]() { FILETIME ft; GetSystemTimeAsFileTime(&ft); return ft; }())) + ",\n";
    header += "  \"scope\": \"current-view\",\n";
    header += "  \"metric\": \"" + std::string(useLogical ? "logical" : "allocated") + "\",\n";
    header += "  \"filter\": "; WriteFilterJson(header, filter); header += ",\n";
    header += "  \"root\": {";
    if (rn) {
        header += "\"path\":" + JsonStr(rn->path);
        header += ",\"name\":" + JsonStr(rn->name);
        header += ",\"type\":" + JsonStr(TypeName(*rn));
        header += ",\"virtual\":" + BoolJson(rn->isVirtual());
    }
    header += ",\"size\":" + Num(rootTotal);
    header += ",\"fileCount\":" + Num(rv.fileCount);
    header += ",\"dirCount\":" + Num(rv.dirCount);
    header += "},\n";
    header += "  \"summary\": "; WriteSummaryJson(header, scan); header += ",\n";
    header += "  \"nodes\": [\n";
    sink.Write(header);

    std::vector<ExportFrame> stack;
    stack.push_back(ExportFrame(rootView, 0, rootTotal));
    bool first = true;
    while (!stack.empty()) {
        ExportFrame f = stack.back();
        stack.pop_back();
        const ViewNode& vn = view.nodes[(size_t)f.node];
        const Node* n = ViewSourceNode(view, scan, f.node);
        if (!n) continue;
        u64 size = ViewNodeSize(vn, useLogical);
        double pp = f.parentSize > 0 ? (double)size / (double)f.parentSize : 0.0;
        double pr = rootTotal > 0 ? (double)size / (double)rootTotal : 0.0;
        std::string line;
        if (!first) line += ",\n";
        first = false;
        line += "    {\"path\":" + JsonStr(n->path);
        line += ",\"name\":" + JsonStr(n->name);
        line += ",\"type\":" + JsonStr(TypeName(*n));
        line += ",\"typeCode\":\"" + TypeJson(*n) + "\"";
        line += ",\"extension\":" + JsonStr(n->ext);
        line += ",\"category\":" + JsonStr(CategoryName(n->category));
        line += ",\"logicalSize\":" + Num(vn.logicalSize);
        line += ",\"allocatedSize\":" + Num(vn.allocatedSize);
        line += ",\"size\":" + Num(size);
        line += ",\"fileCount\":" + Num(vn.fileCount);
        line += ",\"dirCount\":" + Num(vn.dirCount);
        line += ",\"depth\":" + Num((u64)f.depth);
        line += ",\"percentOfParent\":" + NumPct(pp);
        line += ",\"percentOfRoot\":" + NumPct(pr);
        line += ",\"lastModified\":" + JsonStr(FileTimeToLocalIso(n->lastWrite));
        line += ",\"aggregated\":" + BoolJson(n->isAggregated());
        line += ",\"virtual\":" + BoolJson(n->isVirtual());
        line += "}";
        sink.Write(line);
        std::vector<int> kids;
        int c = vn.firstChild;
        while (c >= 0) { kids.push_back(c); c = view.nodes[(size_t)c].nextSibling; }
        for (int i = (int)kids.size() - 1; i >= 0; --i) stack.push_back(ExportFrame(kids[(size_t)i], f.depth + 1, size));
        if (!sink.ok()) break;
    }
    sink.Write("\n  ]\n}\n");
    if (!sink.ok()) { if (errorOut) *errorOut = L"写入 JSON 文件失败"; return false; }
    sink.Close();
    return sink.ok();
}

bool ExportFullCsv(const ScanResult& scan, bool useLogical, const std::wstring& path, std::wstring* errorOut) {
    // 完整 CSV 固定按逻辑大小算占比，大小列与逻辑大小列相同；占用空间另列输出。
    (void)useLogical;
    if (scan.nodes.empty()) { if (errorOut) *errorOut = L"没有可导出的扫描结果"; return false; }
    FileSink sink;
    if (!sink.Open(path, false)) { if (errorOut) *errorOut = L"无法创建 CSV 文件（请检查路径与权限）"; return false; }
    WriteCsvHeader(sink, false);
    u64 rootTotal = scan.nodes[0].logicalSize;
    struct SFrame { int idx; u64 parentSize; };
    std::vector<SFrame> stack;
    SFrame rf; rf.idx = 0; rf.parentSize = rootTotal; stack.push_back(rf);
    while (!stack.empty()) {
        SFrame f = stack.back(); stack.pop_back();
        const Node& n = scan.nodes[(size_t)f.idx];
        if (n.isDeleted()) continue;
        double pp = f.parentSize > 0 ? (double)n.logicalSize / (double)f.parentSize : 0.0;
        double pr = rootTotal > 0 ? (double)n.logicalSize / (double)rootTotal : 0.0;
        std::string line;
        line += CsvField(n.path); line += ",";
        line += CsvField(n.name); line += ",";
        line += CsvField(TypeName(n)); line += ",";
        line += CsvField(n.ext); line += ",";
        line += CsvField(CategoryName(n.category)); line += ",";
        line += Num(n.logicalSize); line += ",";
        line += Num(n.logicalSize); line += ",";
        line += Num(n.allocatedSize); line += ",";
        line += Num(n.fileCount); line += ",";
        line += Num(n.dirCount); line += ",";
        line += NumPct(pp); line += ",";
        line += NumPct(pr); line += ",";
        line += CsvField(FileTimeToLocalIso(n.lastWrite)); line += ",";
        line += (n.isAggregated() ? "是" : "否"); line += ",";
        line += (n.isVirtual() ? "是" : "否"); line += ",";
        char attrs[32];
        snprintf(attrs, 32, "0x%08lX", (unsigned long)n.attributes);
        line += attrs;
        line += "\r\n";
        sink.Write(line);
        const std::vector<int>& kids = n.children;
        for (int i = (int)kids.size() - 1; i >= 0; --i) {
            int c = kids[(size_t)i];
            if (c > 0 && c < (int)scan.nodes.size()) {
                SFrame cf; cf.idx = c; cf.parentSize = n.logicalSize; stack.push_back(cf);
            }
        }
        if (!sink.ok()) break;
    }
    if (!sink.ok()) { if (errorOut) *errorOut = L"写入 CSV 文件失败"; return false; }
    sink.Close();
    return sink.ok();
}

bool ExportFullJson(const ScanResult& scan, bool useLogical, const std::wstring& path, std::wstring* errorOut) {
    if (scan.nodes.empty()) { if (errorOut) *errorOut = L"没有可导出的扫描结果"; return false; }
    FileSink sink;
    if (!sink.Open(path, false)) { if (errorOut) *errorOut = L"无法创建 JSON 文件（请检查路径与权限）"; return false; }
    u64 rootTotal = scan.nodes[0].logicalSize;
    std::string header;
    header += "{\n";
    header += "  \"format\": \"sbulklens-scan-v1\",\n";
    header += "  \"exportedAt\": " + JsonStr(FileTimeToLocalIso([]() { FILETIME ft; GetSystemTimeAsFileTime(&ft); return ft; }())) + ",\n";
    header += "  \"scope\": \"full-scan\",\n";
    header += "  \"metric\": \"" + std::string(useLogical ? "logical" : "allocated") + "\",\n";
    header += "  \"summary\": "; WriteSummaryJson(header, scan); header += ",\n";
    header += "  \"nodes\": [\n";
    sink.Write(header);
    struct SFrame { int idx; u64 parentSize; int depth; };
    std::vector<SFrame> stack;
    SFrame rf; rf.idx = 0; rf.parentSize = rootTotal; rf.depth = 0; stack.push_back(rf);
    bool first = true;
    while (!stack.empty()) {
        SFrame f = stack.back(); stack.pop_back();
        const Node& n = scan.nodes[(size_t)f.idx];
        if (n.isDeleted()) continue;
        u64 metricSize = NodeSizeForMetric(n, useLogical);
        double pp = f.parentSize > 0 ? (double)metricSize / (double)f.parentSize : 0.0;
        double pr = rootTotal > 0 ? (double)metricSize / (double)rootTotal : 0.0;
        std::string line;
        if (!first) line += ",\n";
        first = false;
        line += "    {\"path\":" + JsonStr(n.path);
        line += ",\"name\":" + JsonStr(n.name);
        line += ",\"type\":" + JsonStr(TypeName(n));
        line += ",\"typeCode\":\"" + TypeJson(n) + "\"";
        line += ",\"extension\":" + JsonStr(n.ext);
        line += ",\"category\":" + JsonStr(CategoryName(n.category));
        line += ",\"logicalSize\":" + Num(n.logicalSize);
        line += ",\"allocatedSize\":" + Num(n.allocatedSize);
        line += ",\"size\":" + Num(metricSize);
        line += ",\"fileCount\":" + Num(n.fileCount);
        line += ",\"dirCount\":" + Num(n.dirCount);
        line += ",\"depth\":" + Num((u64)f.depth);
        line += ",\"percentOfParent\":" + NumPct(pp);
        line += ",\"percentOfRoot\":" + NumPct(pr);
        line += ",\"lastModified\":" + JsonStr(FileTimeToLocalIso(n.lastWrite));
        line += ",\"aggregated\":" + BoolJson(n.isAggregated());
        line += ",\"virtual\":" + BoolJson(n.isVirtual());
        line += ",\"error\":" + BoolJson(n.isError());
        line += "}";
        sink.Write(line);
        const std::vector<int>& kids = n.children;
        for (int i = (int)kids.size() - 1; i >= 0; --i) {
            int c = kids[(size_t)i];
            if (c > 0 && c < (int)scan.nodes.size()) {
                SFrame cf; cf.idx = c; cf.parentSize = n.isDirectory() ? metricSize : 0; cf.depth = f.depth + 1; stack.push_back(cf);
            }
        }
        if (!sink.ok()) break;
    }
    sink.Write("\n  ]\n}\n");
    if (!sink.ok()) { if (errorOut) *errorOut = L"写入 JSON 文件失败"; return false; }
    sink.Close();
    return sink.ok();
}

} // namespace sr
