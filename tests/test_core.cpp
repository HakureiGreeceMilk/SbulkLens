// SbulkLens core tests. Pure console executable; links the same core as the GUI.
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#include "../src/util.h"
#include "../src/model.h"
#include "../src/scanner.h"
#include "../src/filter.h"
#include "../src/treemap.h"
#include "../src/render.h"
#include "../src/export.h"
#include "../src/snapshot.h"

#include <cstdio>
#include <cstdarg>
#include <vector>
#include <string>
#include <chrono>
#include <thread>
#include <algorithm>
#include <memory>
#include <aclapi.h>
#include <sddl.h>

using namespace sr;

static int g_pass = 0;
static int g_fail = 0;
static int g_skip = 0;

static void Check(bool ok, const char* what) {
    if (ok) { ++g_pass; printf("  [PASS] %s\n", what); }
    else { ++g_fail; printf("  [FAIL] %s\n", what); }
    fflush(stdout);
}
static void Skip(const char* what) {
    ++g_skip; printf("  [SKIP] %s\n", what); fflush(stdout);
}
static void Section(const char* name) { printf("\n== %s ==\n", name); fflush(stdout); }

static double MsSince(std::chrono::steady_clock::time_point t0) {
    return std::chrono::duration_cast<std::chrono::duration<double, std::milli> >(std::chrono::steady_clock::now() - t0).count();
}

static bool FileExistsW(const std::wstring& p) {
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES;
}
static bool IsDirW(const std::wstring& p) {
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}
static bool IsReparseW(const std::wstring& p) {
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_REPARSE_POINT);
}

static bool CreateDirSingle(const std::wstring& dir) {
    if (CreateDirectoryW(dir.c_str(), NULL)) return true;
    return GetLastError() == ERROR_ALREADY_EXISTS && IsDirW(dir);
}

static bool CreateDirTree(const std::wstring& path) {
    std::wstring p = path;
    if (p.size() >= 4 && p.compare(0, 4, L"\\\\?\\") == 0) {
        // create step by step from the drive root
        if (p.size() > 7) {
            std::wstring cur = p.substr(0, 7);
            if (!cur.empty() && cur[cur.size() - 1] != L'\\') { /* not a drive */ }
            for (size_t i = 7; i <= p.size(); ++i) {
                if (i == p.size() || p[i] == L'\\') {
                    if (i > cur.size()) {
                        cur = p.substr(0, i);
                        if (!CreateDirSingle(cur)) return false;
                    }
                }
            }
            return IsDirW(p);
        }
    }
    std::wstring cur;
    for (size_t i = 0; i <= p.size(); ++i) {
        if (i == p.size() || p[i] == L'\\') {
            if (i == 2 && p.size() > 2 && p[1] == L':') { cur = p.substr(0, 3); i = 2; continue; }
            if (i > cur.size()) cur = p.substr(0, i);
            if (!cur.empty() && !CreateDirSingle(cur)) return false;
        }
    }
    return IsDirW(p);
}

static bool WriteBytesToFile(const std::wstring& path, u64 size, unsigned char fill = 0x5A) {
    std::wstring parent = ParentPath(path);
    if (!parent.empty() && !IsDirW(parent)) {
        if (!CreateDirTree(parent)) return false;
    }
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    std::vector<unsigned char> buf(64 * 1024, fill);
    u64 left = size;
    bool ok = true;
    while (left > 0) {
        DWORD chunk = (DWORD)std::min<u64>(left, (u64)buf.size());
        DWORD wrote = 0;
        if (!WriteFile(h, &buf[0], chunk, &wrote, NULL) || wrote != chunk) { ok = false; break; }
        left -= wrote;
    }
    CloseHandle(h);
    return ok;
}

static std::string ReadAllText(const std::wstring& path, u64* sizeOut = NULL) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return std::string();
    LARGE_INTEGER li;
    std::string out;
    if (GetFileSizeEx(h, &li) && li.QuadPart >= 0) {
        out.resize((size_t)li.QuadPart);
        DWORD got = 0;
        if (!out.empty() && (!ReadFile(h, &out[0], (DWORD)out.size(), &got, NULL))) { CloseHandle(h); return std::string(); }
        out.resize(got);
        if (sizeOut) *sizeOut = got;
    }
    CloseHandle(h);
    return out;
}

static bool DeleteTreeRaw(const std::wstring& path) {
    DWORD attrs = GetFileAttributesW(path.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES) return true;
    if (attrs & FILE_ATTRIBUTE_REPARSE_POINT) {
        // Never recurse into junctions or symlinks.
        if (attrs & FILE_ATTRIBUTE_DIRECTORY) return RemoveDirectoryW(path.c_str()) != FALSE;
        SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_NORMAL);
        return DeleteFileW(path.c_str()) != FALSE;
    }
    if (attrs & FILE_ATTRIBUTE_DIRECTORY) {
        SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_NORMAL);
        std::wstring pattern = path;
        if (pattern.empty() || pattern[pattern.size() - 1] != L'\\') pattern += L'\\';
        pattern += L"*";
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
                std::wstring child = path;
                if (child[child.size() - 1] != L'\\') child += L'\\';
                child += fd.cFileName;
                DeleteTreeRaw(child);
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
        return RemoveDirectoryW(path.c_str()) != FALSE;
    }
    SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_NORMAL);
    return DeleteFileW(path.c_str()) != FALSE;
}

static void DeleteTree(const std::wstring& path) {
    DeleteTreeRaw(ToExtendedPath(path));
}

static bool CreateJunction(const std::wstring& link, const std::wstring& target) {
    std::wstring cmd = L"cmd.exe /c mklink /J \"" + link + L"\" \"" + target + L"\"";
    std::vector<wchar_t> cmdline(cmd.begin(), cmd.end());
    cmdline.push_back(0);
    STARTUPINFOW si;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi;
    ZeroMemory(&pi, sizeof(pi));
    BOOL ok = CreateProcessW(NULL, &cmdline[0], NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi);
    if (!ok) return false;
    WaitForSingleObject(pi.hProcess, 15000);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return code == 0 && IsReparseW(link);
}

