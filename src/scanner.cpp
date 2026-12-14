// 扫描器实现：控制器线程负责起停和收尾，工作线程从共享队列里取目录并行遍历。
#include "scanner.h"
#include <chrono>
#include <algorithm>
#include <cstdio>
#include <cwchar>
#include <map>
#include <set>

#ifndef FIND_FIRST_EX_LARGE_FETCH
#define FIND_FIRST_EX_LARGE_FETCH 2
#endif

namespace sr {

namespace {

// 错误明细最多存 2 万条，Top 文件只保留 16 个；错误计数不受上限影响。
const int kMaxStoredErrors = 20000;
const int kMaxTopFiles = 16;

struct LocalFileData {
    Node node;
    u64 logical;
    u64 allocated;
    LocalFileData() : logical(0), allocated(0) {}
};

u64 CombineSize(DWORD hi, DWORD lo) {
    return ((u64)hi << 32) | (u64)lo;
}

std::wstring RootDisplayName(const std::wstring& path) {
    if (IsDriveRoot(path)) return path;
    std::wstring b = BaseName(path);
    return b.empty() ? path : b;
}

Node MakeDirectoryNode(const std::wstring& name, const std::wstring& path, DWORD attrs, const FILETIME& ft) {
    Node n;
    n.name = name;
    n.path = path;
    n.flags = NF_DIRECTORY;
    n.dirCount = 1;
    n.category = CAT_FOLDER;
    n.attributes = attrs;
    n.lastWrite = ft;
    return n;
}

Node MakeFileNode(const std::wstring& name, const std::wstring& path, const std::wstring& ext,
                  DWORD attrs, const FILETIME& ft, FileCategory cat, u64 logical, u64 allocated) {
    Node n;
    n.name = name;
    n.path = path;
    n.ext = ext;
    n.flags = NF_NONE;
    n.dirCount = 0;
    n.fileCount = 1;
    n.category = cat;
    n.attributes = attrs;
    n.lastWrite = ft;
    n.logicalSize = logical;
    n.allocatedSize = allocated;
    return n;
}

std::wstring FormatTimeStampForLog() {
    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t buf[64];
    swprintf(buf, 64, L"%04d-%02d-%02d %02d:%02d:%02d", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    return buf;
}

bool EndsWithI(const std::wstring& s, const std::wstring& suffix) {
    if (suffix.size() > s.size()) return false;
    return ToLower(s.substr(s.size() - suffix.size())) == ToLower(suffix);
}

bool FileExistsDir(HANDLE h) { return h != INVALID_HANDLE_VALUE; }

} // namespace

struct Scanner::Impl {
    // ---- public API coordination ----
    std::thread controller;
    std::atomic<ScanState> state;
    std::mutex stateMutex;
    std::mutex resultMutex;
    std::unique_ptr<ScanResult> finishedResult;
    std::wstring failureMessage;
    ScanRequest request;

    // ---- tree ----
    ScanResult result;
    std::mutex treeMutex;

    // ---- shared worker state ----
    std::atomic<bool> cancelRequested;
    std::atomic<bool> paused;
    std::deque<int> queue;
    std::mutex queueMutex;
    std::condition_variable queueCv;
    // 队列中 + 正在处理的目录数；正常归零说明整棵树扫完，工作线程可以退出。
    int pendingTasks;

    std::mutex pauseMutex;
    std::condition_variable pauseCv;

    // ---- errors & samples ----
    std::mutex errorMutex;
    std::vector<ScanError> errors;
    std::vector<std::wstring> skippedSamples;
    std::vector<std::wstring> excludedSamples;

    // ---- progress ----
    std::mutex progressMutex;
    std::wstring currentPath;
    std::vector<TopFile> topFiles;

    mutable std::mutex timeMutex;
    std::chrono::steady_clock::time_point startTime;
    std::chrono::steady_clock::time_point pauseStart;
    double pausedAccum;
    bool pauseClock;

    std::atomic<u64> filesFound;
    std::atomic<u64> dirsScanned;
    std::atomic<u64> logicalFound;
    std::atomic<u64> allocatedFound;
    std::atomic<u64> errorTotal;
    std::atomic<u64> accessErrorTotal;
    std::atomic<u64> skippedReparse;
    std::atomic<u64> excludedDirs;
    std::atomic<u64> aggregatedFiles;
    std::atomic<u64> aggregatedBytes;
    std::atomic<bool> nodesCapped;

    std::mutex fatalMutex;
    std::wstring fatalError;

    Impl() : state(ScanState::Idle), cancelRequested(false), paused(false), pendingTasks(0),
             pausedAccum(0.0), pauseClock(false), filesFound(0), dirsScanned(0), logicalFound(0),
             allocatedFound(0), errorTotal(0), accessErrorTotal(0), skippedReparse(0), excludedDirs(0),
             aggregatedFiles(0), aggregatedBytes(0), nodesCapped(false) {}

    // 有效耗时扣掉暂停时间：暂停时记下 pauseStart，恢复或取消时累加进 pausedAccum。
    double activeElapsedLocked(std::chrono::steady_clock::time_point now) const {
        double s = std::chrono::duration_cast<std::chrono::duration<double> >(now - startTime).count() - pausedAccum;
        if (pauseClock) s -= std::chrono::duration_cast<std::chrono::duration<double> >(now - pauseStart).count();
        return s < 0 ? 0.0 : s;
    }

