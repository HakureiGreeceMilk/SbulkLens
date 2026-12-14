#pragma once
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#ifndef WINVER
#define WINVER 0x0601
#endif

#include <windows.h>
#include <string>
#include <vector>
#include <cstdint>

namespace sr {

typedef uint64_t u64;

std::wstring Utf8ToWide(const std::string& s);
std::string WideToUtf8(const std::wstring& s);
std::wstring ToLower(const std::wstring& s);
std::wstring Trim(const std::wstring& s);
std::wstring ReplaceAll(std::wstring s, wchar_t from, wchar_t to);

std::wstring FormatBytes(u64 bytes, int decimals = 2);
std::wstring FormatCount(u64 n);
std::wstring UIntStr(unsigned int n);
std::wstring IntStr(int n);
std::wstring FormatPercent(double ratio, int decimals = 1);
std::wstring FormatDuration(double seconds);
std::wstring FormatDateTime(const FILETIME& ft, bool withTime = true);
std::wstring NowStamp();

std::wstring NormalizePath(const std::wstring& input);
std::wstring JoinPath(const std::wstring& dir, const std::wstring& name);
std::wstring BaseName(const std::wstring& path);
std::wstring ParentPath(const std::wstring& path);
// 转成 \\?\ 扩展路径，绕开 MAX_PATH 限制；UNC 路径走 \\?\UNC\ 前缀。
std::wstring ToExtendedPath(const std::wstring& path);
std::wstring ExtractExtensionLower(const std::wstring& name);
std::wstring TrimTrailingSlash(const std::wstring& path);
bool IsDriveRoot(const std::wstring& path);
bool IsPathUnder(const std::wstring& child, const std::wstring& parent);
bool WildcardMatchI(const std::wstring& pattern, const std::wstring& text);

std::vector<std::wstring> SplitList(const std::wstring& text);
int ParseYmd(const std::wstring& text);
std::wstring FormatYmd(int ymd);
int FileTimeToLocalYmd(const FILETIME& ft);
std::wstring FileTimeToLocalIso(const FILETIME& ft);

std::wstring ExeDirectory();
std::wstring EnsureLogDirectory();
std::wstring FormatWin32Message(DWORD code);
std::string Win32ErrorText(DWORD code);

struct VolumeInfo {
    std::wstring rootPath;
    std::wstring label;
    std::wstring typeName;
    u64 totalBytes;
    u64 freeBytes;
    UINT driveType;
    VolumeInfo() : totalBytes(0), freeBytes(0), driveType(0) {}
};

struct DriveInfo {
    wchar_t letter;
    std::wstring root;
    VolumeInfo volume;
    // ready 为 false 表示盘符在但读不到容量，比如空读卡器。
    bool ready;
    bool system;
    DriveInfo() : letter(0), ready(false), system(false) {}
};

std::vector<DriveInfo> EnumerateDrives();
std::wstring SystemDrive();
VolumeInfo QueryVolumeInfo(const std::wstring& path);
bool IsSystemDrive(const std::wstring& root);

// 带缓冲的二进制/文本文件读写，路径用宽字符。
// 写入失败后 good 变为 false，后续写入直接丢弃，结束时用 ok() 检查。
class FileSink {
public:
    FileSink();
    ~FileSink();
    bool Open(const std::wstring& path, bool utf8Bom = false);
    void Write(const void* data, size_t len);
    void Write(const std::string& s) { if (!s.empty()) Write(s.data(), s.size()); }
    bool Close();
    bool ok() const { return good; }
private:
    FileSink(const FileSink&);
    FileSink& operator=(const FileSink&);
    bool Flush();
    HANDLE handle;
    std::vector<unsigned char> buffer;
    bool good;
};

class FileSource {
public:
    FileSource();
    ~FileSource();
    bool Open(const std::wstring& path);
    bool Read(void* data, size_t len);
    void Close();
    bool ok() const { return good; }
private:
    FileSource(const FileSource&);
    FileSource& operator=(const FileSource&);
    bool Fill(size_t need);
    HANDLE handle;
    std::vector<unsigned char> buffer;
    size_t pos;
    size_t len;
    bool good;
};

} // namespace sr