static bool SetDirAcl(const std::wstring& dir, bool denyList, std::wstring* errOut = NULL) {
    const wchar_t* sddl = denyList ? L"D:P(D;OICI;0x1;;;WD)" : L"D:P(A;OICI;FA;;;WD)";
    PSECURITY_DESCRIPTOR sd = NULL;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &sd, NULL)) {
        if (errOut) { wchar_t b[64]; swprintf(b, 64, L"sddl error %lu", GetLastError()); *errOut = b; }
        return false;
    }
    BOOL present = FALSE, defaulted = FALSE;
    PACL dacl = NULL;
    if (!GetSecurityDescriptorDacl(sd, &present, &dacl, &defaulted)) { LocalFree(sd); return false; }
    DWORD rc = SetNamedSecurityInfoW((LPWSTR)dir.c_str(), SE_FILE_OBJECT,
        DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, NULL, NULL, dacl, NULL);
    LocalFree(sd);
    if (rc != ERROR_SUCCESS) {
        if (errOut) { wchar_t b[64]; swprintf(b, 64, L"SetNamedSecurityInfo error %lu", rc); *errOut = b; }
        return false;
    }
    return true;
}

static int FindNode(const ScanResult& r, const std::wstring& name) {
    for (size_t i = 0; i < r.nodes.size(); ++i) if (r.nodes[i].name == name) return (int)i;
    return -1;
}

static bool ScanSync(Scanner& sc, const ScanRequest& req, std::unique_ptr<ScanResult>& out, std::wstring* errOut, double* secondsOut = NULL) {
    std::wstring err;
    std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
    if (!sc.Start(req, &err)) { if (errOut) *errOut = err; return false; }
    sc.Wait();
    if (secondsOut) *secondsOut = MsSince(t0) / 1000.0;
    ScanState st = sc.State();
    if (st != ScanState::Completed) {
        if (errOut) *errOut = L"state=" + FormatCount((u64)st) + L" " + sc.FailureMessage();
        return false;
    }
    out = sc.TakeResult();
    if (!out) { if (errOut) *errOut = L"no result"; return false; }
    return true;
}

static ScanRequest MakeRequest(const std::wstring& root, const std::wstring& logDir, int threads = 3) {
    ScanRequest req;
    req.roots.push_back(RootSpec(root, false));
    req.options.threads = threads;
    req.options.maxNodes = 500000;
    req.options.collectAllocated = true;
    req.logDirectory = logDir;
    req.virtualName = L"测试虚拟根";
    return req;
}

static void TestSquarify() {
    Section("squarify layout proportions");
    std::vector<double> vals;
    vals.push_back(6); vals.push_back(6); vals.push_back(4); vals.push_back(3); vals.push_back(2); vals.push_back(1);
    RectF bounds(0, 0, 600, 400);
    std::vector<RectF> rects = SquarifyValues(vals, bounds);
    double total = 0; for (size_t i = 0; i < vals.size(); ++i) total += vals[i];
    bool inside = true, positive = true, ratioOk = true, overlap = false;
    double areaSum = 0;
    for (size_t i = 0; i < rects.size(); ++i) {
        const RectF& r = rects[i];
        if (r.w <= 0 || r.h <= 0) positive = false;
        if (r.x < -0.05f || r.y < -0.05f || r.x + r.w > bounds.w + 0.1f || r.y + r.h > bounds.h + 0.1f) inside = false;
        areaSum += r.area();
        double expected = bounds.area() * vals[i] / total;
        if (expected > 0 && (r.area() < expected * 0.98 || r.area() > expected * 1.02)) ratioOk = false;
        for (size_t j = i + 1; j < rects.size(); ++j) {
            const RectF& q = rects[j];
            float ix = std::max(0.0f, std::min(r.x + r.w, q.x + q.w) - std::max(r.x, q.x));
            float iy = std::max(0.0f, std::min(r.y + r.h, q.y + q.h) - std::max(r.y, q.y));
            if (ix > 0.05f && iy > 0.05f) overlap = true;
        }
    }
    Check(positive, "all non-zero values get positive rectangles");
    Check(inside, "all rectangles stay inside bounds");
    Check(!overlap, "no rectangles overlap");
    Check(ratioOk, "rectangle areas match value proportions within 2%");
    Check(std::fabs(areaSum - bounds.area()) < bounds.area() * 0.005, "rectangles cover the whole bounds");
    std::vector<double> vals2; vals2.push_back(1); vals2.push_back(2); vals2.push_back(3); vals2.push_back(4);
    std::vector<RectF> r2 = SquarifyValues(vals2, RectF(0, 0, 300, 200));
    double sum2 = 0, e2 = 1000.0 * 0; (void)e2;
    for (size_t i = 0; i < r2.size(); ++i) sum2 += r2[i].area();
    Check(std::fabs(sum2 - 60000.0) < 300.0, "second layout covers bounds");
    std::vector<double> zero; zero.push_back(0); zero.push_back(0);
    std::vector<RectF> rz = SquarifyValues(zero, RectF(0, 0, 100, 100));
    Check(rz.size() == 2 && rz[0].area() == 0 && rz[1].area() == 0, "zero-size values do not produce layout");
}

static void TestDrives() {
    Section("drive enumeration (whole-disk entry)");
    std::vector<DriveInfo> drives = EnumerateDrives();
    Check(!drives.empty(), "at least one local/removable drive enumerated");
    std::wstring sys = SystemDrive();
    Check(sys.size() == 3 && sys[1] == L':' && sys[2] == L'\\', "system drive root is a drive root (X:\\)");
    bool foundSys = false, anyReady = false;
    for (size_t i = 0; i < drives.size(); ++i) {
        if (ToLower(drives[i].root) == ToLower(sys)) foundSys = true;
        if (drives[i].ready) anyReady = true;
        if (drives[i].volume.totalBytes == 0) {
            // capacity may legitimately be 0 for an empty removable drive
        }
    }
    Check(foundSys, "system drive appears in enumerated drive list");
    Check(anyReady, "at least one ready drive with capacity info exists");
}