    double ActiveElapsed() const {
        std::lock_guard<std::mutex> lk(timeMutex);
        return activeElapsedLocked(std::chrono::steady_clock::now());
    }

    // 致命错误只记第一条，清空队列后唤醒所有等待中的线程一起退出。
    void SetFatal(const std::wstring& msg) {
        {
            std::lock_guard<std::mutex> lk(fatalMutex);
            if (fatalError.empty()) fatalError = msg;
        }
        cancelRequested.store(true);
        paused.store(false);
        {
            std::lock_guard<std::mutex> lk(queueMutex);
            queue.clear();
            pendingTasks = 0;
        }
        queueCv.notify_all();
        pauseCv.notify_all();
    }

    // 取消时也要从暂停里放行，否则线程会一直挂在 pauseCv 上。
    void WaitIfPaused() {
        if (!paused.load(std::memory_order_acquire)) return;
        std::unique_lock<std::mutex> lk(pauseMutex);
        pauseCv.wait(lk, [this] { return !paused.load(std::memory_order_acquire) || cancelRequested.load(); });
    }

    void AddError(const std::wstring& path, DWORD code, const std::wstring& context, bool accessDenied) {
        errorTotal.fetch_add(1);
        if (accessDenied) accessErrorTotal.fetch_add(1);
        ScanError e;
        e.path = path;
        e.code = code;
        e.message = FormatWin32Message(code);
        e.context = context;
        std::lock_guard<std::mutex> lk(errorMutex);
        if ((int)errors.size() < kMaxStoredErrors) errors.push_back(e);
    }

    void AddSkippedReparse(const std::wstring& path) {
        skippedReparse.fetch_add(1);
        std::lock_guard<std::mutex> lk(errorMutex);
        if (skippedSamples.size() < 200) skippedSamples.push_back(path);
    }

    void AddExcludedDir(const std::wstring& path) {
        excludedDirs.fetch_add(1);
        std::lock_guard<std::mutex> lk(errorMutex);
        if (excludedSamples.size() < 200) excludedSamples.push_back(path);
    }

    void SetCurrentPath(const std::wstring& path) {
        std::lock_guard<std::mutex> lk(progressMutex);
        currentPath = path;
    }

    void MergeTopFiles(std::vector<TopFile>& local) {
        if (local.empty()) return;
        std::lock_guard<std::mutex> lk(progressMutex);
        for (size_t i = 0; i < local.size(); ++i) topFiles.push_back(local[i]);
        std::sort(topFiles.begin(), topFiles.end(), [](const TopFile& a, const TopFile& b) {
            if (a.size != b.size) return a.size > b.size;
            return a.name < b.name;
        });
        if ((int)topFiles.size() > kMaxTopFiles) topFiles.resize(kMaxTopFiles);
    }

    // 排除规则只拿目录名做大小写不敏感的 * / ? 匹配，不针对完整路径。
    bool IsExcludedDir(const std::wstring& name) const {
        for (size_t i = 0; i < request.options.excludeDirPatterns.size(); ++i) {
            if (!request.options.excludeDirPatterns[i].empty() &&
                WildcardMatchI(request.options.excludeDirPatterns[i], name)) return true;
        }
        return false;
    }

    std::vector<RootSpec> EffectiveRoots(const std::vector<RootSpec>& input) const {
        std::vector<RootSpec> norm;
        for (size_t i = 0; i < input.size(); ++i) {
            std::wstring p = NormalizePath(input[i].path);
            if (p.empty()) continue;
            bool dup = false;
            for (size_t j = 0; j < norm.size(); ++j) {
                if (ToLower(norm[j].path) == ToLower(p)) { dup = true; break; }
            }
            if (!dup) norm.push_back(RootSpec(p, IsDriveRoot(p)));
        }
        // 去掉被其他根包含的根，避免同一批文件统计两遍。
        std::vector<RootSpec> out;
        for (size_t i = 0; i < norm.size(); ++i) {
            bool covered = false;
            for (size_t j = 0; j < norm.size(); ++j) {
                if (i == j) continue;
                if (IsPathUnder(norm[i].path, norm[j].path) &&
                    ToLower(norm[i].path) != ToLower(norm[j].path)) {
                    covered = true;
                    break;
                }
            }
            if (!covered) out.push_back(norm[i]);
        }
        return out;
    }

