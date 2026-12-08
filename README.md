# Typst Studio

Typst 的桌面编辑器。界面用 RmlUi 6.3、SDL2 和 OpenGL 3.3，编译器是同一仓库里的 Rust 静态库，接官方的 Typst 0.15.1 crate。Rust 核心和 C++ 前端之间只有一层 C ABI，项目里没有 Qt。

## 源码结构

```text
xmake.lua                  唯一的构建入口
src/core/                  Rust typstcore，官方 Typst crate，Apache-2.0
src/core-cpp/              C ABI 的 C++ 封装
include/typstcore/         typstcore.h（C ABI）和 session.hpp（C++）
src/app/                   RmlUi 前端；config.h 集中放常量
assets/                    RML、RCSS、字体、许可证
demo/main.typ              启动时打开的示例文档
third_party/rmlui_backend/ RmlUi 的 SDL/GL3 后端，MIT
tests/core_smoke.cpp       核心冒烟测试
docs/core-abi.md           ABI、JSON 格式和错误码
```

## 构建

需要 xmake 3.x、C++20 编译器、Rust 和 Cargo。第一次配置会从 xmake-repo 拉 RmlUi、SDL2、SDL2_image、nlohmann/json，Cargo 也会拉 Typst 的 crate，得联网。

```sh
xmake f -m release
xmake
xmake run typst_rmlui
```

产物在 `build/` 下面。启动后打开 `demo/main.typ`，换文件用 `--demo`：

```sh
xmake run typst_rmlui --demo /path/to/main.typ
```

运行时要一个能开 OpenGL 3.3 窗口的图形环境。

## 界面

三栏：左边大纲和标签，中间源码，右边预览和诊断。

| 快捷键 | 作用 |
|---|---|
| Ctrl+O | 打开文件 |
| Ctrl+S | 保存 |
| Ctrl+Enter | 编译 |
| Ctrl+Z | 撤销 |
| F8 | RmlUi debugger |

顶栏的 Open 用 zenity 选文件，没装 zenity 就在状态栏写一行提示。PDF 也从 zenity 里选保存位置；没有 zenity 时写到当前文档旁边的 `out/<名字>.pdf`。

编辑器是一个透明的 `textarea`，下面叠一层语法高亮。高亮种类直接用 Typst 官方 `Tag::css_class()` 的字符串，颜色在 `theme.rcss` 里。两层用同一套等宽字体、22dp 行高，不折行；长行一起横向滚动。选中一段会露出浅紫底色，和普通背景分得开。

格式栏往选区里插标题、粗体、斜体、列表、公式、行内代码和表格模板，插完原来的选区还在。

`Ctrl+Z` 最多回退 50 步。连续敲字合并成一步，停手大约半秒就开新的一步；一次连着打太久也会自己切段。撤销会把光标和选区放回去，再重新高亮、重排行号、重新编译。

左边 Outline / Labels 跟着编译元数据更新，有源码位置的条目点一下跳到编辑器。右边 Diagnostics 显示严重级别、文件、行号和消息，点了也能跳。编译失败时预览留着上一次成功的页面；一次都没成功过就自动切到 Diagnostics，状态栏写 `no preview`。

缩放范围 60% 到 200%，只重画页面，不重新编译。预览最多画前 20 页，状态栏报的是文档总页数。

## 编译和线程

`CompileWorker` 用一个工作线程收项目、源码、缩放和 PDF 请求，析构时把这个线程停下来。Session 不是线程安全的，构造、调用、销毁都在这个线程上。

源码或项目一变，generation 加一，主线程丢掉过期结果。缩放结果再按 zoom 过滤一次，免得旧缩放的图盖住新图。

编译失败时，上一份成功的文档和元数据还在，可以接着显示；PDF 导出要求当前源码编译成功。预览包默认关着，编译过程不会联网下载包。

窗口大小、缩放范围、撤销上限、编译防抖、预览页上限这些数都在 `src/app/config.h`，改一处就行。

## 测试

```sh
xmake run typstcore_smoke
xmake run typst_rmlui --self-test
xmake run typst_rmlui --screenshot shot.png
```

`typstcore_smoke` 跑编译、渲染、SVG、元数据和 PDF 导出，也测编译失败后保留上一版、语法高亮和版本号。

`--self-test` 自己开窗口，逐项过一遍：首次编译、Unicode 选区插入、缩放不重编译、失败保留预览、截图、PDF 导出、首次失败切到诊断、`Ctrl+Z` 回退和 50 步上限。产物写到临时目录，不覆盖 demo。

Rust 核心还有自己的测试：

```sh
cargo test --manifest-path src/core/Cargo.toml
```

## 限制

- 没有补全、搜索、多文件标签页和重做。
- 预览只画前 20 页。
- 开新文件或关窗口不提醒保存。
- Open 和 PDF 对话框靠 zenity，弹出时主线程停住；后台编译照常跑完。
- RmlUi 的 `textarea` 会去掉 Tab 和回车符 CR，粘进来的 Tab 也会没。
- 界面字体用自带的 DejaVu。中文和生僻符号能不能显示，看系统里装了什么字体。
- 多文件项目里，别的文件的诊断点了会在当前文件里跳，行号对不上；这个版本没有多文件标签页。

## 许可

应用按 GPL-3.0-or-later 分发，见 `LICENSE`。Rust 核心是 Apache-2.0，见 `LICENSE-APACHE` 和 `src/core/Cargo.toml`。RmlUi 是 MIT，副本在 `assets/LICENSE-RmlUi.txt`。四个 DejaVu 字体的许可见 `assets/fonts/LICENSE-DejaVu.txt`。SDL_image 是 zlib，见 `assets/LICENSE-SDL_image.txt`。