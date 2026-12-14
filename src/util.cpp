// 通用工具：字符串/路径/时间格式化、Win32 错误文本、卷信息与带缓冲的文件读写。
#include "util.h"
#include <algorithm>
#include <cwchar>
#include <cctype>
#include <cstdio>
#include <mutex>

namespace sr {

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), NULL, 0);
    if (n <= 0) {
        // UTF-8 解不出来时退回系统 ANSI 代码页，尽量保住内容。
        n = MultiByteToWideChar(CP_ACP, 0, s.data(), (int)s.size(), NULL, 0);
        if (n <= 0) return std::wstring();
        std::wstring out((size_t)n, L'\0');
        MultiByteToWideChar(CP_ACP, 0, s.data(), (int)s.size(), &out[0], n);
        return out;
    }
    std::wstring out((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &out[0], n);
    return out;
}

std::string WideToUtf8(const std::wstring& s) {
    if (s.empty()) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), NULL, 0, NULL, NULL);
    if (n <= 0) return std::string();
    std::string out((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), &out[0], n, NULL, NULL);
    return out;
}

// 只折叠 ASCII 字母，非 ASCII 字符原样保留。
std::wstring ToLower(const std::wstring& s) {
    std::wstring out = s;
    for (size_t i = 0; i < out.size(); ++i) {
        if (out[i] >= L'A' && out[i] <= L'Z') out[i] = (wchar_t)(out[i] - L'A' + L'a');
    }
    return out;
}

// 除 ASCII 空白外也去掉全角空格 U+3000，输入框粘贴的文本常带。
std::wstring Trim(const std::wstring& s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == L' ' || s[a] == L'\t' || s[a] == L'\r' || s[a] == L'\n' || s[a] == 0x3000)) ++a;
    while (b > a && (s[b - 1] == L' ' || s[b - 1] == L'\t' || s[b - 1] == L'\r' || s[b - 1] == L'\n' || s[b - 1] == 0x3000)) --b;
    return s.substr(a, b - a);
}

std::wstring ReplaceAll(std::wstring s, wchar_t from, wchar_t to) {
    for (size_t i = 0; i < s.size(); ++i) if (s[i] == from) s[i] = to;
    return s;
}

std::wstring FormatBytes(u64 bytes, int decimals) {
    const wchar_t* units[] = { L"B", L"KB", L"MB", L"GB", L"TB", L"PB" };
    double v = (double)bytes;
    int u = 0;
    while (v >= 1024.0 && u < 5) { v /= 1024.0; ++u; }
    if (u == 0) {
        wchar_t buf[64];
        swprintf(buf, 64, L"%llu B", (unsigned long long)bytes);
        return buf;
    }
    if (decimals < 0) decimals = 2;
    // 老 MSVCRT 的宽字符 swprintf 会把 %s 当窄字符串，格式串里的中文也靠不住；
    // 这里只让它格式化 ASCII 数字，单位再用 wstring 拼上。
    wchar_t fmt[16], buf[64];
    swprintf(fmt, 16, L"%%.%df", decimals);
    swprintf(buf, 64, fmt, v);
    return std::wstring(buf) + L" " + units[u];
}

// 千分位用循环插逗号，不依赖 CRT 的 %' 分组支持。
std::wstring FormatCount(u64 n) {
    wchar_t raw[32];
    swprintf(raw, 32, L"%llu", (unsigned long long)n);
    std::wstring s(raw), out;
    int len = (int)s.size();
    for (int i = 0; i < len; ++i) {
        if (i > 0 && (len - i) % 3 == 0) out.push_back(L',');
        out.push_back(s[(size_t)i]);
    }
    return out;
}

std::wstring UIntStr(unsigned int n) {
    wchar_t buf[32];
    swprintf(buf, 32, L"%u", n);
    return buf;
}

std::wstring IntStr(int n) {
    wchar_t buf[32];
    swprintf(buf, 32, L"%d", n);
    return buf;
}

std::wstring FormatPercent(double ratio, int decimals) {
    if (decimals < 0) decimals = 1;
    if (ratio < 0) ratio = 0;
    wchar_t fmt[16], buf[64];
    swprintf(fmt, 16, L"%%.%df%%%%", decimals);
    swprintf(buf, 64, fmt, ratio * 100.0);
    return buf;
}