    void BuildRoots(std::vector<int>& rootsToScan) {
        std::vector<RootSpec> roots = EffectiveRoots(request.roots);
        result.roots = roots;
        result.virtualName = request.virtualName;
        result.options = request.options;

        // 单根时根节点直接放下标 0；多根或强制时才加一层虚拟根。
        bool virtualRoot = request.forceVirtualRoot || roots.size() > 1;
        result.summary.virtualRoot = virtualRoot;
        result.nodes.reserve(131072);

        // 卷信息按卷根去重，同一卷只留一条。
        std::set<std::wstring> seenVolumes;
        for (size_t i = 0; i < roots.size(); ++i) {
            VolumeInfo v = QueryVolumeInfo(roots[i].path);
            std::wstring key = ToLower(v.rootPath);
            if (!key.empty() && seenVolumes.insert(key).second) result.volumes.push_back(v);
        }

        int virtualIndex = -1;
        if (virtualRoot) {
            Node v;
            v.name = request.virtualName.empty() ? L"所有本地磁盘" : request.virtualName;
            v.path = v.name;
            v.flags = NF_DIRECTORY | NF_VIRTUAL_ROOT;
            v.dirCount = 0;
            v.category = CAT_FOLDER;
            v.parent = -1;
            virtualIndex = 0;
            result.nodes.push_back(v);
        }

        if (roots.empty()) {
            if (virtualIndex < 0) {
                Node v;
                v.name = L"没有可扫描的根";
                v.path = L"";
                v.flags = NF_DIRECTORY | NF_VIRTUAL_ROOT;
                v.category = CAT_FOLDER;
                result.nodes.push_back(v);
                virtualIndex = 0;
            }
            AddError(L"", ERROR_INVALID_PARAMETER, L"没有可用的扫描根", false);
            return;
        }

        for (size_t i = 0; i < roots.size(); ++i) {
            const std::wstring& path = roots[i].path;
            std::wstring extPath = ToExtendedPath(path);
            DWORD attrs = GetFileAttributesW(extPath.c_str());
            WIN32_FILE_ATTRIBUTE_DATA fad;
            FILETIME ft;
            ft.dwLowDateTime = 0;
            ft.dwHighDateTime = 0;
            if (attrs != INVALID_FILE_ATTRIBUTES && GetFileAttributesExW(extPath.c_str(), GetFileExInfoStandard, &fad)) {
                ft = fad.ftLastWriteTime;
            }
            Node rn = MakeDirectoryNode(RootDisplayName(path), path, attrs == INVALID_FILE_ATTRIBUTES ? 0 : attrs, ft);
            bool accessible = true;
            if (attrs == INVALID_FILE_ATTRIBUTES) {
                accessible = false;
                rn.flags |= NF_ERROR;
                DWORD code = GetLastError();
                AddError(path, code, L"读取扫描根", code == ERROR_ACCESS_DENIED);
            } else if (!(attrs & FILE_ATTRIBUTE_DIRECTORY)) {
                accessible = false;
                rn.flags |= NF_ERROR;
                AddError(path, ERROR_DIRECTORY, L"扫描根不是文件夹", false);
            } else if (attrs & FILE_ATTRIBUTE_REPARSE_POINT) {
                accessible = false;
                rn.flags |= NF_ERROR;
                AddSkippedReparse(path);
                AddError(path, ERROR_CANT_ACCESS_FILE, L"扫描根是重解析点，未跟随", false);
            }
            int idx;
            if (virtualIndex < 0) {
                idx = 0;
                result.nodes.push_back(rn);
            } else {
                idx = (int)result.nodes.size();
                rn.parent = virtualIndex;
                result.nodes.push_back(rn);
                result.nodes[virtualIndex].children.push_back(idx);
            }
            if (accessible) rootsToScan.push_back(idx);
        }
    }

    // 子目录先入队并计入 pendingTasks，调用方随后才扣掉自己这一项，线程不会提前退出。
    void EnqueueDirs(const std::vector<int>& dirs) {
        if (dirs.empty()) return;
        {
            std::lock_guard<std::mutex> lk(queueMutex);
            for (size_t i = 0; i < dirs.size(); ++i) queue.push_back(dirs[i]);
            pendingTasks += (int)dirs.size();
        }
        queueCv.notify_all();
    }