static void TestTreeScanAndViews(const std::wstring& base, const std::wstring& logDir) {
    Section("scan known tree, aggregation, exclusion, filters, scene");
    std::wstring tree1 = JoinPath(base, L"tree1");
    CreateDirTree(tree1 + L"\\sub\\nested");
    CreateDirTree(tree1 + L"\\empty");
    CreateDirTree(tree1 + L"\\skip\\node_modules");
    Check(WriteBytesToFile(tree1 + L"\\a.txt", 1000, 'a'), "create a.txt");
    Check(WriteBytesToFile(tree1 + L"\\movie.mp4", 5000, 'v'), "create movie.mp4");
    Check(WriteBytesToFile(tree1 + L"\\photo.png", 2500, 'p'), "create photo.png");
    Check(WriteBytesToFile(tree1 + L"\\hidden.txt", 700, 'h'), "create hidden.txt");
    Check(WriteBytesToFile(tree1 + L"\\system.sys", 400, 's'), "create system.sys");
    Check(WriteBytesToFile(tree1 + L"\\zero.dat", 0), "create zero.dat");
    Check(WriteBytesToFile(tree1 + L"\\sub\\b.bin", 1500, 'b'), "create sub/b.bin");
    Check(WriteBytesToFile(tree1 + L"\\sub\\nested\\c.bin", 300, 'c'), "create c.bin");
    Check(WriteBytesToFile(tree1 + L"\\skip\\node_modules\\pkg.js", 1000, 'j'), "create pkg.js");
    SetFileAttributesW((tree1 + L"\\hidden.txt").c_str(), FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_ARCHIVE);
    SetFileAttributesW((tree1 + L"\\system.sys").c_str(), FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_ARCHIVE);

    Scanner sc;
    ScanRequest req = MakeRequest(tree1, logDir, 3);
    std::unique_ptr<ScanResult> res;
    std::wstring err;
    double elapsed = 0;
    bool ok = ScanSync(sc, req, res, &err, &elapsed);
    Check(ok, "tree scan completes");
    if (!ok) { printf("    scan error: %ls\n", err.c_str()); return; }
    const ScanResult& r = *res;
    Check(r.nodes.size() == 15, "node count == 15 (6 dirs incl. root + 9 files)");
    Check(r.summary.fileCount == 9, "total file count == 9");
    Check(r.summary.dirCount == 6, "total directory count == 6");
    Check(r.summary.logicalBytes == 12400, "logical bytes == 12400");
    Check(r.summary.allocatedBytes > 0, "allocated size was collected");
    Check(r.summary.errorCount == 0, "no errors in clean tree");
    Check(r.summary.virtualRoot == false, "single-root scan has real root node");
    Check(r.roots.size() == 1 && r.summary.rootCount == 1, "one scan root recorded");
    Check(!r.summary.nodeCapReached, "node cap not reached on tiny tree");
    Check(r.nodes[0].path == NormalizePath(tree1), "root path normalized");
    int mv = FindNode(r, L"movie.mp4");
    Check(mv >= 0 && r.nodes[(size_t)mv].logicalSize == 5000, "movie.mp4 size == 5000");
    Check(mv >= 0 && r.nodes[(size_t)mv].category == CAT_VIDEO, "movie.mp4 classified as video");
    Check(mv >= 0 && r.nodes[(size_t)mv].parent == 0, "movie.mp4 parent is root");
    int sy = FindNode(r, L"system.sys");
    Check(sy >= 0 && r.nodes[(size_t)sy].category == CAT_SYSTEM, "system.sys classified as system");
    int sub = FindNode(r, L"sub");
    Check(sub >= 0 && r.nodes[(size_t)sub].logicalSize == 1800 && r.nodes[(size_t)sub].fileCount == 2, "sub folder aggregate == 1800 / 2 files");
    Check(!r.logPath.empty() && FileExistsW(r.logPath), "scan log file written");
    std::string logText = ReadAllText(r.logPath);
    Check(logText.find("SbulkLens") != std::string::npos && logText.find("12,400") != std::string::npos, "log contains app name and byte total");
    Check(elapsed < 10.0, "small tree scan takes well under 10 seconds");

    // Exclude directory scan
    ScanRequest reqEx = MakeRequest(tree1, logDir, 3);
    reqEx.options.excludeDirPatterns.push_back(L"node_modules");
    std::unique_ptr<ScanResult> resEx;
    bool okEx = ScanSync(sc, reqEx, resEx, &err);
    Check(okEx, "scan with excluded directory completes");
    if (okEx) {
        Check(resEx->summary.logicalBytes == 11400, "excluded dir bytes removed (11400)");
        Check(resEx->summary.fileCount == 8, "excluded dir file count removed (8)");
        Check(resEx->summary.dirCount == 5, "excluded dir itself not created (5 dirs)");
        Check(resEx->summary.excludedDirs == 1, "excludedDirs stat == 1");
        Check(FindNode(*resEx, L"node_modules") < 0, "node_modules node absent");
    }

    // Filter views
    FilterOptions fBin;
    fBin.includeExt = NormalizeExtensionList(L"bin; BIN");
    Check(fBin.includeExt.size() == 1 && fBin.includeExt[0] == L"bin", "extension list normalized/deduplicated");
    ViewTree vBin;
    BuildViewTree(r, fBin, true, vBin);
    Check(!vBin.nodes.empty(), "filtered view built");
    if (!vBin.nodes.empty()) {
        Check(vBin.nodes[0].logicalSize == 1800 && vBin.nodes[0].fileCount == 2, "include bin => 1800 bytes / 2 files");
        Check(vBin.nodes[0].dirCount == 3, "include bin keeps root, sub, nested only (3 dirs)");
        Check(vBin.nodes.size() == 5, "include bin view has 5 nodes");
    }

    FilterOptions fMin;
    fMin.minFileSize = 1200;
    ViewTree vMin;
    BuildViewTree(r, fMin, true, vMin);
    Check(!vMin.nodes.empty() && vMin.nodes[0].logicalSize == 9000 && vMin.nodes[0].fileCount == 3, "min size 1200 => 9000 bytes / 3 files");
    Check(!vMin.nodes.empty() && vMin.nodes[0].dirCount == 2, "min size keeps 2 dirs");

    FilterOptions fVis;
    fVis.showHidden = false;
    fVis.showSystem = false;
    ViewTree vVis;
    BuildViewTree(r, fVis, true, vVis);
    Check(!vVis.nodes.empty() && vVis.nodes[0].logicalSize == 11300 && vVis.nodes[0].fileCount == 7, "hide hidden+system files => 11300 / 7");
    Check(!vVis.nodes.empty() && vVis.nodes[0].dirCount == 6, "visibility filter keeps dirs");

    FilterOptions fDate;
    fDate.fromYmd = ParseYmd(L"2020-01-01");
    fDate.toYmd = ParseYmd(L"2099-12-31");
    ViewTree vDate;
    BuildViewTree(r, fDate, true, vDate);
    Check(!vDate.nodes.empty() && vDate.nodes[0].logicalSize == 12400 && vDate.nodes[0].fileCount == 9, "wide date range keeps all files");
    FilterOptions fOld;
    fOld.fromYmd = ParseYmd(L"2000-01-01");
    fOld.toYmd = ParseYmd(L"2000-01-02");
    ViewTree vOld;
    BuildViewTree(r, fOld, true, vOld);
    Check(!vOld.nodes.empty() && vOld.nodes[0].logicalSize == 0 && vOld.nodes[0].fileCount == 0 && vOld.nodes.size() == 1, "date range with no matches => root only, 0 bytes");

    std::vector<int> top = TopViewItems(vBin, r, 0, true, 3);
    Check(top.size() == 2 && ViewNodeSize(vBin.nodes[(size_t)top[0]], true) == 1500, "top items sorted and capped");

    // Scene
    ViewTree vAll;
    BuildViewTree(r, FilterOptions(), true, vAll);
    TreemapScene scene;
    SceneOptions so;
    so.useLogical = true;
    so.scale = 1.0f;
    RectF sb(0, 0, 900, 600);
    BuildTreemapScene(vAll, 0, sb, so, scene);
    Check(!scene.items.empty(), "scene contains rectangles");
    bool expandedFound = false;
    for (size_t i = 0; i < scene.items.size(); ++i) if (scene.items[i].expanded) expandedFound = true;
    Check(expandedFound, "nested directory expanded in scene");
    double topArea = 0;
    for (size_t i = 0; i < scene.items.size(); ++i) if (scene.items[i].depth == 0) topArea += scene.items[i].rect.area();
    Check(std::fabs(topArea - sb.area()) < sb.area() * 0.03, "top-level rectangles cover the treemap");
    int anyHit = HitTestScene(scene, 450, 300);
    Check(anyHit >= 0, "hit-test finds an item at the center");
    int nestedLeaf = -1;
    for (size_t i = 0; i < scene.items.size(); ++i) {
        if (scene.items[i].depth > 0 && !scene.items[i].expanded) { nestedLeaf = (int)i; break; }
    }
    Check(nestedLeaf >= 0, "scene contains a nested leaf rectangle");
    if (nestedLeaf >= 0) {
        const TreemapItem& leaf = scene.items[(size_t)nestedLeaf];
        int h = HitTestScene(scene, leaf.rect.x + leaf.rect.w * 0.5f, leaf.rect.y + leaf.rect.h * 0.5f);
        Check(h == nestedLeaf, "hit-testing a nested leaf returns that exact item");
    }
    Check(!scene.items.empty() && scene.items[0].synthetic == false && ViewNodeName(vAll, r, scene.items[0].viewIndex) == L"movie.mp4",
          "largest top-level child (movie.mp4) is laid out first");

    // remove subtree model helper (in-memory only; no filesystem delete)
    {
        ScanResult copy = r;
        int pi = FindNode(copy, L"photo.png");
        bool removed = pi > 0 && RemoveSourceSubtree(copy, pi);
        Check(removed && copy.summary.logicalBytes == 9900 && copy.summary.fileCount == 8, "model subtree removal updates totals");
        Check(copy.summary.dirCount == 6, "removing a file keeps directory count");
        const Node& pr = copy.nodes[0];
        bool childGone = true;
        for (size_t i = 0; i < pr.children.size(); ++i) if (pr.children[i] == pi) childGone = false;
        Check(childGone, "removed node detached from parent");
    }

    // Node cap test tree
    std::wstring capTree = JoinPath(base, L"tree_cap");
    CreateDirTree(capTree);
    for (int i = 0; i < 1500; ++i) {
        wchar_t name[64];
        swprintf(name, 64, L"f%04d.bin", i);
        if (!WriteBytesToFile(JoinPath(capTree, name), 100, 0x33)) { Check(false, "create cap test file"); break; }
    }
    ScanRequest reqCap = MakeRequest(capTree, logDir, 4);
    reqCap.options.maxNodes = 1000;
    std::unique_ptr<ScanResult> resCap;
    bool okCap = ScanSync(sc, reqCap, resCap, &err);
    Check(okCap, "node cap scan completes");
    if (okCap) {
        Check(resCap->summary.nodeCapReached, "node cap marked reached");
        Check(resCap->summary.fileCount == 1500, "all 1500 files still counted after aggregation");
        Check(resCap->summary.logicalBytes == 150000, "all 150000 bytes still counted after aggregation");
        Check(resCap->summary.aggregatedFiles == 501, "501 files aggregated into synthetic node");
        Check(resCap->summary.nodes <= 1001 + 1, "final node count stays near cap (+ synthetic)");
        bool synFound = false;
        for (size_t i = 0; i < resCap->nodes.size(); ++i) {
            if (resCap->nodes[i].isAggregated()) {
                synFound = true;
                Check(resCap->nodes[i].fileCount == 501, "synthetic aggregate file count == 501");
                Check(resCap->nodes[i].logicalSize == 50100, "synthetic aggregate size == 50100");
            }
        }
        Check(synFound, "synthetic aggregated node present");
    }
    // Default unlimited node mode (maxNodes == 0) must not aggregate anything.
    {
        ScanRequest reqUnlimited = MakeRequest(capTree, logDir, 4);
        reqUnlimited.options.maxNodes = 0;
        std::unique_ptr<ScanResult> resUnlimited;
        bool okUnlimited = ScanSync(sc, reqUnlimited, resUnlimited, &err);
        Check(okUnlimited, "unlimited-node scan completes");
        if (okUnlimited) {
            Check(!resUnlimited->summary.nodeCapReached, "unlimited node mode does not mark node cap");
            Check(resUnlimited->summary.aggregatedFiles == 0, "unlimited node mode aggregates no files");
            Check(resUnlimited->summary.nodes == 1501, "unlimited node mode keeps root + all 1500 file nodes");
            Check(resUnlimited->summary.fileCount == 1500 && resUnlimited->summary.logicalBytes == 150000, "unlimited node mode totals are correct");
            bool anyAgg = false;
            for (size_t i = 0; i < resUnlimited->nodes.size(); ++i) if (resUnlimited->nodes[i].isAggregated()) anyAgg = true;
            Check(!anyAgg, "unlimited node mode contains no synthetic aggregate nodes");
        }
    }

    // Exports
    Section("exports (CSV / JSON / PNG) and snapshot round-trip");
    TreemapScene binScene;
    BuildTreemapScene(vBin, 0, RectF(0, 0, 800, 500), so, binScene);
    std::wstring outDir = JoinPath(base, L"out");
    CreateDirTree(outDir);
    std::wstring errE;
    Check(ExportViewCsv(r, vBin, 0, fBin, true, JoinPath(outDir, L"view.csv"), &errE), "export filtered view CSV succeeds");
    Check(ExportViewJson(r, vBin, 0, fBin, true, JoinPath(outDir, L"view.json"), &errE), "export filtered view JSON succeeds");
    Check(ExportFullCsv(r, true, JoinPath(outDir, L"full.csv"), &errE), "export full scan CSV succeeds");
    Check(ExportFullJson(r, true, JoinPath(outDir, L"full.json"), &errE), "export full scan JSON succeeds");
    Check(ExportTreemapPng(binScene, vBin, r, true, 1.0f, JoinPath(outDir, L"view.png"), &errE), "export treemap PNG succeeds");
    if (!errE.empty()) printf("    export error: %ls\n", errE.c_str());
    std::string csv = ReadAllText(JoinPath(outDir, L"view.csv"));
    Check(csv.size() > 3 && (unsigned char)csv[0] == 0xEF && (unsigned char)csv[1] == 0xBB && (unsigned char)csv[2] == 0xBF, "CSV has UTF-8 BOM");
    Check(csv.find("b.bin") != std::string::npos && csv.find("\xE8\xB7\xAF\xE5\xBE\x84") != std::string::npos, "CSV contains b.bin and Chinese path header");
    Check(csv.find("percent") == std::string::npos && csv.find("占父级比例") != std::string::npos, "CSV contains parent-percent column");
    std::string json = ReadAllText(JoinPath(outDir, L"view.json"));
    Check(json.find("\"format\": \"sbulklens-view-v1\"") != std::string::npos, "view JSON declares format");
    Check(json.find("\"path\"") != std::string::npos && json.find("\"fileCount\"") != std::string::npos && json.find("\"percentOfParent\"") != std::string::npos && json.find("\"type\"") != std::string::npos, "view JSON has required fields");
    Check(json.find("b.bin") != std::string::npos && json.find("c.bin") != std::string::npos, "view JSON contains filtered files");
    Check(json.find("movie.mp4") == std::string::npos, "view JSON excludes filtered-out file");
    std::string fullCsv = ReadAllText(JoinPath(outDir, L"full.csv"));
    Check(fullCsv.find("movie.mp4") != std::string::npos && fullCsv.find("node_modules") != std::string::npos, "full CSV contains unfiltered files");
    std::string fullJson = ReadAllText(JoinPath(outDir, L"full.json"));
    Check(fullJson.find("sbulklens-scan-v1") != std::string::npos && fullJson.find("summary") != std::string::npos, "full JSON has format + summary");
    std::string png = ReadAllText(JoinPath(outDir, L"view.png"));
    const unsigned char sig[8] = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A };
    Check(png.size() > 1000 && memcmp(png.data(), sig, 8) == 0, "PNG signature and non-trivial size");

    // Snapshot round-trip
    std::wstring snapPath = JoinPath(outDir, L"roundtrip.srap");
    Check(SaveSnapshot(r, snapPath, &errE), "save snapshot succeeds");
    std::unique_ptr<ScanResult> loaded = LoadSnapshot(snapPath, &errE);
    Check(loaded.get() != NULL, "load snapshot succeeds");
    if (!loaded) printf("    snapshot load error: %s\n", WideToUtf8(errE).c_str());
    if (loaded) {
        Check(loaded->summary.logicalBytes == r.summary.logicalBytes && loaded->summary.fileCount == r.summary.fileCount && loaded->summary.dirCount == r.summary.dirCount, "snapshot summary matches");
        Check(loaded->nodes.size() == r.nodes.size(), "snapshot node count matches");
        int lmv = FindNode(*loaded, L"movie.mp4");
        Check(lmv >= 0 && loaded->nodes[(size_t)lmv].logicalSize == 5000 && loaded->nodes[0].logicalSize == 12400, "snapshot preserves node details and rollups");
        ViewTree vSnap;
        BuildViewTree(*loaded, FilterOptions(), true, vSnap);
        Check(!vSnap.nodes.empty() && vSnap.nodes[0].logicalSize == 12400, "loaded snapshot rebuilds a view");
    }
    std::wstring badPath = JoinPath(outDir, L"bad.srap");
    WriteBytesToFile(badPath, 25, 'x');
    std::wstring badErr;
    std::unique_ptr<ScanResult> bad = LoadSnapshot(badPath, &badErr);
    Check(bad.get() == NULL && !badErr.empty(), "corrupt snapshot is rejected gracefully");
}