std::wstring FormatDuration(double seconds) {
    if (seconds < 0) seconds = 0;
    wchar_t buf[64];
    if (seconds < 1.0) {
        swprintf(buf, 64, L"%.0f", seconds * 1000.0);
        return std::wstring(buf) + L" 毫秒";
    } else if (seconds < 60.0) {
        swprintf(buf, 64, L"%.1f", seconds);
        return std::wstring(buf) + L" 秒";
    } else if (seconds < 3600.0) {
        int m = (int)(seconds / 60.0);
        int s = (int)(seconds - m * 60.0);
        swprintf(buf, 64, L"%d", m);
        std::wstring out = std::wstring(buf) + L" 分 ";
        swprintf(buf, 64, L"%02d", s);
        out += buf;
        out += L" 秒";
        return out;
    }
    int h = (int)(seconds / 3600.0);
    int m = (int)((seconds - h * 3600.0) / 60.0);
    swprintf(buf, 64, L"%d", h);
    std::wstring out = std::wstring(buf) + L" 时 ";
    swprintf(buf, 64, L"%02d", m);
    out += buf;
    out += L" 分";
    return out;
}

std::wstring FormatDateTime(const FILETIME& ft, bool withTime) {
    if (ft.dwLowDateTime == 0 && ft.dwHighDateTime == 0) return L"—";
    FILETIME lf;
    if (!FileTimeToLocalFileTime(&ft, &lf)) return L"—";
    SYSTEMTIME st;
    if (!FileTimeToSystemTime(&lf, &st)) return L"—";
    wchar_t buf[64];
    if (withTime) swprintf(buf, 64, L"%04d-%02d-%02d %02d:%02d", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute);
    else swprintf(buf, 64, L"%04d-%02d-%02d", st.wYear, st.wMonth, st.wDay);
    return buf;
}