    void ScanOneDirectory(int dirIndex) {
        std::wstring dirPath;
        {
            std::lock_guard<std::mutex> lk(treeMutex);
            if (dirIndex < 0 || dirIndex >= (int)result.nodes.size()) return;
            dirPath = result.nodes[dirIndex].path;
        }
        SetCurrentPath(dirPath);
        if (cancelRequested.load()) return;

        std::wstring searchPath = ToExtendedPath(dirPath);
        if (!searchPath.empty() && searchPath[searchPath.size() - 1] != L'\\') searchPath += L'\\';
        searchPath += L"*";

        WIN32_FIND_DATAW fd;
        ZeroMemory(&fd, sizeof(fd));
        // FindExInfoBasic 跳过 8.3 短名更快；个别文件系统不认 LARGE_FETCH 时退回普通枚举。
        HANDLE h = FindFirstFileExW(searchPath.c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, NULL, FIND_FIRST_EX_LARGE_FETCH);
        DWORD firstErr = 0;
        if (h == INVALID_HANDLE_VALUE) {
            firstErr = GetLastError();
            if (firstErr == ERROR_INVALID_PARAMETER) {
                h = FindFirstFileExW(searchPath.c_str(), FindExInfoStandard, &fd, FindExSearchNameMatch, NULL, 0);
                if (h == INVALID_HANDLE_VALUE) firstErr = GetLastError();
            }
        }
        if (h == INVALID_HANDLE_VALUE) {
            {
                std::lock_guard<std::mutex> lk(treeMutex);
                if (dirIndex < (int)result.nodes.size()) result.nodes[dirIndex].flags |= NF_ERROR;
            }
            AddError(dirPath, firstErr, L"枚举目录", firstErr == ERROR_ACCESS_DENIED);
            dirsScanned.fetch_add(1);
            return;
        }

        std::vector<Node> localDirs;
        std::vector<LocalFileData> localFiles;
        std::vector<TopFile> localTop;
        localTop.reserve(kMaxTopFiles + 2);
        bool cancel = false;
        bool enumError = false;
        DWORD enumErrorCode = 0;

        for (;;) {
            WaitIfPaused();
            if (cancelRequested.load()) { cancel = true; break; }
            const wchar_t* nm = fd.cFileName;
            if (wcscmp(nm, L".") != 0 && wcscmp(nm, L"..") != 0) {
                DWORD attrs = fd.dwFileAttributes;
                if (attrs & FILE_ATTRIBUTE_REPARSE_POINT) {
                    // 重解析点一律不跟随，避免符号链接成环或跨卷重复统计。
                    AddSkippedReparse(JoinPath(dirPath, nm));
                } else if (attrs & FILE_ATTRIBUTE_DIRECTORY) {
                    if (IsExcludedDir(nm)) AddExcludedDir(JoinPath(dirPath, nm));
                    else localDirs.push_back(MakeDirectoryNode(nm, JoinPath(dirPath, nm), attrs, fd.ftLastWriteTime));
                } else {
                    u64 logical = CombineSize(fd.nFileSizeHigh, fd.nFileSizeLow);
                    u64 allocated = logical;
                    std::wstring fullPath = JoinPath(dirPath, nm);
                    std::wstring ext = ExtractExtensionLower(nm);
                    FileCategory cat = ClassifyExtension(ext, attrs);
                    if (request.options.collectAllocated) {
                        DWORD hi = 0;
                        std::wstring extPath = ToExtendedPath(fullPath);
                        // 占用空间用 GetCompressedFileSizeW；INVALID_FILE_SIZE 也可能是合法值，要再看 LastError。
                        DWORD lo = GetCompressedFileSizeW(extPath.c_str(), &hi);
                        if (lo != INVALID_FILE_SIZE || GetLastError() == NO_ERROR) allocated = CombineSize(hi, lo);
                    }
                    LocalFileData lf;
                    lf.logical = logical;
                    lf.allocated = allocated;
                    lf.node = MakeFileNode(nm, fullPath, ext, attrs, fd.ftLastWriteTime, cat, logical, allocated);
                    localFiles.push_back(lf);
                    TopFile tf;
                    tf.name = nm;
                    tf.path = fullPath;
                    tf.size = logical;
                    localTop.push_back(tf);
                    if ((int)localTop.size() > kMaxTopFiles * 2) {
                        std::sort(localTop.begin(), localTop.end(), [](const TopFile& a, const TopFile& b) { return a.size > b.size; });
                        localTop.resize(kMaxTopFiles);
                    }
                }
            }
            if (!FindNextFileW(h, &fd)) {
                DWORD e = GetLastError();
                if (e != ERROR_NO_MORE_FILES) { enumError = true; enumErrorCode = e; }
                break;
            }
        }
        FindClose(h);

        if (cancel || cancelRequested.load()) return;

        if (!localTop.empty()) {
            std::sort(localTop.begin(), localTop.end(), [](const TopFile& a, const TopFile& b) {
                if (a.size != b.size) return a.size > b.size;
                return a.name < b.name;
            });
            if ((int)localTop.size() > kMaxTopFiles) localTop.resize(kMaxTopFiles);
            MergeTopFiles(localTop);
        }
        if (enumError) {
            {
                std::lock_guard<std::mutex> lk(treeMutex);
                if (dirIndex < (int)result.nodes.size()) result.nodes[dirIndex].flags |= NF_ERROR;
            }
            AddError(dirPath, enumErrorCode, L"遍历目录项", enumErrorCode == ERROR_ACCESS_DENIED);
        }

        u64 newLogical = 0, newAllocated = 0, newFiles = 0, aggCount = 0, aggBytes = 0;
        bool capped = false;
        std::vector<int> newTasks;
        newTasks.reserve(localDirs.size());

        {
            std::lock_guard<std::mutex> lk(treeMutex);
            if (cancelRequested.load()) return;
            // 目录节点始终保留，层级才不会断。
            for (size_t i = 0; i < localDirs.size(); ++i) {
                int idx = (int)result.nodes.size();
                Node dn = localDirs[i];
                dn.parent = dirIndex;
                result.nodes.push_back(dn);
                result.nodes[dirIndex].children.push_back(idx);
                newTasks.push_back(idx);
            }
            // 上限只卡文件；小于 1000 的上限按 1000 算，免得刚开扫就截断。
            u64 cap = request.options.maxNodes;
            bool unlimited = (cap == 0);
            if (!unlimited && cap < 1000) cap = 1000;
            for (size_t i = 0; i < localFiles.size(); ++i) {
                LocalFileData& lf = localFiles[i];
                newLogical += lf.logical;
                newAllocated += lf.allocated;
                newFiles += 1;
                if (unlimited || (u64)result.nodes.size() < cap) {
                    int idx = (int)result.nodes.size();
                    lf.node.parent = dirIndex;
                    result.nodes.push_back(lf.node);
                    result.nodes[dirIndex].children.push_back(idx);
                } else {
                    // 超出上限的文件不建节点，只累计到所属目录的 overflow 桶，收尾时合成聚合节点。
                    capped = true;
                    aggCount += 1;
                    aggBytes += lf.logical;
                    result.nodes[dirIndex].overflowCount += 1;
                    result.nodes[dirIndex].overflowLogical += lf.logical;
                    result.nodes[dirIndex].overflowAllocated += lf.allocated;
                }
            }
        }
        if (capped) {
            nodesCapped.store(true);
            aggregatedFiles.fetch_add(aggCount);
            aggregatedBytes.fetch_add(aggBytes);
        }
        logicalFound.fetch_add(newLogical);
        allocatedFound.fetch_add(newAllocated);
        filesFound.fetch_add(newFiles);
        dirsScanned.fetch_add(1);

        EnqueueDirs(newTasks);
    }

