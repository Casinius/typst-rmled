# Typst Studio · RmlUi

一个不依赖 Qt 的 C++20 桌面 Typst 前端。RmlUi **6.3** + SDL2 + OpenGL 3.3，驱动用同一源码树里不带 Qt 的 `typstdriver`。界面学 Katvan 的三栏结构，配色是浅色 Material 3。

## 源码结构

```text
xmake.lua                 唯一构建入口
src/app/                  RmlUi 前端
src/driver/               无 Qt C++ 驱动
src/driver/rust/          Typst 编译器与 CXX 桥接
include/typstdriver/      公开 C++ 头
tests/driver_smoke.cpp    驱动冒烟测试
assets/                   RML、RCSS、字体、许可证
demo/main.typ             默认文档
third_party/rmlui_backend/ RmlUi SDL/GL3 后端（MIT）
```

项目里没有 CMake 文件。xmake-repo 的 RmlUi/SDL2 包安装时会自己调 CMake，那是包管理器的内部做法，不是这个项目的构建入口。

## 构建和运行

根目录的 `xmake.lua` 管这些事：

- Cargo 构建 `src/driver/rust` 的 Rust 静态库和 CXX 桥接；
- 编译无 Qt 的 `typstdriver` C++ 静态库；
- 从 xmake-repo 获取 RmlUi 6.3、SDL2 2.32.10、SDL2_image 2.8.8；
- 编译 vendored 的 RmlUi SDL/GL3 后端、`typst_rmlui` 应用与驱动冒烟测试。

需要 xmake 3.x、C++20 编译器、Cargo/Rust、libcurl 和 libarchive 开发包。首次配置需要访问 GitHub 下载 xmake 包和 Rust crates。

```sh
xmake f -m release
xmake
xmake run typst_rmlui
```

构建产物在 `build/linux/x86_64/release/typst_rmlui`。启动时打开内置的 `demo/main.typ` 并异步编译，也可以用 `xmake run typst_rmlui --demo /absolute/path/main.typ` 指定别的文件。UI 和字体用的是编译期写进去的绝对资源路径，RML 里的 `theme.rcss` 按文档位置解析，所以从别的工作目录启动也能用。源码目录挪过位置后重跑一次 `xmake f -c`。

如果主机 PATH 里有一个缺 `CMAKE_ROOT` 的 cmake shim（本机 `/bedrock/cross/pin/bin/cmake` 就是），xmake 装 RmlUi/SDL2 时会调到它然后失败。把系统 cmake 放到最前面就行：

```sh
PATH=/usr/bin:$PATH xmake f -m release
PATH=/usr/bin:$PATH xmake
```

正常发行版不需要这个前缀。RmlUi 官方 xmake 包只装 core/debugger，没有 SDL 后端，所以 `third_party/rmlui_backend/` 里 vendor 了 RmlUi 6.3 的 SDL/GL3 后端文件（MIT，许可证副本放在同目录）。

## 使用

- 顶栏 Open、Save、Compile、PDF；快捷键 Ctrl+O、Ctrl+S、Ctrl+Enter。
- 格式栏在当前选区插入 Typst 标题、粗体、斜体、列表、公式、行内代码和表格模板，插入后内部选区还在。
- 左侧 Outline / Labels 跟着编译元数据更新；有源码位置的条目能跳，没有的显示灰色。
- 右侧 Preview / Diagnostics；诊断显示严重性、文件、行列和消息，点了能跳转。编译失败时保留上一次成功的页面；还没成功预览过就自动显示错误诊断，状态栏写 `no preview`。
- 缩放范围 60–200%，页面按 points × zoom 显示，按 zoom × 2 pixels/point 光栅化。缩放只重绘，不重新编译。
- ☰ 折叠侧栏；上下箭头切换预览页；F8 切换 RmlUi debugger。

窗口默认 1440×900，最小 1024×700。编辑器是等宽 textarea，不自动折行，行号跟着垂直滚动走；Tab 插空格，不插制表符。源内容每帧轮询一次，180ms 防抖后再编译。

## 线程与文件访问

`CompileWorker` 用 mutex/CV 收项目、源码、缩放、PDF 和关闭请求。所有 Engine 的生命周期和 API 调用都在同一个 worker 线程，主线程只管 RmlUi、页面几何和纹理。源码或项目一变，generation 就加一，主线程把过期结果丢掉；缩放再用结果里的 zoom 值过滤一遍。PDF 导出前会先把还没编译的编辑提交上去，免得导出旧版本。

打开文件会用父目录重建 Engine；预览包默认关着，不会自己去下网络包。前端和驱动在同一棵源码树里，xmake 的 `typstdriver_rust` phony target 负责复用或生成 Rust 产物。

Open 调 `zenity --file-selection`，没装就在状态栏提示。PDF 用 zenity 的保存对话框；没有 zenity 就写到当前文档父目录的 `out/<name>.pdf`。Save 直接覆盖当前文档。打开别的文件之前先把要留的编辑存了。

## 自动验收

要有图形显示和 OpenGL 3.3。建不出窗口的话，程序打印 SDL 或显示环境的错误并返回 1。

```sh
xmake run typstdriver_smoke
xmake run typst_rmlui --self-test
xmake run typst_rmlui --screenshot /tmp/opencode/typst-ui.png
ldd build/linux/x86_64/release/typst_rmlui | rg -i qt
```

`--self-test` 自己开窗口、等编译，不用人点。它逐项检查：初次页面正常，Unicode 格式插入后选区能恢复，改完源码 generation 会变并编译成功，缩放不触发重编译，编译失败保留上一版预览，PNG 和 PDF 非空，第一次就失败时自动跳到 Diagnostics，没有诊断时内部状态不异常。产物写到临时目录，打印路径和 `PASS`。它不会把改动存回 demo。每一步最多等 20 秒。

`--screenshot` 等首次编译完，再画 200ms 让选项卡过渡结束，然后用 `glReadPixels` 和 `IMG_SavePNG` 存一张 1440×900 的 PNG 后退出。两种模式都支持 `--demo <path>`。

## 限制

- 没有语法高亮、补全、撤销历史、可拖动的 dock 和全文搜索，也没有未保存内容的确认框。
- 只光栅化前 20 页；状态栏还显示文档总页数，提醒到了上限。大页面和高倍率会多吃内存，渲染也慢。
- Open/保存 PDF 对话框依赖 zenity，选择期间主线程卡住；后台编译照常跑完。
- 用自带的 DejaVu 字体，完整 CJK/数学字符覆盖看系统字体；编辑器和预览都不用图标字体。
- 包含文件的诊断位置会跳到当前编辑器对应的行；这个版本没有多文件 tab，也不能跨文件跳转。

## 许可

本应用按 **GPL-3.0-or-later** 分发，和 typstdriver 一致；完整许可证见 `LICENSE`。RmlUi 是 MIT，副本在 `assets/LICENSE-RmlUi.txt`。四个 DejaVu 字体随应用一起提供，许可证见 `assets/fonts/LICENSE-DejaVu.txt`。本机没有 `/usr/share/doc/fonts-dejavu-core/copyright`，用的是发行版 `/usr/share/licenses/ttf-dejavu/LICENSE` 里的完整文本。

SDL_image 用 zlib 许可证，见 `assets/LICENSE-SDL_image.txt`；它内置的 stb 后端许可留在 xmake 包源码里。