std::wstring NowStamp() {
    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t buf[32];
    swprintf(buf, 32, L"%04d%02d%02d-%02d%02d%02d", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    return buf;
}

std::wstring TrimTrailingSlash(const std::wstring& path) {
    std::wstring p = path;
    while (p.size() > 3 && (p[p.size() - 1] == L'\\' || p[p.size() - 1] == L'/')) p.erase(p.size() - 1);
    if (p.size() == 2 && p[1] == L':') p += L'\\';
    return p;
}

bool IsDriveRoot(const std::wstring& path) {
    if (path.size() == 3 && path[1] == L':' && (path[2] == L'\\' || path[2] == L'/')) {
        wchar_t c = path[0];
        return (c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z');
    }
    return false;
}

std::wstring NormalizePath(const std::wstring& input) {
    std::wstring s = Trim(input);
    if (s.empty()) return s;
    for (size_t i = 0; i < s.size(); ++i) if (s[i] == L'/') s[i] = L'\\';
    bool unc = s.size() >= 2 && s[0] == L'\\' && s[1] == L'\\';
    if (unc) {
        // UNC 前缀后面的重复反斜杠折叠成一个。
        std::wstring out = L"\\\\";
        bool lastSlash = true;
        for (size_t i = 2; i < s.size(); ++i) {
            if (s[i] == L'\\') { if (!lastSlash) out.push_back(L'\\'); lastSlash = true; }
            else { out.push_back(s[i]); lastSlash = false; }
        }
        s = out;
    } else {
        std::wstring out;
        bool lastSlash = false;
        for (size_t i = 0; i < s.size(); ++i) {
            if (s[i] == L'\\') { if (!lastSlash) out.push_back(L'\\'); lastSlash = true; }
            else { out.push_back(s[i]); lastSlash = false; }
        }
        s = out;
    }
    if (s.size() == 2 && s[1] == L':') s += L'\\';
    // 普通目录去掉末尾反斜杠；盘符根和 UNC 共享根保留。
    if (!IsDriveRoot(s)) {
        while (s.size() > 1 && s[s.size() - 1] == L'\\') {
            if (unc) {
                // \\server\share\ 这层要保留：前缀之后只有两个分隔符时不再删。
                int slashes = 0;
                for (size_t i = 2; i < s.size(); ++i) if (s[i] == L'\\') ++slashes;
                if (slashes <= 2) break;
            }
            s.erase(s.size() - 1);
        }
    }
    return s;
}

bool IsPathUnder(const std::wstring& child, const std::wstring& parent) {
    std::wstring c = ToLower(TrimTrailingSlash(child));
    std::wstring p = ToLower(TrimTrailingSlash(parent));
    if (c == p) return true;
    if (p.empty()) return false;
    if (p[p.size() - 1] != L'\\') p += L'\\';
    return c.size() > p.size() && c.compare(0, p.size(), p) == 0;
}

std::wstring JoinPath(const std::wstring& dir, const std::wstring& name) {
    if (dir.empty()) return name;
    if (!dir.empty() && (dir[dir.size() - 1] == L'\\' || dir[dir.size() - 1] == L'/')) return dir + name;
    return dir + L"\\" + name;
}

std::wstring BaseName(const std::wstring& path) {
    std::wstring p = TrimTrailingSlash(path);
    if (IsDriveRoot(p)) return p;
    size_t pos = p.find_last_of(L"\\/");
    if (pos == std::wstring::npos) return p;
    return p.substr(pos + 1);
}

std::wstring ParentPath(const std::wstring& path) {
    std::wstring p = TrimTrailingSlash(path);
    if (IsDriveRoot(p)) return std::wstring();
    size_t pos = p.find_last_of(L'\\');
    if (pos == std::wstring::npos) return std::wstring();
    if (pos == 2 && p.size() > 3 && p[1] == L':') return p.substr(0, 3); // drive root form
    if (pos == 0) return L"\\";
    return p.substr(0, pos);
}

// 长路径统一加 \\?\ 前缀，避免 Win32 API 在 MAX_PATH 处直接失败；UNC 用 \\?\UNC\ 形式。
std::wstring ToExtendedPath(const std::wstring& path) {
    if (path.size() >= 4 && path.compare(0, 4, L"\\\\?\\") == 0) return path;
    if (path.size() >= 2 && path[0] == L'\\' && path[1] == L'\\') return L"\\\\?\\UNC\\" + path.substr(2);
    return L"\\\\?\\" + path;
}

std::wstring ExtractExtensionLower(const std::wstring& name) {
    size_t dot = name.rfind(L'.');
    if (dot == std::wstring::npos || dot == 0 || dot + 1 >= name.size()) return std::wstring();
    std::wstring e = name.substr(dot + 1);
    for (size_t i = 0; i < e.size(); ++i) {
        if (e[i] == L' ' || e[i] == L'.') return std::wstring();
        if (e[i] >= L'A' && e[i] <= L'Z') e[i] = (wchar_t)(e[i] - L'A' + L'a');
    }
    return e;
}

bool WildcardMatchI(const std::wstring& pattern, const std::wstring& text) {
    std::wstring p = ToLower(pattern), t = ToLower(text);
    size_t pi = 0, ti = 0, star = (size_t)-1, mark = 0;
    while (ti < t.size()) {
        if (pi < p.size() && (p[pi] == L'?' || p[pi] == t[ti])) { ++pi; ++ti; }
        else if (pi < p.size() && p[pi] == L'*') { star = pi++; mark = ti; }
        else if (star != (size_t)-1) { pi = star + 1; ti = ++mark; }
        else return false;
    }
    while (pi < p.size() && p[pi] == L'*') ++pi;
    return pi == p.size();
}

// 分隔符兼容半角/全角逗号和分号、换行和空白，粘贴多行也能拆开。
std::vector<std::wstring> SplitList(const std::wstring& text) {
    std::vector<std::wstring> out;
    std::wstring cur;
    for (size_t i = 0; i <= text.size(); ++i) {
        wchar_t c = i < text.size() ? text[i] : L';';
        if (c == L';' || c == L',' || c == L'\n' || c == L'\r' || c == 0xFF1B || c == 0xFF0C || c == L' ' || c == L'\t') {
            std::wstring t = Trim(cur);
            if (!t.empty()) out.push_back(t);
            cur.clear();
        } else cur.push_back(c);
    }
    return out;
}

// 用 FILETIME 往返校验日期，2 月 30 日这类值会被拒掉。
int ParseYmd(const std::wstring& input) {
    std::wstring s = Trim(input);
    if (s.empty()) return 0;
    int y = 0, m = 0, d = 0;
    if (swscanf(s.c_str(), L"%d-%d-%d", &y, &m, &d) != 3 &&
        swscanf(s.c_str(), L"%d/%d/%d", &y, &m, &d) != 3 &&
        swscanf(s.c_str(), L"%4d%2d%2d", &y, &m, &d) != 3) return -1;
    if (y < 1601 || y > 9999 || m < 1 || m > 12 || d < 1 || d > 31) return -1;
    SYSTEMTIME st;
    ZeroMemory(&st, sizeof(st));
    st.wYear = (WORD)y; st.wMonth = (WORD)m; st.wDay = (WORD)d;
    FILETIME ft;
    if (!SystemTimeToFileTime(&st, &ft)) return -1;
    SYSTEMTIME back;
    if (!FileTimeToSystemTime(&ft, &back)) return -1;
    if (back.wYear != st.wYear || back.wMonth != st.wMonth || back.wDay != st.wDay) return -1;
    return y * 10000 + m * 100 + d;
}

std::wstring FormatYmd(int ymd) {
    if (ymd <= 0) return std::wstring();
    wchar_t buf[32];
    swprintf(buf, 32, L"%04d-%02d-%02d", ymd / 10000, (ymd / 100) % 100, ymd % 100);
    return buf;
}

int FileTimeToLocalYmd(const FILETIME& ft) {
    if (ft.dwLowDateTime == 0 && ft.dwHighDateTime == 0) return 0;
    FILETIME lf;
    if (!FileTimeToLocalFileTime(&ft, &lf)) return 0;
    SYSTEMTIME st;
    if (!FileTimeToSystemTime(&lf, &st)) return 0;
    return (int)st.wYear * 10000 + (int)st.wMonth * 100 + (int)st.wDay;
}

std::wstring FileTimeToLocalIso(const FILETIME& ft) {
    if (ft.dwLowDateTime == 0 && ft.dwHighDateTime == 0) return std::wstring();
    FILETIME lf;
    if (!FileTimeToLocalFileTime(&ft, &lf)) return std::wstring();
    SYSTEMTIME st;
    if (!FileTimeToSystemTime(&lf, &st)) return std::wstring();
    wchar_t buf[40];
    swprintf(buf, 40, L"%04d-%02d-%02dT%02d:%02d:%02d", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    return buf;
}

// 路径超过缓冲时翻倍重试，直到 GetModuleFileNameW 不再截断。
std::wstring ExeDirectory() {
    std::vector<wchar_t> buf(1024);
    for (;;) {
        DWORD n = GetModuleFileNameW(NULL, &buf[0], (DWORD)buf.size());
        if (n == 0) return L".";
        if (n < buf.size() - 1) {
            std::wstring p(&buf[0], n);
            size_t pos = p.find_last_of(L"\\/");
            return pos == std::wstring::npos ? L"." : p.substr(0, pos);
        }
        buf.resize(buf.size() * 2);
    }
}

std::wstring EnsureLogDirectory() {
    std::wstring dir = JoinPath(ExeDirectory(), L"logs");
    CreateDirectoryW(dir.c_str(), NULL);
    return dir;
}

std::string Win32ErrorText(DWORD code) {
    std::wstring msg = FormatWin32Message(code);
    return WideToUtf8(msg);
}

// FormatMessageW 的文本常带尾部换行，Trim 掉；查不到消息就退回错误码。
std::wstring FormatWin32Message(DWORD code) {
    if (code == 0) return std::wstring();
    wchar_t* buf = NULL;
    DWORD n = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                             NULL, code, 0, (LPWSTR)&buf, 0, NULL);
    std::wstring out;
    if (n && buf) {
        out.assign(buf, n);
        LocalFree(buf);
        out = Trim(out);
    }
    if (out.empty()) {
        wchar_t tmp[32];
        swprintf(tmp, 32, L"%lu", (unsigned long)code);
        out = std::wstring(L"Win32 错误 ") + tmp;
    }
    return out;
}

std::wstring SystemDrive() {
    wchar_t winDir[MAX_PATH + 1];
    UINT n = GetWindowsDirectoryW(winDir, MAX_PATH);
    if (n >= 3 && winDir[1] == L':') {
        std::wstring root;
        root.push_back(winDir[0]);
        root += L":\\";
        return root;
    }
    wchar_t sysDir[MAX_PATH + 1];
    n = GetSystemDirectoryW(sysDir, MAX_PATH);
    if (n >= 3 && sysDir[1] == L':') {
        std::wstring root;
        root.push_back(sysDir[0]);
        root += L":\\";
        return root;
    }
    return L"C:\\";
}

VolumeInfo QueryVolumeInfo(const std::wstring& path) {
    VolumeInfo v;
    if (path.empty()) return v;
    std::wstring full = path;
    if (!IsDriveRoot(full)) full = TrimTrailingSlash(full);
    wchar_t volRoot[MAX_PATH * 4];
    if (full.size() < MAX_PATH * 4 && GetVolumePathNameW(full.c_str(), volRoot, MAX_PATH * 4)) {
        v.rootPath = volRoot;
    } else {
        v.rootPath = ParentPath(full);
        if (v.rootPath.empty() && full.size() >= 2 && full[1] == L':') {
            v.rootPath.clear(); v.rootPath.push_back(full[0]); v.rootPath += L":\\";
        }
    }
    if (v.rootPath.empty()) v.rootPath = full;
    ULARGE_INTEGER avail, total, freeBytes;
    if (GetDiskFreeSpaceExW(v.rootPath.c_str(), &avail, &total, &freeBytes)) {
        v.totalBytes = (u64)total.QuadPart;
        v.freeBytes = (u64)avail.QuadPart;
    }
    v.driveType = GetDriveTypeW(v.rootPath.c_str());
    wchar_t label[MAX_PATH + 1] = {0};
    wchar_t fs[MAX_PATH + 1] = {0};
    if (GetVolumeInformationW(v.rootPath.c_str(), label, MAX_PATH, NULL, NULL, NULL, fs, MAX_PATH)) v.label = label;
    if (v.driveType == DRIVE_REMOVABLE) v.typeName = L"可移动磁盘";
    else if (v.driveType == DRIVE_FIXED) v.typeName = L"本地磁盘";
    else if (v.driveType == DRIVE_REMOTE) v.typeName = L"网络驱动器";
    else if (v.driveType == DRIVE_CDROM) v.typeName = L"光盘驱动器";
    else if (v.driveType == DRIVE_RAMDISK) v.typeName = L"RAM 磁盘";
    else v.typeName = L"磁盘";
    return v;
}

std::vector<DriveInfo> EnumerateDrives() {
    std::vector<DriveInfo> drives;
    std::wstring sys = SystemDrive();
    wchar_t buf[512];
    DWORD n = GetLogicalDriveStringsW(511, buf);
    if (n == 0) return drives;
    // 只列固定盘和可移动盘；空读卡器可能查不到容量，下面用 ready 标记。
    for (const wchar_t* p = buf; *p; p += wcslen(p) + 1) {
        std::wstring root(p);
        if (root.size() < 2 || root[1] != L':') continue;
        if (root.size() == 2) root += L'\\';
        UINT type = GetDriveTypeW(root.c_str());
        if (type != DRIVE_FIXED && type != DRIVE_REMOVABLE) continue;
        DriveInfo d;
        d.letter = root[0];
        if (d.letter >= L'a' && d.letter <= L'z') d.letter = (wchar_t)(d.letter - L'a' + L'A');
        // 盘符统一成大写 X:\ 形式。
        wchar_t canon[4] = { d.letter, L':', L'\\', 0 };
        d.root = canon;
        d.volume = QueryVolumeInfo(d.root);
        d.volume.rootPath = d.root;
        ULARGE_INTEGER avail, total, freeBytes;
        d.ready = GetDiskFreeSpaceExW(d.root.c_str(), &avail, &total, &freeBytes) != FALSE;
        if (d.ready) {
            d.volume.totalBytes = (u64)total.QuadPart;
            d.volume.freeBytes = (u64)avail.QuadPart;
        }
        d.system = (ToLower(d.root) == ToLower(sys));
        drives.push_back(d);
    }
    std::sort(drives.begin(), drives.end(), [](const DriveInfo& a, const DriveInfo& b) { return a.root < b.root; });
    return drives;
}

bool IsSystemDrive(const std::wstring& root) {
    return ToLower(TrimTrailingSlash(root)) == ToLower(TrimTrailingSlash(SystemDrive()));
}

FileSink::FileSink() : handle(INVALID_HANDLE_VALUE), good(false) {}
FileSink::~FileSink() { Close(); }

bool FileSink::Open(const std::wstring& path, bool utf8Bom) {
    Close();
    handle = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (handle == INVALID_HANDLE_VALUE) { good = false; return false; }
    buffer.clear();
    buffer.reserve(1 << 20);
    good = true;
    if (utf8Bom) {
        const unsigned char bom[3] = { 0xEF, 0xBB, 0xBF };
        Write(bom, 3);
    }
    return good;
}

bool FileSink::Flush() {
    if (handle == INVALID_HANDLE_VALUE) { good = false; return false; }
    // WriteFile 可能只写一部分，循环到写完；失败后 good=false，后续写入直接忽略。
    size_t off = 0;
    while (off < buffer.size()) {
        DWORD wrote = 0;
        DWORD chunk = (DWORD)std::min<size_t>(buffer.size() - off, 1 << 20);
        if (!WriteFile(handle, &buffer[off], chunk, &wrote, NULL) || wrote == 0) { good = false; return false; }
        off += wrote;
    }
    buffer.clear();
    return true;
}

void FileSink::Write(const void* data, size_t len) {
    if (!good || len == 0) return;
    const unsigned char* p = (const unsigned char*)data;
    // 大块数据先刷缓冲再直接写，小数据攒到 1MB 再落盘。
    if (len >= (1 << 20)) {
        if (!Flush()) return;
        size_t off = 0;
        while (off < len) {
            DWORD wrote = 0;
            DWORD chunk = (DWORD)std::min<size_t>(len - off, 1 << 20);
            if (!WriteFile(handle, p + off, chunk, &wrote, NULL) || wrote == 0) { good = false; return; }
            off += wrote;
        }
        return;
    }
    buffer.insert(buffer.end(), p, p + len);
    if (buffer.size() >= (1 << 20)) Flush();
}

bool FileSink::Close() {
    if (handle != INVALID_HANDLE_VALUE) {
        Flush();
        CloseHandle(handle);
        handle = INVALID_HANDLE_VALUE;
    }
    buffer.clear();
    return good;
}

FileSource::FileSource() : handle(INVALID_HANDLE_VALUE), pos(0), len(0), good(false) {}
FileSource::~FileSource() { Close(); }

bool FileSource::Open(const std::wstring& path) {
    Close();
    handle = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (handle == INVALID_HANDLE_VALUE) { good = false; return false; }
    buffer.resize(1 << 20);
    pos = 0; len = 0; good = true;
    return true;
}

void FileSource::Close() {
    if (handle != INVALID_HANDLE_VALUE) { CloseHandle(handle); handle = INVALID_HANDLE_VALUE; }
    pos = 0; len = 0;
}

bool FileSource::Fill(size_t need) {
    if (!good) return false;
    if (len - pos >= need) return true;
    if (buffer.size() < need) buffer.resize(need);
    if (pos > 0) {
        size_t rem = len - pos;
        if (rem > 0) memmove(&buffer[0], &buffer[pos], rem);
        len = rem;
        pos = 0;
    }
    while (len < need) {
        DWORD got = 0;
        DWORD chunk = (DWORD)std::min<size_t>(buffer.size() - len, 1 << 20);
        if (!ReadFile(handle, &buffer[len], chunk, &got, NULL) || got == 0) { good = false; return false; }
        len += got;
    }
    return true;
}

bool FileSource::Read(void* data, size_t lenWanted) {
    if (!good) return false;
    if (lenWanted == 0) return true;
    if (lenWanted > buffer.size()) {
        // 大块读取：先把缓冲里剩下的吐出去，再直接读目标内存。
        size_t avail = len - pos;
        unsigned char* out = (unsigned char*)data;
        if (avail > 0) { memcpy(out, &buffer[pos], avail); out += avail; lenWanted -= avail; pos = len; }
        while (lenWanted > 0) {
            DWORD got = 0;
            DWORD chunk = (DWORD)std::min<size_t>(lenWanted, 1 << 20);
            if (!ReadFile(handle, out, chunk, &got, NULL) || got == 0) { good = false; return false; }
            out += got; lenWanted -= got;
        }
        return true;
    }
    if (!Fill(lenWanted)) return false;
    memcpy(data, &buffer[pos], lenWanted);
    pos += lenWanted;
    return true;
}

} // namespace sr