    void workerLoop() {
        for (;;) {
            int idx = -1;
            {
                std::unique_lock<std::mutex> lk(queueMutex);
                queueCv.wait(lk, [this] {
                    return cancelRequested.load() || !queue.empty() || pendingTasks == 0;
                });
                if (cancelRequested.load()) return;
                if (queue.empty()) {
                    if (pendingTasks == 0) return;
                    continue;
                }
                idx = queue.front();
                queue.pop_front();
            }
            WaitIfPaused();
            if (cancelRequested.load()) return;
            try {
                ScanOneDirectory(idx);
            } catch (const std::exception& e) {
                SetFatal(L"扫描线程异常: " + Utf8ToWide(e.what()));
                return;
            } catch (...) {
                SetFatal(L"扫描线程发生未知异常");
                return;
            }
            {
                std::lock_guard<std::mutex> lk(queueMutex);
                if (pendingTasks > 0) --pendingTasks;
                if (pendingTasks == 0) queueCv.notify_all();
                else queueCv.notify_all();
            }
            if (cancelRequested.load()) return;
        }
    }

    void FinalizeTree() {
        // 把各目录的 overflow 桶折成合成的“其他（N 项）”节点挂回去。
        size_t initialCount = result.nodes.size();
        for (size_t i = 0; i < initialCount; ++i) {
            if (cancelRequested.load()) return;
            if (!result.nodes[i].isDirectory() || result.nodes[i].isVirtual()) continue;
            if (result.nodes[i].overflowCount == 0) continue;
            u64 cnt = result.nodes[i].overflowCount;
            u64 lg = result.nodes[i].overflowLogical;
            u64 al = result.nodes[i].overflowAllocated;
            std::wstring parentPath = result.nodes[i].path;
            Node syn;
            syn.name = std::wstring(L"其他（") + FormatCount(cnt) + L" 项）";
            syn.path = JoinPath(parentPath, syn.name);
            syn.flags = NF_AGGREGATED;
            syn.category = CAT_OTHER;
            syn.logicalSize = lg;
            syn.allocatedSize = al;
            syn.fileCount = cnt;
            syn.dirCount = 0;
            syn.parent = (int)i;
            size_t idx = result.nodes.size();
            result.nodes.push_back(syn);
            result.nodes[i].children.push_back((int)idx);
            result.nodes[i].overflowCount = 0;
            result.nodes[i].overflowLogical = 0;
            result.nodes[i].overflowAllocated = 0;
        }
        // 父节点下标总比子节点小，倒序遍历就是合法的后序。
        for (int i = (int)result.nodes.size() - 1; i >= 1; --i) {
            // 收尾遍历也响应取消，每 16384 个节点查一次标志。
            if ((i & 0x3FFF) == 0 && cancelRequested.load()) return;
            Node& n = result.nodes[(size_t)i];
            int p = n.parent;
            if (p < 0 || p >= (int)result.nodes.size()) continue;
            Node& par = result.nodes[(size_t)p];
            par.logicalSize += n.logicalSize;
            par.allocatedSize += n.allocatedSize;
            par.fileCount += n.fileCount;
            par.dirCount += n.dirCount;
        }
    }


    void CollectDiagnostics(std::vector<ScanError>& errs, std::vector<std::wstring>& skipped, std::vector<std::wstring>& excluded) {
        std::lock_guard<std::mutex> lk(errorMutex);
        errs = errors;
        skipped = skippedSamples;
        excluded = excludedSamples;
    }

    void FillSummary() {
        result.completed = true;
        ScanSummary& s = result.summary;
        if (!result.nodes.empty()) {
            Node& root = result.nodes[0];
            s.logicalBytes = root.logicalSize;
            s.allocatedBytes = root.allocatedSize;
            s.fileCount = root.fileCount;
            s.dirCount = root.dirCount;
        }
        s.nodes = (u64)result.nodes.size();
        s.errorCount = errorTotal.load();
        s.accessErrorCount = accessErrorTotal.load();
        s.skippedReparse = skippedReparse.load();
        s.excludedDirs = excludedDirs.load();
        s.aggregatedFiles = aggregatedFiles.load();
        s.aggregatedBytes = aggregatedBytes.load();
        s.rootCount = result.roots.size();
        // 节点数包含目录和聚合节点，可能超过 maxNodes，这里一并视为触顶。
        s.nodeCapReached = nodesCapped.load() || (request.options.maxNodes > 0 && (u64)result.nodes.size() > request.options.maxNodes);
        s.elapsedSeconds = ActiveElapsed();
        s.bytesPerSecond = s.elapsedSeconds > 0.001 ? (double)s.logicalBytes / s.elapsedSeconds : 0.0;
    }

