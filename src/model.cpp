// 文件分类：显示名、快照键和扩展名归类表。
#include "model.h"
#include <unordered_set>

namespace sr {

const wchar_t* CategoryName(FileCategory c) {
    switch (c) {
        case CAT_VIDEO: return L"视频";
        case CAT_IMAGE: return L"图片";
        case CAT_DOCUMENT: return L"文档";
        case CAT_ARCHIVE: return L"压缩包";
        case CAT_PROGRAM: return L"程序";
        case CAT_SYSTEM: return L"系统文件";
        case CAT_OTHER: return L"其他";
        case CAT_FOLDER: return L"文件夹";
        default: return L"其他";
    }
}

const wchar_t* CategoryKey(FileCategory c) {
    switch (c) {
        case CAT_VIDEO: return L"video";
        case CAT_IMAGE: return L"image";
        case CAT_DOCUMENT: return L"document";
        case CAT_ARCHIVE: return L"archive";
        case CAT_PROGRAM: return L"program";
        case CAT_SYSTEM: return L"system";
        case CAT_FOLDER: return L"folder";
        default: return L"other";
    }
}

FileCategory ClassifyExtension(const std::wstring& extLower, DWORD attrs) {
    static const wchar_t* kVideo[] = { L"mp4", L"mkv", L"avi", L"mov", L"wmv", L"flv", L"webm", L"m4v", L"mpg", L"mpeg", L"ts", L"m2ts", L"vob", L"3gp", L"rmvb", L"asf", L"rm", L"mts", L"f4v", NULL };
    static const wchar_t* kImage[] = { L"jpg", L"jpeg", L"png", L"gif", L"bmp", L"webp", L"tif", L"tiff", L"heic", L"ico", L"svg", L"raw", L"psd", L"ai", L"cr2", L"nef", L"arw", L"dng", NULL };
    static const wchar_t* kDocument[] = { L"doc", L"docx", L"xls", L"xlsx", L"ppt", L"pptx", L"pdf", L"txt", L"md", L"rtf", L"csv", L"odt", L"ods", L"odp", L"epub", L"mobi", L"chm", L"log", L"json", L"xml", L"html", L"htm", L"wps", L"pages", L"numbers", L"key", NULL };
    static const wchar_t* kArchive[] = { L"zip", L"rar", L"7z", L"tar", L"gz", L"bz2", L"xz", L"iso", L"cab", L"wim", L"esd", L"tgz", L"zst", L"lz4", L"apk", L"jar", NULL };
    static const wchar_t* kProgram[] = { L"exe", L"com", L"bat", L"cmd", L"ps1", L"scr", L"msi", L"msp", L"dll", L"so", L"lib", L"app", L"appx", L"msix", L"deb", L"rpm", NULL };
    static const wchar_t* kSystem[] = { L"sys", L"drv", L"ocx", L"cpl", L"mui", L"cat", L"inf", L"reg", L"manifest", L"theme", L"lnk", L"pol", L"evtx", L"etl", L"dmp", NULL };
    if (extLower.empty()) return (attrs & FILE_ATTRIBUTE_SYSTEM) ? CAT_SYSTEM : CAT_OTHER;
    for (int i = 0; kVideo[i]; ++i) if (extLower == kVideo[i]) return CAT_VIDEO;
    for (int i = 0; kImage[i]; ++i) if (extLower == kImage[i]) return CAT_IMAGE;
    for (int i = 0; kDocument[i]; ++i) if (extLower == kDocument[i]) return CAT_DOCUMENT;
    for (int i = 0; kArchive[i]; ++i) if (extLower == kArchive[i]) return CAT_ARCHIVE;
    for (int i = 0; kSystem[i]; ++i) if (extLower == kSystem[i]) return CAT_SYSTEM;
    // 程序类扩展名带系统属性时算系统文件，比如系统目录里的 exe/dll。
    for (int i = 0; kProgram[i]; ++i) if (extLower == kProgram[i]) return (attrs & FILE_ATTRIBUTE_SYSTEM) ? CAT_SYSTEM : CAT_PROGRAM;
    if (attrs & FILE_ATTRIBUTE_SYSTEM) return CAT_SYSTEM;
    return CAT_OTHER;
}

} // namespace sr