static void TestLongUnicode(const std::wstring& base, const std::wstring& logDir) {
    Section("Unicode and long paths");
    std::wstring root = JoinPath(base, L"长路径_测试");
    CreateDirTree(root);
    Check(WriteBytesToFile(JoinPath(root, L"报告_2026.txt"), 512, 'r'), "create Unicode root file");
    std::wstring deep = root;
    for (int i = 0; i < 13; ++i) {
        wchar_t seg[64];
        swprintf(seg, 64, L"目录_abcdefghijklmnopqrstuvwxyz_%02d", i);
        deep += L"\\";
        deep += seg;
    }
    std::wstring extDeep = ToExtendedPath(deep);
    bool deepOk = CreateDirTree(extDeep);
    Check(deepOk, "create directory tree deeper than MAX_PATH");
    std::wstring deepFile = deep + L"\\数据_文件_测试.txt";
    Check(WriteBytesToFile(ToExtendedPath(deepFile), 1234, 'd'), "create file in long Unicode path");
    Check(deepFile.size() > 300, "test path length > 300 characters");

    Scanner sc;
    ScanRequest req = MakeRequest(root, logDir, 2);
    std::unique_ptr<ScanResult> res;
    std::wstring err;
    bool ok = ScanSync(sc, req, res, &err);
    Check(ok, "scan of long-path tree completes");
    if (ok) {
        Check(res->summary.logicalBytes == 1746, "long-path tree size == 1746");
        Check(res->summary.fileCount == 2, "long-path tree file count == 2");
        Check(res->summary.errorCount == 0, "no errors scanning long paths");
        int di = FindNode(*res, L"数据_文件_测试.txt");
        Check(di >= 0, "deep Unicode file node found");
        if (di >= 0) Check(res->nodes[(size_t)di].path.size() > 300, "deep file path retained with full length");
        int ri = FindNode(*res, L"报告_2026.txt");
        Check(ri >= 0 && res->nodes[(size_t)ri].logicalSize == 512, "Unicode root file found with correct size");
    }
}