    std::wstring BuildLogText(bool cancelled, const std::wstring& failMsg) {
        std::wstring t;
        t.reserve(8192);
        t += L"SbulkLens 扫描日志\r\n";
        t += L"生成时间: " + FormatTimeStampForLog() + L"\r\n";
        t += L"结果: " + (cancelled ? std::wstring(L"已取消") : failMsg.empty() ? std::wstring(L"已完成") : std::wstring(L"失败: ") + failMsg) + L"\r\n";
        t += L"扫描根 (" + FormatCount((u64)result.roots.size()) + L"):\r\n";
        for (size_t i = 0; i < result.roots.size(); ++i) t += L"  " + result.roots[i].path + L"\r\n";
        t += L"线程数: " + FormatCount((u64)request.options.threads) + L"\r\n";
        wchar_t buf[256];
        t += L"节点上限: " + (request.options.maxNodes == 0 ? std::wstring(L"不限制") : FormatCount(request.options.maxNodes)) + L"\r\n";
        t += L"排除目录模式: ";
        for (size_t i = 0; i < request.options.excludeDirPatterns.size(); ++i) {
            if (i) t += L"; ";
            t += request.options.excludeDirPatterns[i];
        }
        t += L"\r\n\r\n";
        if (!result.nodes.empty()) {
            const Node& root = result.nodes[0];
            t += L"逻辑大小: " + FormatBytes(root.logicalSize, 2) + L" (" + FormatCount(root.logicalSize) + L" 字节)\r\n";
            t += L"占用空间: " + FormatBytes(root.allocatedSize, 2) + L" (" + FormatCount(root.allocatedSize) + L" 字节)\r\n";
            t += L"文件数: " + FormatCount(root.fileCount) + L"\r\n";
            t += L"目录数: " + FormatCount(root.dirCount) + L"\r\n";
            t += L"节点数: " + FormatCount((u64)result.nodes.size()) + L"\r\n";
            t += L"耗时: " + FormatDuration(ActiveElapsed()) + L"\r\n";
        }
        t += L"跳过重解析点: " + FormatCount(skippedReparse.load()) + L"\r\n";
        t += L"排除目录: " + FormatCount(excludedDirs.load()) + L"\r\n";
        t += L"聚合文件数: " + FormatCount(aggregatedFiles.load()) + L"\r\n";
        t += L"错误数: " + FormatCount(errorTotal.load()) + L"（其中权限不足 " + FormatCount(accessErrorTotal.load()) + L"）\r\n\r\n";
        {
            std::lock_guard<std::mutex> lk(errorMutex);
            if (!skippedSamples.empty()) {
                t += L"重解析点样例 (最多 200 条):\r\n";
                for (size_t i = 0; i < skippedSamples.size(); ++i) t += L"  " + skippedSamples[i] + L"\r\n";
                t += L"\r\n";
            }
            if (!excludedSamples.empty()) {
                t += L"被排除目录样例 (最多 200 条):\r\n";
                for (size_t i = 0; i < excludedSamples.size(); ++i) t += L"  " + excludedSamples[i] + L"\r\n";
                t += L"\r\n";
            }
            if (!errors.empty()) {
                t += L"错误明细:\r\n";
                for (size_t i = 0; i < errors.size(); ++i) {
                    const ScanError& e = errors[i];
                    t += L"  [";
                    t += e.context;
                    t += L"] Win32 ";
                    swprintf(buf, 256, L"%lu", (unsigned long)e.code);
                    t += buf;
                    t += L" ";
                    t += e.message;
                    t += L"\r\n";
                    t += L"      " + e.path + L"\r\n";
                }
            }
        }
        return t;
    }

    void WriteLog(bool cancelled, const std::wstring& failMsg) {
        if (request.logDirectory.empty()) return;
        std::wstring dir = request.logDirectory;
        CreateDirectoryW(dir.c_str(), NULL);
        std::wstring path = JoinPath(dir, L"scan-" + NowStamp() + L"-" + FormatCount((u64)GetCurrentProcessId()) + L".log");
        std::wstring text = BuildLogText(cancelled, failMsg);
        if (text.size() >= 1 && text[0] == 0xFEFF) text.erase(0, 1);
        std::string u8 = WideToUtf8(text);
        HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (f == INVALID_HANDLE_VALUE) return;
        // 统一写 UTF-8 BOM，老记事本打开中文日志才不会乱码。
        const unsigned char bom[3] = { 0xEF, 0xBB, 0xBF };
        DWORD wr = 0;
        WriteFile(f, bom, 3, &wr, NULL);
        size_t off = 0;
        while (off < u8.size()) {
            DWORD chunk = (DWORD)((u8.size() - off) > 1048576 ? 1048576 : (u8.size() - off));
            DWORD wrote = 0;
            if (!WriteFile(f, u8.data() + off, chunk, &wrote, NULL) || wrote == 0) break;
            off += wrote;
        }
        CloseHandle(f);
        result.logPath = path;
    }

