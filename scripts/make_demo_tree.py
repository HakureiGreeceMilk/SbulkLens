"""Create a mixed sample tree inside tests/demo_tree for screenshots and manual smoke tests.

All files are synthetic and stay inside the project directory. Large binaries are created
with truncate() so they are fast to make.
"""
from pathlib import Path
import ctypes
import os

ROOT = Path(__file__).resolve().parent.parent
DEMO = ROOT / "tests" / "demo_tree"


def touch(rel, size, fill=None):
    p = DEMO / rel
    p.parent.mkdir(parents=True, exist_ok=True)
    with open(p, "wb") as f:
        if fill is not None:
            f.write(fill)
        if size > 0:
            f.truncate(size)
    return p


def main():
    if DEMO.exists():
        import shutil
        shutil.rmtree(DEMO)
    DEMO.mkdir(parents=True)

    # Media
    touch("00_Media/电影/星际旅程_2026.mp4", 80 * 1024 * 1024)
    touch("00_Media/电影/预告片.mp4", 12 * 1024 * 1024)
    touch("00_Media/电影/幕后花絮.mkv", 18 * 1024 * 1024)
    touch("00_Media/视频/家庭录像.mov", 35 * 1024 * 1024)
    for i, mb in enumerate([4, 3, 6, 2, 5, 3]):
        touch(f"00_Media/Photos/2026/IMG_10{i:02d}.jpg", mb * 1024 * 1024)
    touch("00_Media/Photos/2026/全家福.png", 6 * 1024 * 1024)
    touch("00_Media/Music/专辑/01_晨光.flac", 28 * 1024 * 1024)
    touch("00_Media/Music/专辑/02_远行.flac", 22 * 1024 * 1024)
    touch("00_Media/Music/专辑/03_城市.mp3", 8 * 1024 * 1024)

    # Documents
    touch("01_Documents/工作报告_2026.pdf", 3500 * 1024)
    touch("01_Documents/财务预算.xlsx", 1400 * 1024)
    touch("01_Documents/项目计划.docx", 800 * 1024)
    touch("01_Documents/会议纪要.txt", 0, ("会议纪要\n" * 2000).encode("utf-8"))
    touch("01_Documents/Manuals/使用手册.pdf", 18 * 1024 * 1024)
    touch("01_Documents/Manuals/参考手册.pdf", 16 * 1024 * 1024)
    touch("01_Documents/Ebook/架构设计.epub", 2 * 1024 * 1024)
    touch("01_Documents/Ebook/notes.md", 0, ("# notes\n" * 500).encode("utf-8"))

    # Archives
    touch("02_Archives/backup_2026.zip", 60 * 1024 * 1024)
    touch("02_Archives/old_projects.7z", 22 * 1024 * 1024)
    touch("02_Archives/installer.iso", 45 * 1024 * 1024)
    touch("02_Archives/archive.tar.gz", 6 * 1024 * 1024)

    # Programs
    touch("03_Apps/studio.exe", 18 * 1024 * 1024)
    touch("03_Apps/helper.dll", 4 * 1024 * 1024)
    touch("03_Apps/runtime.msi", 9 * 1024 * 1024)
    touch("03_Apps/python.exe", 6 * 1024 * 1024)
    touch("03_Apps/game/engine.dll", 11 * 1024 * 1024)
    touch("03_Apps/game/game.exe", 24 * 1024 * 1024)

    # Projects
    touch("04_Projects/SbulkLens/src/main.cpp", 0, b"int main() { return 0; }\n" * 300)
    touch("04_Projects/SbulkLens/src/scanner.cpp", 0, b"// scanner\n" * 800)
    touch("04_Projects/SbulkLens/README.md", 0, "# sample\n".encode("utf-8") * 300)
    touch("04_Projects/data/bigtable.bin", 30 * 1024 * 1024)
    touch("04_Projects/data/dataset_2026.csv", 12 * 1024 * 1024)
    for i in range(80):
        touch(f"04_Projects/cache/cache_{i:03d}.tmp", 128 * 1024)

    # System-like files
    touch("05_System/system.sys", 2 * 1024 * 1024)
    touch("05_System/driver.drv", 1500 * 1024)
    touch("05_System/config.dat", 200 * 1024)
    touch("05_System/logs/应用日志.log", 1024 * 1024)
    touch("05_System/pagefile_info.bin", 8 * 1024 * 1024)

    # Misc
    touch("06_Misc/下载/archive.zip", 4 * 1024 * 1024)
    touch("06_Misc/下载/setup.exe", 3 * 1024 * 1024)
    touch("06_Misc/temp.tmp", 800 * 1024)
    touch("06_Misc/readme.txt", 0, ("readme\n" * 100).encode("utf-8"))
    touch("06_Misc/other.dat", 3 * 1024 * 1024)

    # Hidden + system attributes for visibility-filter tests
    f1 = touch("06_Misc/secret.tmp", 500 * 1024)
    ctypes.windll.kernel32.SetFileAttributesW(str(f1), 0x02)  # FILE_ATTRIBUTE_HIDDEN
    f2 = touch("05_System/boot.sys", 600 * 1024)
    ctypes.windll.kernel32.SetFileAttributesW(str(f2), 0x04 | 0x02)  # SYSTEM | HIDDEN
    total = 0
    count = 0
    for p in DEMO.rglob("*"):
        if p.is_file():
            total += p.stat().st_size
            count += 1
    print(f"Demo tree: {DEMO}")
    print(f"Files: {count}, logical size: {total / (1024 * 1024):.1f} MB")


if __name__ == "__main__":
    main()