static void TestMultiRoot(const std::wstring& base, const std::wstring& logDir) {
    Section("multi-root / all-disks style summary scan");
    std::wstring a = JoinPath(base, L"multi_a");
    std::wstring b = JoinPath(base, L"multi_b");
    CreateDirTree(a + L"\\sub");
    CreateDirTree(b);
    WriteBytesToFile(a + L"\\a.bin", 100, 'a');
    WriteBytesToFile(a + L"\\sub\\c.bin", 50, 'c');
    WriteBytesToFile(b + L"\\b.bin", 300, 'b');

    Scanner sc;
    ScanRequest req;
    req.roots.push_back(RootSpec(a, false));
    req.roots.push_back(RootSpec(b, false));
    req.forceVirtualRoot = true;
    req.virtualName = L"测试多根汇总";
    req.options.threads = 3;
    req.logDirectory = logDir;
    std::unique_ptr<ScanResult> res;
    std::wstring err;
    bool ok = ScanSync(sc, req, res, &err);
    Check(ok, "multi-root scan completes");
    if (ok) {
        Check(res->summary.fileCount == 3, "multi-root file count == 3");
        Check(res->summary.logicalBytes == 450, "multi-root logical bytes == 450");
        Check(res->summary.dirCount == 3, "multi-root directory count == 3 (two roots + sub)");
        Check(res->summary.virtualRoot, "multi-root uses virtual summary root");
        Check(res->roots.size() == 2 && res->nodes[0].isVirtual() && res->nodes[0].children.size() == 2, "virtual root holds both roots");
        Check(res->nodes.size() == 7, "multi-root node count == 7 (virtual + 2 roots + sub + 3 files)");
        ViewTree v;
        BuildViewTree(*res, FilterOptions(), true, v);
        Check(!v.nodes.empty() && v.nodes[0].isVirtual() && v.nodes[0].logicalSize == 450 && v.nodes[0].fileCount == 3, "view of multi-root scan sums roots under virtual root");
        TreemapScene scn;
        SceneOptions so;
        BuildTreemapScene(v, 0, RectF(0, 0, 800, 500), so, scn);
        Check(!scn.items.empty() && scn.items[0].canDrill, "virtual root children are laid out/drillable in treemap");
    }

    // Overlapping roots: duplicates and a nested root must not double count.
    ScanRequest req2;
    req2.roots.push_back(RootSpec(a, false));
    req2.roots.push_back(RootSpec(a, false));
    req2.roots.push_back(RootSpec(a + L"\\sub", false));
    req2.options.threads = 2;
    req2.logDirectory = logDir;
    std::unique_ptr<ScanResult> res2;
    bool ok2 = ScanSync(sc, req2, res2, &err);
    Check(ok2, "overlapping-roots scan completes");
    if (ok2) {
        Check(res2->roots.size() == 1, "duplicate and nested roots collapse to one");
        Check(res2->summary.logicalBytes == 150 && res2->summary.fileCount == 2, "overlapping roots are not double-counted");
    }
}

