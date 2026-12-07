# Typst Studio · RmlUi

一个不依赖 Qt 的 C++20 桌面 Typst 前端。使用 RmlUi **6.3**、SDL2、OpenGL 3.3 和同树内的无 Qt `typstdriver`，采用 Katvan 式三栏结构和 Material 3 浅色视觉。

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

项目中没有 CMake 文件。xmake-repo 的 RmlUi/SDL2 包在安装时内部调用 CMake，这是包管理器的构建细节，不是本项目的构建入口。

## 构建和运行

根目录 `xmake.lua` 一张构建图负责：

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

构建产物为 `build/linux/x86_64/release/typst_rmlui`。启动会打开内置 `demo/main.typ` 并异步编译；也可以 `xmake run typst_rmlui --demo /absolute/path/main.typ`。UI 和字体使用编译期写入的绝对资源路径，RML 中的 `theme.rcss` 相对文档位置解析，从其他工作目录启动也可用。移动源码后需要重跑 `xmake f -c`。

如果主机 PATH 里有一个缺少 `CMAKE_ROOT` 的 cmake shim（本机 `/bedrock/cross/pin/bin/cmake` 就是），xmake 安装 RmlUi/SDL2 时会调用它并失败。此时把系统 cmake 放到最前：

```sh
PATH=/usr/bin:$PATH xmake f -m release
PATH=/usr/bin:$PATH xmake
```

正常发行版不需要这个前缀。RmlUi 官方 xmake 包只安装 core/debugger，不含 SDL 后端，因此 `third_party/rmlui_backend/` vendor 了 RmlUi 6.3 的 SDL/GL3 后端文件（MIT，许可证副本同目录）。

## 使用

- 顶栏 Open、Save、Compile、PDF；快捷键 Ctrl+O、Ctrl+S、Ctrl+Enter。
- 格式栏在当前选区插入 Typst 标题、粗体、斜体、列表、公式、行内代码与表格模板，并保留内部选区。
- 左侧 Outline / Labels 根据编译元数据更新；具有源码位置的条目可跳转。无位置条目显示灰色。
- 右侧 Preview / Diagnostics；诊断显示严重性、文件、行列与消息，可点击跳转。编译失败保留上一次成功的页面；没有成功预览时自动显示错误诊断，状态栏明确显示 `no preview`。
- 缩放范围 60–200%，页面按 points × zoom 显示，按 zoom × 2 pixels/point 光栅化。缩放只重绘，不重新编译。
- ☰ 折叠侧栏；上下箭头切换预览页；F8 切换 RmlUi debugger。

窗口默认 1440×900，最小 1024×700。编辑器采用等宽 textarea、不自动折行，行号随垂直滚动同步；Tab 不插入制表符，使用空格缩进。源内容每帧轮询，180ms 防抖编译。

## 线程与文件访问

`CompileWorker` 用 mutex/CV 收取项目、源码、缩放、PDF 和关闭请求，所有 Engine 生命周期与 API 调用都在同一 worker 线程。主线程只操作 RmlUi、页面几何和纹理。源码和项目变更增加 generation，主线程丢弃过期结果；缩放另以结果的 zoom 值过滤。PDF 导出会先提交待编译的编辑内容，避免无意导出旧版本。

打开文件会用父目录重建 Engine；预览包默认关闭，不自动下载网络包。前端和驱动在同一源码树中，xmake 的 `typstdriver_rust` phony target 负责复用/生成 Rust 构建产物。

Open 使用 `zenity --file-selection`，未安装时状态栏给出提示。PDF 使用 zenity 保存对话框；没有 zenity 时输出到当前文档父目录的 `out/<name>.pdf`。Save 直接写当前文档。打开其他文件前请先保存需要保留的编辑。

## 自动验收

需要可用的图形显示和 OpenGL 3.3。若无法创建窗口，程序打印 SDL/显示环境错误并返回 1。

```sh
xmake run typstdriver_smoke
xmake run typst_rmlui --self-test
xmake run typst_rmlui --screenshot /tmp/opencode/typst-ui.png
ldd build/linux/x86_64/release/typst_rmlui | rg -i qt
```

`--self-test` 自动初始化窗口并等待编译，不需要用户交互。它检查初次页面、Unicode 格式插入与选区恢复、修改后的 generation 和成功编译、缩放不重编译、失败编译保留预览、PNG 和 PDF 非空、首次失败自动显示 Diagnostics、没有诊断的内部异常状态；产物写到临时目录并打印路径与 `PASS`。它不会保存修改到 demo。每次等待最多 20 秒。

`--screenshot` 等待首次编译完成，继续绘制 200ms 使选项卡过渡结束，通过 `glReadPixels` 与 `IMG_SavePNG` 保存 1440×900 PNG 并退出。两种模式均支持 `--demo <path>`。

## 限制

- 无语法高亮、补全、撤销历史、可拖动 dock、全文搜索或未保存内容确认对话框。
- 仅光栅化前 20 页；状态栏保留文档总页数并提示上限。大页面和高倍率会增加内存及渲染耗时。
- Open/保存 PDF 对话框依赖 zenity，选择期间主线程阻塞；后台编译仍可完成。
- 使用自带 DejaVu 字体，完整 CJK/数学字符覆盖取决于系统字体；编辑器与预览均不使用图标字体。
- 包含文件的诊断位置会跳转当前编辑器对应行；此版本没有多文件 tab 和跨文件跳转。

## 许可

本应用按 **GPL-3.0-or-later** 分发，与 typstdriver 一致；完整许可证见 `LICENSE`。RmlUi 为 MIT 许可，副本位于 `assets/LICENSE-RmlUi.txt`。四个 DejaVu 字体随应用提供，许可证见 `assets/fonts/LICENSE-DejaVu.txt`。本机没有 `/usr/share/doc/fonts-dejavu-core/copyright`，使用发行版 `/usr/share/licenses/ttf-dejavu/LICENSE` 的完整许可文本。

SDL_image 使用 zlib 许可证，见 `assets/LICENSE-SDL_image.txt`；其内置 stb 后端的许可保留在 xmake 包源码中。