    void Run() {
        try {
            std::vector<int> rootsToScan;
            BuildRoots(rootsToScan);
            {
                std::lock_guard<std::mutex> lk(queueMutex);
                queue.clear();
                for (size_t i = 0; i < rootsToScan.size(); ++i) queue.push_back(rootsToScan[i]);
                pendingTasks = (int)rootsToScan.size();
            }
            if (!rootsToScan.empty() && !cancelRequested.load()) {
                int threadCount = request.options.threads;
                if (threadCount < 1) threadCount = 1;
                if (threadCount > 32) threadCount = 32;
                std::vector<std::thread> workers;
                workers.reserve((size_t)threadCount);
                for (int i = 0; i < threadCount; ++i) {
                    try {
                        workers.push_back(std::thread(&Impl::workerLoop, this));
                    } catch (...) {
                        SetFatal(L"无法创建扫描工作线程");
                        break;
                    }
                }
                for (size_t i = 0; i < workers.size(); ++i) {
                    if (workers[i].joinable()) workers[i].join();
                }
            }
            std::wstring fatal;
            {
                std::lock_guard<std::mutex> lk(fatalMutex);
                fatal = fatalError;
            }
            if (!fatal.empty()) {
                WriteLog(false, fatal);
                {
                    std::lock_guard<std::mutex> lk(resultMutex);
                    failureMessage = fatal;
                }
                std::lock_guard<std::mutex> lk(stateMutex);
                state.store(ScanState::Failed);
                return;
            }
            if (cancelRequested.load()) {
                WriteLog(true, std::wstring());
                std::lock_guard<std::mutex> lk(stateMutex);
                if (!cancelRequested.load()) {
                    // 竞态兜底：取消标志被清掉也不能按完成处理，仍按取消收尾。
                }
                state.store(ScanState::Cancelled);
                return;
            }
            if (!result.roots.empty() || !result.nodes.empty()) {
                FinalizeTree();
                CollectDiagnostics(result.errors, result.skippedSamples, result.excludedSamples);
                if (cancelRequested.load()) {
                    WriteLog(true, std::wstring());
                    result.errors.clear();
                    result.skippedSamples.clear();
                    result.excludedSamples.clear();
                    std::lock_guard<std::mutex> lk(stateMutex);
                    state.store(ScanState::Cancelled);
                    return;
                }
                FillSummary();
                WriteLog(false, std::wstring());
                // 诊断明细已写进日志，结果对象里仍保留错误列表和样本。
                std::lock_guard<std::mutex> lk(stateMutex);
                if (cancelRequested.load()) {
                    state.store(ScanState::Cancelled);
                    return;
                }
                {
                    std::lock_guard<std::mutex> rlk(resultMutex);
                    finishedResult.reset(new ScanResult(result));
                }
                state.store(ScanState::Completed);
            } else {
                std::lock_guard<std::mutex> lk(stateMutex);
                state.store(ScanState::Cancelled);
            }
        } catch (const std::bad_alloc&) {
            {
                std::lock_guard<std::mutex> lk(resultMutex);
                failureMessage = L"内存不足，扫描失败。请减少扫描根或排除大目录后重试。";
            }
            WriteLog(false, L"内存不足");
            std::lock_guard<std::mutex> lk(stateMutex);
            state.store(ScanState::Failed);
        } catch (const std::exception& e) {
            std::wstring msg = L"扫描失败: " + Utf8ToWide(e.what());
            {
                std::lock_guard<std::mutex> lk(resultMutex);
                failureMessage = msg;
            }
            WriteLog(false, msg);
            std::lock_guard<std::mutex> lk(stateMutex);
            state.store(ScanState::Failed);
        } catch (...) {
            {
                std::lock_guard<std::mutex> lk(resultMutex);
                failureMessage = L"扫描失败: 未知错误";
            }
            WriteLog(false, L"未知错误");
            std::lock_guard<std::mutex> lk(stateMutex);
            state.store(ScanState::Failed);
        }
    }
};

Scanner::Scanner() : impl(new Impl()) {}

Scanner::~Scanner() {
    if (impl) {
        // 先触发取消并唤醒等待中的线程，否则 join 可能一直阻塞。
        impl->cancelRequested.store(true);
        impl->paused.store(false);
        impl->queueCv.notify_all();
        impl->pauseCv.notify_all();
        if (impl->controller.joinable()) impl->controller.join();
        delete impl;
        impl = NULL;
    }
}

bool Scanner::Start(const ScanRequest& request, std::wstring* errorOut) {
    if (!impl) return false;
    {
        std::lock_guard<std::mutex> lk(impl->stateMutex);
        ScanState s = impl->state.load();
        if (s == ScanState::Scanning || s == ScanState::Paused || s == ScanState::Cancelling) {
            if (errorOut) *errorOut = L"扫描仍在进行中";
            return false;
        }
    }
    // 状态已是终态，但控制器线程可能还没退干净，先 join 再重开下一轮。
    if (impl->controller.joinable()) impl->controller.join();

    std::lock_guard<std::mutex> lk(impl->stateMutex);
    ScanState s = impl->state.load();
    if (s == ScanState::Scanning || s == ScanState::Paused || s == ScanState::Cancelling) {
        if (errorOut) *errorOut = L"扫描仍在进行中";
        return false;
    }

    impl->request = request;
    // 排除模式先去掉首尾空白和空项，匹配时省得再处理。
    {
        std::vector<std::wstring> clean;
        for (size_t i = 0; i < request.options.excludeDirPatterns.size(); ++i) {
            std::wstring p = Trim(request.options.excludeDirPatterns[i]);
            if (!p.empty()) clean.push_back(p);
        }
        impl->request.options.excludeDirPatterns = clean;
    }
    if (impl->request.options.threads < 1) impl->request.options.threads = 1;
    if (impl->request.options.threads > 32) impl->request.options.threads = 32;
    if (impl->request.options.maxNodes > 0 && impl->request.options.maxNodes < 1000) impl->request.options.maxNodes = 1000;

    impl->result = ScanResult();
    impl->result.options = impl->request.options;
    impl->errors.clear();
    impl->skippedSamples.clear();
    impl->excludedSamples.clear();
    impl->topFiles.clear();
    impl->currentPath.clear();
    impl->fatalError.clear();
    impl->cancelRequested.store(false);
    impl->paused.store(false);
    impl->queue.clear();
    impl->pendingTasks = 0;
    impl->filesFound.store(0);
    impl->dirsScanned.store(0);
    impl->logicalFound.store(0);
    impl->allocatedFound.store(0);
    impl->errorTotal.store(0);
    impl->accessErrorTotal.store(0);
    impl->skippedReparse.store(0);
    impl->excludedDirs.store(0);
    impl->aggregatedFiles.store(0);
    impl->aggregatedBytes.store(0);
    impl->nodesCapped.store(false);
    {
        std::lock_guard<std::mutex> rlk(impl->resultMutex);
        impl->finishedResult.reset();
        impl->failureMessage.clear();
    }
    {
        std::lock_guard<std::mutex> tlk(impl->timeMutex);
        impl->startTime = std::chrono::steady_clock::now();
        impl->pausedAccum = 0.0;
        impl->pauseClock = false;
    }
    impl->state.store(ScanState::Scanning);
    try {
        impl->controller = std::thread(&Impl::Run, impl);
    } catch (const std::exception& e) {
        impl->state.store(ScanState::Failed);
        std::lock_guard<std::mutex> rlk(impl->resultMutex);
        impl->failureMessage = L"无法启动扫描线程: " + Utf8ToWide(e.what());
        if (errorOut) *errorOut = impl->failureMessage;
        return false;
    } catch (...) {
        impl->state.store(ScanState::Failed);
        std::lock_guard<std::mutex> rlk(impl->resultMutex);
        impl->failureMessage = L"无法启动扫描线程";
        if (errorOut) *errorOut = impl->failureMessage;
        return false;
    }
    return true;
}

void Scanner::Pause() {
    if (!impl) return;
    std::lock_guard<std::mutex> lk(impl->stateMutex);
    if (impl->state.load() != ScanState::Scanning) return;
    {
        std::lock_guard<std::mutex> tlk(impl->timeMutex);
        if (!impl->pauseClock) {
            impl->pauseStart = std::chrono::steady_clock::now();
            impl->pauseClock = true;
        }
    }
    impl->paused.store(true);
    impl->state.store(ScanState::Paused);
    impl->pauseCv.notify_all();
}

void Scanner::Resume() {
    if (!impl) return;
    std::lock_guard<std::mutex> lk(impl->stateMutex);
    if (impl->state.load() != ScanState::Paused) return;
    {
        std::lock_guard<std::mutex> tlk(impl->timeMutex);
        if (impl->pauseClock) {
            impl->pausedAccum += std::chrono::duration_cast<std::chrono::duration<double> >(
                std::chrono::steady_clock::now() - impl->pauseStart).count();
            impl->pauseClock = false;
        }
    }
    impl->paused.store(false);
    impl->state.store(ScanState::Scanning);
    impl->pauseCv.notify_all();
}

void Scanner::Cancel() {
    if (!impl) return;
    {
        std::lock_guard<std::mutex> lk(impl->stateMutex);
        ScanState s = impl->state.load();
        if (s != ScanState::Scanning && s != ScanState::Paused) return;
        impl->cancelRequested.store(true);
        impl->paused.store(false);
        impl->state.store(ScanState::Cancelling);
        {
            std::lock_guard<std::mutex> tlk(impl->timeMutex);
            if (impl->pauseClock) {
                impl->pausedAccum += std::chrono::duration_cast<std::chrono::duration<double> >(
                    std::chrono::steady_clock::now() - impl->pauseStart).count();
                impl->pauseClock = false;
            }
        }
    }
    {
        // 清空队列并归零 pendingTasks，配合 cancelRequested 让等待中的线程尽快退出。
        std::lock_guard<std::mutex> lk(impl->queueMutex);
        impl->queue.clear();
        impl->pendingTasks = 0;
    }
    impl->queueCv.notify_all();
    impl->pauseCv.notify_all();
}

void Scanner::Wait() {
    if (!impl) return;
    if (impl->controller.joinable()) {
        // 正常不会从控制器线程里调 Wait，避免自己 join 自己。
        if (impl->controller.get_id() != std::this_thread::get_id()) impl->controller.join();
    }
}

ScanState Scanner::State() const {
    return impl ? impl->state.load() : ScanState::Idle;
}

bool Scanner::IsRunning() const {
    ScanState s = State();
    return s == ScanState::Scanning || s == ScanState::Paused || s == ScanState::Cancelling;
}

ScanProgress Scanner::Progress() const {
    ScanProgress p;
    if (!impl) return p;
    p.state = impl->state.load();
    p.files = impl->filesFound.load();
    p.dirs = impl->dirsScanned.load();
    p.logicalBytes = impl->logicalFound.load();
    p.allocatedBytes = impl->allocatedFound.load();
    p.errors = impl->errorTotal.load();
    p.accessErrors = impl->accessErrorTotal.load();
    p.skippedReparse = impl->skippedReparse.load();
    p.excludedDirs = impl->excludedDirs.load();
    p.aggregatedFiles = impl->aggregatedFiles.load();
    p.aggregatedBytes = impl->aggregatedBytes.load();
    p.elapsedSeconds = impl->ActiveElapsed();
    {
        std::lock_guard<std::mutex> lk(impl->progressMutex);
        p.currentPath = impl->currentPath;
        p.topFiles = impl->topFiles;
    }
    return p;
}

std::unique_ptr<ScanResult> Scanner::TakeResult() {
    if (!impl) return std::unique_ptr<ScanResult>();
    // 结果只能取一次；只有 Completed 状态才返回，取走后 finishedResult 变空。
    std::lock_guard<std::mutex> lk(impl->resultMutex);
    if (impl->state.load() != ScanState::Completed) return std::unique_ptr<ScanResult>();
    std::unique_ptr<ScanResult> out(impl->finishedResult.release());
    return out;
}

std::wstring Scanner::FailureMessage() const {
    if (!impl) return std::wstring();
    std::lock_guard<std::mutex> lk(impl->resultMutex);
    return impl->failureMessage;
}

} // namespace sr