static void TestJunctionAndAcl(const std::wstring& base, const std::wstring& logDir) {
    Section("junctions/reparse points and permission errors");
    std::wstring jdir = JoinPath(base, L"jtree");
    CreateDirTree(jdir + L"\\real");
    Check(WriteBytesToFile(jdir + L"\\real\\file.txt", 2048, 't'), "create junction target file");
    bool linked = CreateJunction(jdir + L"\\link", jdir + L"\\real");
    if (linked) {
        Scanner sc;
        ScanRequest req = MakeRequest(jdir, logDir, 2);
        std::unique_ptr<ScanResult> res;
        std::wstring err;
        bool ok = ScanSync(sc, req, res, &err);
        Check(ok, "junction tree scans without looping");
        if (ok) {
            Check(res->summary.fileCount == 1, "junction target not double-counted");
            Check(res->summary.logicalBytes == 2048, "junction subtree size not double-counted");
            Check(res->summary.skippedReparse >= 1, "junction counted as skipped reparse point");
            Check(FindNode(*res, L"link") < 0, "junction node itself not entered");
            Check(!res->skippedSamples.empty(), "skipped reparse sample recorded");
        }
    } else {
        Skip("could not create junction in this environment");
    }

    std::wstring adir = JoinPath(base, L"acl");
    CreateDirTree(adir + L"\\open");
    CreateDirTree(adir + L"\\locked");
    WriteBytesToFile(adir + L"\\open\\ok.txt", 100, 'o');
    WriteBytesToFile(adir + L"\\locked\\secret.txt", 200, 's');
    std::wstring aclErr;
    bool denied = SetDirAcl(adir + L"\\locked", true, &aclErr);
    if (!denied) {
        printf("    acl setup failed: %ls\n", aclErr.c_str());
        Skip("could not set deny ACL in this environment");
    } else {
        Scanner sc;
        ScanRequest req = MakeRequest(adir, logDir, 2);
        std::unique_ptr<ScanResult> res;
        std::wstring err;
        bool ok = ScanSync(sc, req, res, &err);
        Check(ok, "scan with inaccessible directory completes");
        if (ok) {
            Check(res->summary.errorCount >= 1, "error count incremented for inaccessible directory");
            Check(res->summary.accessErrorCount >= 1, "access-denied count incremented");
            Check(res->summary.fileCount == 1 && res->summary.logicalBytes == 100, "accessible files still totalled (100 bytes / 1 file)");
            int li = FindNode(*res, L"locked");
            Check(li >= 0 && res->nodes[(size_t)li].isError(), "inaccessible directory node marked error");
            Check(!res->errors.empty() && res->errors[0].code == ERROR_ACCESS_DENIED, "error detail contains ERROR_ACCESS_DENIED");
        }
        std::wstring restoreErr;
        bool restored = SetDirAcl(adir + L"\\locked", false, &restoreErr);
        Check(restored, "ACL restored after permission test");
        if (!restored) printf("    acl restore failed: %ls\n", restoreErr.c_str());
    }

    // Missing root error tolerance
    {
        Scanner sc;
        ScanRequest req = MakeRequest(JoinPath(base, L"definitely_missing_root_xyz"), logDir, 2);
        std::unique_ptr<ScanResult> res;
        std::wstring err;
        bool ok = ScanSync(sc, req, res, &err);
        Check(ok, "scan with missing root completes without crash");
        if (ok) Check(res->summary.errorCount >= 1 && res->summary.fileCount == 0, "missing root reported as error, zero files");
    }
}

