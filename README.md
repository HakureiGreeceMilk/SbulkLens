# SbulkLens — 快速、不卡死的可视化磁盘空间分析器


> **AI 辅助开发声明**：本项目由 AI 编程助手辅助开发；作者 Showayo 进行了后续部分代码的编写与调整、测试及 Bug 修复，并对最终实现与发布负责。详见文末[开发声明](#开发声明)。

SbulkLens 是一个轻量、响应迅速的 Windows 原生磁盘空间分析工具：选择盘符、文件夹或“所有本地磁盘”，在后台递归扫描目录树，并用可下钻的 Squarified Treemap 展示目录与文件的占用情况。扫描过程不会阻塞界面，可随时拖动、暂停、继续或取消。

> 本项目为独立实现，与 SpaceSniffer 没有关联，也未使用其源码、图标、名称或界面素材。
> 
> 介绍视频：https://www.bilibili.com/video/BV1C1UNzoE7o

![SbulkLens 主界面](docs/screenshots/treemap.png)

## 功能

### 扫描
- 自动枚举本地磁盘与可移动磁盘，显示盘符、卷标、类型、总容量与可用空间。
- 扫描范围：系统盘（默认）、任意盘符、所有本地磁盘汇总；也可添加多个自定义文件夹作为扫描根，嵌套或重复的根会自动去重。
- 命令行启动：`SbulkLens.exe --scan "C:\"` 或 `--scan "D:\SomeFolder"`。
- 后台线程池 + 目录任务队列；UI 线程只读取进度快照。支持暂停/继续与即时取消。
- 使用宽字符 Win32 API（`FindFirstFileExW`、`\\?\` 长路径），支持 Unicode 与超过 MAX_PATH 的路径。
- 默认不跟随符号链接、junction 与重解析点，跳过并计数。
- 权限不足、路径消失等错误不会中断扫描，会计入错误数并写入日志。
- **默认不聚合**：节点上限为 `0`；可在设置中启用按节点或按层聚合，以换取更低的内存或绘制开销。
- 同时统计逻辑大小与占用空间，可按需切换 Treemap 的面积口径。

### Treemap 与交互
- 自绘 Squarified Treemap，矩形面积与大小成比例；支持嵌套显示、目录下钻，以及面包屑/后退/向上返回。
- 按视频、图片、文档、压缩包、程序、系统文件、其他、文件夹分类着色并显示图例。
- 大矩形显示名称与大小；小矩形不显示文字，但悬浮仍可查看信息。
- 悬浮提示包含名称、完整路径、大小、占父级比例、文件数与类型。
- 右键菜单：
  - 打开文件 / 打开文件夹
  - 打开所在文件夹（对文件会打开父目录并选中文件；对文件夹会打开父目录并选中该文件夹）
  - 复制路径
  - 查看属性
  - 移到回收站（仅本地固定/可移动磁盘上的真实节点，二次确认，只走回收站）
- 左侧目录树、“最大文件”列表与 Treemap 联动；点击“最大文件”条目可定位。

### 主界面
- 顶部工具栏：扫描范围、扫描、暂停/继续、取消、添加文件夹、过滤、导出、刷新。
- 左侧：后退/向上、面包屑、目录树、最大文件。
- 中间：Treemap 主区域；扫描期间显示进度、当前路径、实时大小、文件数、目录数、速度与 Top 文件。
- 右侧：扫描摘要、项目详情、颜色图例。
- 底部状态栏与原生菜单栏；常用快捷键见文末。

### 过滤与设置（Ctrl+F）
- 最小文件大小、包含/排除扩展名、隐藏/系统文件、修改日期范围。
- 排除目录名：每行一个，支持 `*` / `?` 通配符；下次扫描或刷新生效。
- 线程数 1–32：下次扫描生效。
- 节点上限（扫描期聚合）与每层显示上限（显示期聚合）：默认均为 `0`，不产生聚合节点。
- 过滤条件、大小口径与每层显示上限会立即作用于当前视图；线程数、排除目录等扫描设置在下次扫描/刷新时生效。

### 导出与快照
- 当前视图（受过滤影响）或完整扫描可导出为 **CSV**（UTF-8 BOM）或 **JSON**，包含路径、名称、类型、逻辑/占用大小、文件/目录数、占比、深度、类别、扩展名、修改时间及聚合/虚拟根标记等字段。
- 当前 Treemap 可导出为 **PNG**。
- 扫描快照保存/加载为 `.srap` 文件，带格式版本、长度与索引校验；损坏或不支持的快照会被拒绝。

### 其他
- 日志保存在可执行文件同目录的 `logs` 下，可通过“文件 → 打开日志文件夹”打开。
- 右侧颜色图例底部与“关于 SbulkLens”对话框末尾有一行装饰文字“少女祈祷中....”。
- 关闭窗口时如正在扫描会先确认，取消并等待线程安全退出后退出程序。

更多界面截图见 [docs/screenshots](docs/screenshots)：
扫描中（[scanning.png](docs/screenshots/scanning.png)）、下钻（[nested_drill.png](docs/screenshots/nested_drill.png)）、过滤设置（[filter_dialog.png](docs/screenshots/filter_dialog.png)）、悬浮提示（[tooltip.png](docs/screenshots/tooltip.png)）、全盘无聚合（[full_scan_no_aggregation.png](docs/screenshots/full_scan_no_aggregation.png)）、右键菜单（[context_menu.png](docs/screenshots/context_menu.png)）。

![默认不聚合的全盘扫描](docs/screenshots/full_scan_no_aggregation.png)

## 技术栈

- **C++ + Win32 API + GDI+**：界面与 Treemap 全部自绘，不依赖 Qt、Electron 等第三方 GUI 框架。
- 官方编译器方案统一为 **Clang + Full LTO**（`-std=c++20 -O3 -flto -fuse-ld=lld`，LLD 链接器），搭配 MinGW-w64 头文件与系统库，并静态链接 C++ 运行时；GCC / MSVC 非官方发布配置。
- **CMake**（≥ 3.16，`clang-lto` 预设需 ≥ 3.20）或官方 PowerShell 脚本 `scripts/build.ps1`（直接调用 `clang++` + `ld.lld`）构建，Windows GUI 子系统。
- 运行时仅依赖 Windows 组件：Win32 API、GDI+、Common Controls v6、Shell/COM；无需额外 DLL。

## 目录结构

```text
SbulkLens/
├─ CMakeLists.txt
├─ CMakePresets.json           # Clang-LTO CMake 配置预设
├─ README.md
├─ .gitignore
├─ src/
│  ├─ main.cpp                 # 程序入口、DPI 感知、COM/Common Controls/GDI+ 初始化、命令行
│  ├─ commands.h               # 工具栏/菜单/右键命令 ID
│  ├─ util.{h,cpp}             # 路径、UTF-8、格式化、长路径、驱动器枚举、缓冲 IO
│  ├─ model.{h,cpp}            # Node、ScanResult、类别分类
│  ├─ scanner.{h,cpp}          # 线程池扫描、暂停/取消、进度、重解析点/错误、聚合、日志
│  ├─ filter.{h,cpp}           # 过滤选项、视图树、Top 文件、内存移除子树
│  ├─ treemap.{h,cpp}          # Squarified 布局、场景、命中测试
│  ├─ theme.h / render.{h,cpp} # 主题、GDI+ 绘制、PNG 导出
│  ├─ snapshot.{h,cpp}         # .srap 快照读写与校验
│  ├─ export.{h,cpp}           # CSV/JSON 导出
│  ├─ toolbar.{h,cpp}          # 自绘顶部工具栏
│  ├─ treemap_window.{h,cpp}   # Treemap 窗口、缓存位图、tooltip、扫描进度
│  ├─ filter_dialog.{h,cpp}    # 过滤与扫描设置窗口
│  ├─ main_window.{h,cpp}      # 主窗口状态与命令、范围管理、文件操作、导出
│  └─ main_window_ui.cpp       # 界面布局与绘制
├─ resources/
│  ├─ sbulklens.rc / sbulklens.ico / app.manifest
├─ tests/
│  └─ test_core.cpp            # 核心自动化测试（166 项断言）
├─ scripts/
│  ├─ build.ps1                # Clang + Full LTO（LLD）官方构建脚本
│  ├─ cmake_set_integrity.cmake
│  ├─ test_core.ps1            # 运行核心测试
│  ├─ gui_smoke_test.ps1       # GUI 烟雾测试
│  ├─ make_demo_tree.py        # 生成演示数据（仅标准库）
│  └─ generate_icon.py         # 生成图标（需 Pillow）
├─ docs/screenshots/           # README 截图
├─ SbulkLens.exe               # 预编译可执行文件
├─ dist/                       # build.ps1 输出目录
└─ build/                      # 本地构建/测试临时目录（不提交）
```

## 构建

官方编译器规范：**Clang + Full LTO（C++20）**，链接器固定为 **LLD**（`-fuse-ld=lld`），优化参数为 `-O3 -flto`。

环境要求：Windows 10/11 x64，以及：
- **LLVM Clang**（含 `clang++.exe` 与 `ld.lld.exe`，发布实测 Clang 23.1.8）：MSYS2 `mingw-w64-ucrt-x86_64-clang` / `lld`，或 LLVM 官方包。
- **MinGW-w64 头文件、系统库与 `windres`**：为 Clang 提供 `windows.h`、Win32 导入库与资源编译器；C++ 运行库默认静态链接，生成的 exe 不依赖 `libstdc++-6.dll` 等 MinGW DLL。
- CMake 方式另需 CMake（≥ 3.16，使用 `CMakePresets.json` 需 ≥ 3.20）与 `mingw32-make`。

### 方式 A：CMake（Clang-LTO 预设）

```powershell
cmake --preset clang-lto
cmake --build --preset clang-lto --parallel 4
ctest --test-dir build-cmake/clang-lto --output-on-failure
```

说明：
- `CMakeLists.txt` 检测到 Clang 时会自动为全部目标加上 `-O3 -flto` 编译选项和 `-flto -fuse-ld=lld` 链接选项，统一使用 **C++20**（不再回退 C++11）。
- 预设输出目录为 `build-cmake/clang-lto`，生成 `bin\SbulkLens.exe` 与 `bin\sbulklens_tests.exe`。若 `clang++` 不在 `PATH`，可在 `CMakePresets.json` 中填写其绝对路径。
- MinGW 目标下由 `CMakeLists.txt` 的自定义命令调用 `windres` 编译资源；源码为 UTF-8 无 BOM。

### 方式 B：PowerShell 构建脚本（官方推荐，无需 CMake）

```powershell
powershell -ExecutionPolicy Bypass -File scripts\build.ps1 -Clean -StopRunning
```

- 默认使用 `PATH` 中的 `clang++.exe`（找不到时依次尝试 `C:\Program Files\LLVM\bin`、MSYS2 `ucrt64`/`mingw64`），并强制要求同目录或 `PATH` 下存在 `ld.lld.exe`。
- 默认 Clang 使用自身 sysroot，链接时带 `-static-libgcc -static-libstdc++` 保证无 MinGW 运行时 DLL 依赖。
- 可选参数（当 Clang 与 MinGW 库分属不同前缀、需显式配对时）：
  - `-ClangBin <clang++路径或所在bin目录>`（或环境变量 `SBULKLENS_CLANGXX`）：指定 Clang。
  - `-MingwSysroot <MinGW根目录>`（或 `SBULKLENS_MINGW_SYSROOT`）：显式指定头文件与库根目录；此时以 `-nostdlib` 精确链接 `crt2u.o` 和静态 `libstdc++.a` / `libgcc.a`。
  - `-Windres <windres.exe路径>`、`-WindresCpp <gcc预处理器路径>`：避免 `windres` 误调用其他环境（如不同运行库前缀）下的 `gcc`。
- 输出：`dist\SbulkLens.exe` 与 `build\sbulklens_tests.exe`，并自动将根目录预编译的 `SbulkLens.exe` 同步为本次 Clang-LTO 产物。
- `-StopRunning` 会在构建前关闭已运行的 SbulkLens，避免 exe 被占用导致链接失败。

## 运行

可直接运行仓库根目录的 `SbulkLens.exe`；若从源码构建，可执行文件位于 `dist\SbulkLens.exe`（方式 B）或 `build-cmake/clang-lto/bin/SbulkLens.exe`（方式 A）。

```powershell
.\SbulkLens.exe
# 或启动后立即扫描指定范围
.\SbulkLens.exe --scan "C:\"
.\SbulkLens.exe --scan "D:\SomeFolder"
```

1. 在“扫描范围”下拉框中选择系统盘、任意盘符或“所有本地磁盘（汇总）”，也可通过“添加文件夹”添加多个根。
2. 点击“扫描”。扫描中可拖动窗口、暂停/继续或取消。
3. 扫描完成后：
   - 单击目录矩形进入该目录；通过面包屑、后退或向上按钮返回。
   - 悬浮矩形查看 tooltip；单击文件矩形在右侧查看详情。
   - 右键矩形可打开、定位、复制路径、查看属性或移到回收站。
   - 通过“过滤”调整条件，通过“导出”导出 CSV/JSON/PNG，或保存/加载扫描快照。
   - 左侧目录树与“最大文件”列表可与 Treemap 联动定位。
4. 菜单“文件 → 打开日志文件夹”可查看扫描日志；日志保存在 exe 所在目录的 `logs` 下。

### 过滤与统计口径
- 默认“节点上限 = 0”且“每层显示上限 = 0”：扫描与 Treemap 均不产生“其他”聚合节点，所有节点保持原样。
- 最小文件大小按当前“大小口径”（逻辑大小/占用空间）比较文件节点。
- 目录始终保留在视图中，除非：被隐藏/系统过滤排除，或其子树在扩展名/大小/日期过滤后没有任何匹配文件。
- 由节点上限触发的聚合节点（`其他（N 项）`）不保留逐文件扩展名/日期，因此在过滤视图中只受最小大小与可见性条件约束，不参与扩展名与日期筛选。界面显示用的“其他 N 项”只影响绘制，不影响导出与过滤统计。
- 排除目录在扫描阶段生效；修改后需“刷新”或重新“扫描”。线程数同理。

### 数据与安全
- 扫描为完全只读：不打开文件内容，也不写入被扫描目录。
- 删除只对本地固定/可移动磁盘上的真实节点启用，不提供整盘根、盘符根、聚合节点或虚拟根的删除。删除使用 `IFileOperation` + `FOFX_RECYCLEONDELETE | FOF_ALLOWUNDO`，只移到回收站，不实现永久删除；回收站不可用时会失败。删除前需连续两次确认。
- 快照加载会做边界与索引校验；损坏或不支持的版本会被拒绝。
- 日志与快照写到可执行文件所在目录下的 `logs` 或用户选择的路径；若目录只读，写日志失败不影响扫描。

## 测试

核心自动化测试（166 项断言）：

```powershell
powershell -ExecutionPolicy Bypass -File scripts\test_core.ps1
# 或直接运行
.\build\sbulklens_tests.exe .\tests\tmp
```

覆盖扫描与聚合、过滤与日期范围、多根汇总与去重、Squarified 布局与命中测试、CSV/JSON/PNG 导出、快照往返与损坏校验、Unicode/长路径、重解析点、权限不足目录容错，以及 10 万节点不聚合时的布局/命中/渲染等场景。

GUI 烟雾测试（真实窗口 + 整盘扫描）：

```powershell
powershell -ExecutionPolicy Bypass -File scripts\gui_smoke_test.ps1
# 也可指定其他构建产物
powershell -ExecutionPolicy Bypass -File scripts\gui_smoke_test.ps1 -ExePath .\build-cmake/clang-lto/bin/SbulkLens.exe
```

覆盖启动与窗口定位、整盘扫描响应性、暂停/继续、取消延迟与退出清理（共 21 项检查）。CMake 构建也可用 `ctest --test-dir build-cmake --output-on-failure` 运行测试。

### 性能参考
在测试机上以默认设置（不聚合）扫描 `C:\`（约 57.4 万文件、69.6 万节点），扫描耗时约 7–8 秒，工作集约 712 MB。内存紧张时可在 `Ctrl+F` 中把节点上限设为 `300000`–`500000`，或把每层显示上限设为 `1000`。

## 已知限制

1. **官方编译器固定为 Clang + LTO**：发布版本使用 Clang（C++20，`-O3 -flto -fuse-ld=lld`）构建；MSVC 路径与旧版 GCC 的 C++11 回退不再属于官方发布配置。
2. **未使用 Qt**：界面基于 Win32 + GDI+；支持系统 DPI 感知，但尚未处理运行时跨显示器的 Per-Monitor DPI 变化。
3. **硬链接未去重**：同一文件通过硬链接多次出现时会重复计入逻辑大小/占用。
4. **重解析点全部跳过**（包括符号链接、junction、OneDrive Files On-Demand 占位文件等）；因此全盘扫描结果可能小于资源管理器显示的大小。
5. **快照对比未实现**：暂不支持比较两次快照的新增/删除/变大/变小。
6. **多盘符结果切换未做独立标签页**：始终只有一个当前结果；查看其他盘需重新扫描或加载对应快照。
7. **默认不聚合的内存代价**：全盘扫描大容量磁盘时，工作集可能达到约 700 MB；可通过节点上限或每层显示上限调节。
8. **回收站删除为同步 Shell 操作**：删除大型目录时界面可能短暂无响应；只支持回收站，不提供永久删除。
9. **配置不持久化**：线程数、排除目录、节点上限、每层显示上限仅在本次进程中有效。
10. **界面可访问性与本地化**：自定义绘制区域不暴露标准控件/UI Automation 节点；仅中文界面；未专门适配高对比度模式。
11. **代码签名**：当前预编译版本未使用受信任的代码签名证书，Windows SmartScreen 可能提示“未知发布者”。如用于正式分发，建议使用受信任的 Authenticode 证书签名。

## 快捷键

| 快捷键 | 动作 |
|---|---|
| F5 | 刷新 / 重新扫描 |
| Ctrl+F | 过滤与设置 |
| Esc | 取消扫描（菜单命令，非扫描时无效） |
| Backspace | 向上一级 |
| Alt+Left | 后退 |
| Ctrl+O | 添加文件夹作为扫描根 |
| Ctrl+S | 保存扫描快照 |
| F1 | 使用说明 |

## 开发声明

本项目在开发过程中使用了 **AI 编程助手**，辅助完成初始代码框架、部分功能实现、部分代码注释与文档初稿。

作者 **Showayo** 在 AI 辅助产出的基础上，进行了后续部分代码的编写与调整、功能验证、测试、Bug 修复以及发布维护，并对项目的最终内容与发布版本负责。

## 版本与依赖

- 版本：**1.2.3**
- 作者 / 发布者：Showayo
- 平台：Windows 10/11 x64
- 依赖：Win32 API、GDI+、Common Controls v6、Shell/COM；运行时无需额外 DLL
- 构建：CMake ≥ 3.16 或 MinGW-w64；完整构建需要仓库中的 `CMakeLists.txt`、`resources/` 与 `scripts/`

## 问题反馈

欢迎通过 GitHub Issues 反馈问题或提出建议。
