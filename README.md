# TimeTracker（Windows 时间统计）

一个约 2 MB 的轻量原生 Windows 前台窗口记录器。程序每秒识别当前活动窗口，把连续使用过程保存到本地 SQLite 数据库，并通过本地网页展示统计和管理分类规则。

- 单文件原生 EXE，无 .NET、Node.js 或 Python 运行时依赖
- 今日、本周、本月以及指定日期统计
- 动态柱状图、饼图和 24 小时活动时间轴
- 按进程、窗口标题或浏览器网址分类
- Chrome / Edge 网址规则
- 浅色、深色和跟随系统主题
- 开机启动、离开检测、暂停记录和窗口置顶
- 修改规则后自动重新分类历史记录
- 数据仅保存在 EXE 同目录

## 快速开始

### 直接运行

如果仓库的 Releases 页面提供了预编译版本，下载 `TimeTracker.exe` 后直接运行即可。首次运行会在 EXE 同目录创建 `time_tracker.db`。

小窗口中的“查看统计”会打开：

```text
http://127.0.0.1:17832
```

关闭小窗口只会隐藏到系统托盘；右键托盘图标可以暂停、恢复或退出。右侧图钉按钮可以切换窗口置顶。

## 从源码构建

### 系统要求

- Windows 10 / Windows 11，x64
- PowerShell 5.1 或更高版本
- MinGW-w64 GCC 工具链，包含 `gcc`、`g++` 和 `windres`

项目已经包含 SQLite amalgamation 源码和网页源码，构建期间不需要下载额外的 C/C++ 库。

### 1. 安装编译器

推荐使用 [MSYS2](https://www.msys2.org/) 的 UCRT64 环境。安装 MSYS2 后，在“MSYS2 UCRT64”终端运行：

```bash
pacman -S --needed mingw-w64-ucrt-x86_64-gcc
```

如果 MSYS2 安装在默认的 `C:\msys64`，构建脚本可以从普通 PowerShell 自动找到编译器；也支持 PATH 中已有的 MinGW-w64。

### 2. 克隆并构建

在 GitHub 仓库页面点击 **Code → HTTPS** 复制地址，然后执行：

```powershell
git clone <仓库地址>
cd <仓库目录>
.\build-native.ps1
```

如果 PowerShell 阻止执行本地脚本，可以只对本次命令放行：

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\build-native.ps1
```

构建成功后得到：

```text
publish-lite\TimeTracker.exe
```

也可以指定其他输出目录：

```powershell
.\build-native.ps1 -OutputDirectory .\dist
```

构建脚本会：

1. 检查源码、图标和 SQLite 文件是否完整。
2. 自动检测 PATH 或默认 MSYS2 UCRT64 目录中的编译器。
3. 编译 SQLite、Windows 资源和 C++ 主程序。
4. 静态链接 GCC / libstdc++ 运行库。
5. 清理中间文件，只保留最终 EXE。

## GitHub Actions 自动构建

仓库包含 [`.github/workflows/build.yml`](.github/workflows/build.yml)。推送到 `main` / `master`、创建 Pull Request，或者在 Actions 页面手动运行工作流时，GitHub 会自动：

1. 创建 Windows 构建环境。
2. 安装 MSYS2 UCRT64 GCC。
3. 执行 `build-native.ps1`。
4. 输出 EXE 的 SHA-256。
5. 上传 `TimeTracker-windows-x64` 构建产物，保留 14 天。

下载方法：打开仓库的 **Actions** 页面，进入成功的 **Build Windows EXE** 任务，在页面底部下载 Artifacts。

> Actions 构建产物不是永久下载地址。正式发布时，建议把验证通过的 EXE 上传到 GitHub Releases。

## 项目结构

```text
.
├─ .github/workflows/build.yml        # GitHub 自动构建
├─ native/
│  ├─ app.cpp                         # Win32 记录器、本地 HTTP 服务、SQLite 逻辑
│  ├─ app.rc                          # Windows 图标资源
│  └─ web_ui.h                        # 内嵌网页、图表和规则设置
├─ vendor/sqlite-amalgamation-3530400 # SQLite 源码
├─ app-icon-v2.ico                    # EXE 图标
├─ build-native.ps1                   # Windows 一键构建脚本
└─ README.md
```

网页 HTML、CSS 和 JavaScript 都编译进 EXE，不需要单独复制静态文件。

## 数据与隐私

`time_tracker.db` 可能包含：

- 应用进程名
- 窗口标题
- Chrome / Edge 当前页面网址
- 使用开始时间、结束时间和持续时间
- 用户配置的分类规则

数据库只保存在 EXE 同目录，本地 HTTP 服务只监听 `127.0.0.1`，不会向局域网或互联网开放。

仓库的 `.gitignore` 已排除：

- `time_tracker.db` 以及其他 SQLite 数据库
- `publish-lite/` 构建输出
- EXE、OBJ、RES 等中间文件

公开仓库前仍建议运行：

```powershell
git status --short
git check-ignore -v .\publish-lite\time_tracker.db
```

确认数据库显示为已忽略。不要使用 `git add -f` 强制添加数据库。

## 分类规则

“具体进程”规则按进程名和窗口标题匹配。进程和标题都填写时，两项必须同时满足；分号表示多个可选关键词。

“网页浏览器”规则自动匹配 `chrome.exe` 和 `msedge.exe`，并读取地址栏网址。例如填写 `github.com` 可以匹配该域名下的页面。全屏隐藏地址栏或浏览器禁用可访问性接口时，可能无法读取网址。

保存、删除或调整规则顺序后，程序会按最新规则重新分类全部历史记录。

## 常见构建问题

### 找不到 gcc、g++ 或 windres

确认已经安装 MSYS2 UCRT64 GCC：

```bash
pacman -S --needed mingw-w64-ucrt-x86_64-gcc
```

使用自定义安装位置时，把其 `ucrt64\bin` 加入 PATH 后重新运行脚本。

### 缺少 sqlite3.c 或图标

请完整克隆仓库，不要只复制 `native` 目录。构建依赖位于 `vendor` 和项目根目录。

### Windows 提示“未知发布者”

自行构建或未签名的 EXE 没有代码签名证书，Windows SmartScreen 可能显示提示。这与程序是否依赖 .NET 无关。公开发行时可以购买代码签名证书并对 Release 版本签名。

### 端口 17832 被占用

请确认没有另一个 TimeTracker 实例或其他程序占用 `127.0.0.1:17832`。TimeTracker 本身只允许运行一个实例。

## 发布前检查清单

- 确认数据库和构建输出没有被 Git 跟踪。
- 在 GitHub Actions 中完成一次干净构建。
- 下载 Artifact 并在一台没有开发环境的 Windows 电脑上试运行。
- 为 Release EXE 提供 SHA-256。
- 选择并添加开源许可证。

## 许可证

当前项目尚未包含开源许可证。公开仓库前请根据你的授权意图选择许可证（例如 MIT、Apache-2.0 或其他许可证）。没有许可证时，其他用户可以查看源码，但默认没有复制、修改和再发布的授权。