static void TestHundredThousand(const std::wstring& base) {
    Section("100k nodes performance");
    const int N = 100000;
    std::unique_ptr<ScanResult> scan(new ScanResult());
    scan->completed = true;
    scan->virtualName = L"perf";
    scan->nodes.reserve((size_t)N + 1);
    Node root;
    root.name = L"perf-root";
    root.path = L"C:\\perf-root";
    root.flags = NF_DIRECTORY;
    root.dirCount = 1;
    root.category = CAT_FOLDER;
    scan->nodes.push_back(root);
    for (int i = 0; i < N; ++i) {
        Node f;
        wchar_t nm[32];
        swprintf(nm, 32, L"file_%06d.dat", i);
        f.name = nm;
        f.path = L"C:\\perf-root\\" + f.name;
        f.ext = L"dat";
        f.fileCount = 1;
        f.logicalSize = 1 + (u64)(i % 17);
        f.allocatedSize = f.logicalSize;
        f.parent = 0;
        f.flags = NF_NONE;
        f.category = CAT_OTHER;
        int idx = (int)scan->nodes.size();
        scan->nodes.push_back(f);
        scan->nodes[0].children.push_back(idx);
        scan->nodes[0].logicalSize += f.logicalSize;
        scan->nodes[0].allocatedSize += f.allocatedSize;
        scan->nodes[0].fileCount += 1;
    }
    scan->summary.logicalBytes = scan->nodes[0].logicalSize;
    scan->summary.allocatedBytes = scan->nodes[0].allocatedSize;
    scan->summary.fileCount = scan->nodes[0].fileCount;
    scan->summary.dirCount = 1;
    scan->summary.nodes = scan->nodes.size();

    std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
    ViewTree view;
    BuildViewTree(*scan, FilterOptions(), true, view);
    double viewMs = MsSince(t0);
    Check(view.nodes.size() == (size_t)N + 1, "view built for 100,001 nodes");
    t0 = std::chrono::steady_clock::now();
    TreemapScene scene;
    SceneOptions so;
    so.maxChildrenPerLevel = 1000; // explicit display cap (optional legacy-style behavior)
    RectF sb(0, 0, 1400, 900);
    BuildTreemapScene(view, 0, sb, so, scene);
    double sceneMs = MsSince(t0);
    Check(scene.hasDisplayAggregate, "display aggregation active when display cap is set for 100k siblings");
    Check(scene.items.size() <= 1000, "scene item count stays bounded at 1000");
    u64 sceneBytes = 0;
    u64 synCount = 0;
    for (size_t i = 0; i < scene.items.size(); ++i) {
        sceneBytes += scene.items[i].size;
        if (scene.items[i].synthetic) synCount = scene.items[i].syntheticCount;
    }
    Check(sceneBytes == scan->summary.logicalBytes, "scene size sum still equals total");
    Check(synCount > 0, "synthetic node reports omitted item count");
    int hitCount = 0;
    t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < 2000; ++i) {
        int h = HitTestScene(scene, (float)((i * 37) % 1400), (float)((i * 53) % 900));
        if (h >= 0) ++hitCount;
    }
    double hitMs = MsSince(t0);
    Check(hitCount > 0, "hit-testing returns items on a 1000-item scene");
    Check(viewMs < 5000.0 && sceneMs < 3000.0, "layout of 100k nodes completes in a few seconds");
    Check(hitMs < 500.0, "2000 hit-tests complete quickly");
    printf("    timings (cap=1000): view build %.1f ms, treemap layout %.1f ms, 2000 hit-tests %.2f ms; scene items=%u, omitted=%llu\n",
           viewMs, sceneMs, hitMs, (unsigned)scene.items.size(), (unsigned long long)synCount);

    // Default display mode: no aggregation at all. Every child gets a scene item.
    SceneOptions soAll; // maxChildrenPerLevel defaults to 0 = no display aggregation
    TreemapScene allScene;
    t0 = std::chrono::steady_clock::now();
    BuildTreemapScene(view, 0, sb, soAll, allScene);
    double allMs = MsSince(t0);
    Check(!allScene.hasDisplayAggregate, "default 100k scene has no display aggregation");
    Check(allScene.items.size() == (size_t)N, "default 100k scene contains all 100k child items");
    u64 allBytes = 0;
    for (size_t i = 0; i < allScene.items.size(); ++i) allBytes += allScene.items[i].size;
    Check(allBytes == scan->summary.logicalBytes, "unaggregated 100k scene size sum equals total");
    int allHitCount = 0;
    t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < 500; ++i) {
        int h = HitTestScene(allScene, (float)((i * 37) % 1400), (float)((i * 53) % 900));
        if (h >= 0) ++allHitCount;
    }
    double allHitMs = MsSince(t0);
    Check(allHitCount > 0, "hit-testing works on the unaggregated 100k-item scene");
    Check(allMs < 3000.0, "unaggregated 100k layout finishes in bounded time");
    Check(allHitMs < 1000.0, "500 hit-tests on unaggregated 100k scene complete quickly");
    std::wstring perfPng = JoinPath(base, L"perf_all_100k.png");
    std::wstring pngErr;
    t0 = std::chrono::steady_clock::now();
    bool perfPngOk = ExportTreemapPng(allScene, view, *scan, true, 1.0f, perfPng, &pngErr);
    double renderMs = MsSince(t0);
    Check(perfPngOk, "render 100k-rectangle treemap to PNG succeeds");
    Check(renderMs < 8000.0, "rendering unaggregated 100k rectangles is not excessive");
    printf("    timings (no aggregation): layout %.1f ms, 500 hit-tests %.2f ms, render 100k rects %.1f ms\n",
           allMs, allHitMs, renderMs);
    if (!perfPngOk) printf("    perf render error: %s\n", WideToUtf8(pngErr).c_str());
}

