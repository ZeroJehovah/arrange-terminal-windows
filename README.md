# 终端窗口一键排列

这是一个原生 x64 Windows GUI 程序，用 Windows UI Automation 读取任务栏顺序，再调用 Win32/DWM API 排列 Windows Terminal 窗口。程序一次性运行，不启动后台进程；正常运行不弹出控制台窗口。

## 功能

- 按任务栏顺序排列 Windows Terminal 窗口，只处理配置容量内靠前的窗口。
- 根据屏幕工作区、DPI 和配置的行列数计算位置；行数超过可用高度时自动限制到屏幕可容纳行数。
- 将参与窗口恢复为配置的默认尺寸，修复贴靠留下的普通窗口尺寸和圆角状态。
- 排列后建立普通窗口层级，不永久置顶，并把焦点交给最后一个参与排列的终端窗口。
- 配置文件与程序并列，支持 `--rows`、`--columns`、`--width`、`--height` 命令行参数。

## 工程结构

```text
src/       原生 C++ 程序
resources/ EXE 图标、图标源图和资源定义
config/    默认 INI 配置
tools/     图标裁切与 ICO 生成工具
build/     本地构建输出，不提交到 Git
```

## 构建

在 WSL 中使用 MinGW-w64 交叉编译器构建 Windows EXE。默认工具链位置是 `$HOME/arrange-toolchain/root`，也可以设置 `MINGW_ROOT` 覆盖：

```bash
cd ~/personal/arrange-terminal-windows
./build.sh
```

输出为 `build/ArrangeTerminalWindows.exe`。所需工具链提供 `x86_64-w64-mingw32-g++-posix` 与 `x86_64-w64-mingw32-windres`；构建产物是 Windows GUI PE32+ 程序，不需要 .NET。

修改图标源图后，可在已安装 Pillow 的 Python 环境中重新生成居中 PNG 和多尺寸 ICO：

```bash
python3 tools/prepare_terminal_icon.py \
  resources/terminal-stack-source.png \
  resources/terminal-stack-centered.png \
  resources/ArrangeTerminalWindows.ico \
  --padding 0.05
```

## 安装到 Windows

先在 WSL 运行构建命令，再在 Windows PowerShell 执行部署脚本。脚本将 EXE、ICO 和默认配置安装到 `D:\Green Files\ArrangeTerminalWindows`，保留目标目录已有的 INI 配置，并把“终端窗口一键排列”开始菜单快捷方式更新到新位置：

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass `
  -File '\\wsl.localhost\Ubuntu-Coder\opt\dev\projects\personal\arrange-terminal-windows\deploy.ps1' `
  -BuildExe '\\wsl.localhost\Ubuntu-Coder\opt\dev\projects\personal\arrange-terminal-windows\build\ArrangeTerminalWindows.exe'
```

也可以通过参数指定其他安装目录或快捷方式路径；传入 `-SkipShortcut` 可只复制文件。

## 配置

编辑安装目录中的 `ArrangeTerminalWindows.ini`：

```ini
Rows=2
Columns=3
DefaultOuterWidthAt96Dpi=1129
DefaultOuterHeightAt96Dpi=635
```

宽高以 96 DPI 下的外框尺寸为基准，程序按当前屏幕 DPI 缩放。可用高度不足时会降低实际排列行数；默认窗口本身放不进工作区时会记录错误并退出。