static void TestSystemDriveCancel(const std::wstring& logDir) {
    Section("system drive whole-disk scan + cancel (<2 s)");
    Scanner sc;
    ScanRequest req;
    std::wstring sys = SystemDrive();
    req.roots.push_back(RootSpec(sys, true));
    req.options.threads = 4;
    req.options.maxNodes = 500000;
    req.options.collectAllocated = true;
    req.logDirectory = logDir;
    req.virtualName = L"所有本地磁盘";
    std::wstring err;
    bool started = sc.Start(req, &err);
    Check(started, "whole-system-drive scan starts (C:\\ root)");
    if (!started) return;
    std::this_thread::sleep_for(std::chrono::milliseconds(1000));
    ScanState before = sc.State();
    Check(before == ScanState::Scanning || before == ScanState::Paused, "system drive scan is still running after 1 s (cancel path can be exercised)");
    if (before == ScanState::Scanning) {
        // Pause/resume also exercised briefly.
        sc.Pause();
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        Check(sc.State() == ScanState::Paused, "pause state entered");
        sc.Resume();
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        Check(sc.State() == ScanState::Scanning, "resume state entered");
    }
    std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
    sc.Cancel();
    sc.Wait();
    double cancelSec = MsSince(t0) / 1000.0;
    Check(sc.State() == ScanState::Cancelled, "system drive scan ends in Cancelled state");
    Check(cancelSec < 2.0, "cancel completes in under 2 seconds");
    printf("    cancel latency: %.3f s\n", cancelSec);
    std::unique_ptr<ScanResult> shouldBeEmpty = sc.TakeResult();
    Check(!shouldBeEmpty, "cancelled scan does not yield a partial result");
}

int main(int argc, char** argv) {
    SetConsoleOutputCP(CP_UTF8);
    std::wstring base;
    if (argc > 1) base = Utf8ToWide(argv[1]);
    else base = JoinPath(ExeDirectory(), L"test_tmp");
    base = NormalizePath(base);
    CreateDirTree(base);
    wchar_t pidbuf[32];
    swprintf(pidbuf, 32, L"run_%lu_%s", (unsigned long)GetCurrentProcessId(), NowStamp().c_str());
    std::wstring testRoot = JoinPath(base, pidbuf);
    CreateDirTree(testRoot);
    std::wstring logDir = JoinPath(testRoot, L"logs");
    CreateDirTree(logDir);
    printf("SbulkLens core tests; scratch dir: %ls\n", testRoot.c_str());

    Gdiplus::GdiplusStartupInput gi;
    ULONG_PTR gdipToken = 0;
    if (Gdiplus::GdiplusStartup(&gdipToken, &gi, NULL) != Gdiplus::Ok) {
        printf("FATAL: GDI+ startup failed\n");
        return 2;
    }
    {
        struct DriveTestScope {};
        TestDrives();
        TestSquarify();
        TestTreeScanAndViews(testRoot, logDir);
        TestLongUnicode(testRoot, logDir);
        TestMultiRoot(testRoot, logDir);
        TestJunctionAndAcl(testRoot, logDir);
        TestHundredThousand(testRoot);
        TestSystemDriveCancel(logDir);
    }
    Gdiplus::GdiplusShutdown(gdipToken);

    DeleteTree(testRoot);
    printf("\nTest summary: %d passed, %d failed, %d skipped\n", g_pass, g_fail, g_skip);
    if (FileExistsW(testRoot)) printf("Warning: scratch directory could not be fully removed: %ls\n", testRoot.c_str());
    return g_fail == 0 ? 0 : 1;
}
