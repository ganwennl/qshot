# QShot 轻截

面向 Ubuntu Desktop（GNOME Wayland / X11）自用的原生 Qt6 截图、标注与桌面贴图工具，交互参考 QQ 截图与 Snipaste。

## 功能特点

- **系统级全局热键**：自动集成 GNOME Wayland 自定义快捷键，默认 `Ctrl+Alt+A` 唤起区域截图、`Ctrl+Alt+P` 剪贴板贴图，支持在设置面板中录制自定义热键（如 `F1` / `F3`）。
- **4K 分数缩放原生清晰度**：通过 XDG Desktop Portal 静默捕获物理分辨率帧缓冲，在 1.25x 等分数缩放屏幕上保持 1:1 物理像素裁剪与导出，无模糊重采样。
- **QQ 风格选区交互**：
  - 选区前智能识别并高亮鼠标下方窗口，单击吸附窗口，拖拽自由框选；
  - 8 方向控制点微调、方向键 `1px`（`Shift` + 方向键 `10px`）像素级移动；
  - 15×11 像素级取色放大镜，实时显示物理坐标、HEX 与 RGB，按 `C` 复制 `#RRGGBB`（`Shift+C` 复制 `rgb(...)`）；
  - 右键取消当前选区重新框选，双击选区或按 `Enter` / `Ctrl+C` 完成并复制到剪贴板。
- **全套标注工具**：
  - 矩形（`1`/`R`）、椭圆（`2`/`E`，支持空心与半透明填充）；
  - QQ 风格流线型矢量箭头（`3`/`A`）、直线（`4`/`L`，按住 `Shift` 锁定 45° 角）；
  - 平滑画笔（`5`/`B`）、半透明荧光笔（`6`/`H`）；
  - 真像素均值马赛克（`7`/`M`，默认画笔涂抹打码，按住 `Shift` 矩形框选打码，三档粒度可调）；
  - 自动递增序号 `①②③`（`8`/`N`，拖动可拉出指向尖角）；
  - 中文文字批注（`9`/`T`，原生兼容 Fcitx5 输入法，支持拖拽已有标注与双击文字二次编辑）；
  - 多步撤销（`Ctrl+Z`）与重做（`Ctrl+Y` / `Ctrl+Shift+Z`）。
- **置顶贴图与后台托盘**：支持将选区或剪贴板图像钉在桌面最前端（滚轮缩放、`Shift+滚轮` 调节透明度、右键保存或复制），支持延时 3 秒截取右键菜单与开机自启动。

## 编译与安装

依赖 Ubuntu 系统包：`cmake`、`g++`、`qt6-base-dev`、`libqt6svg6-dev`、`wl-clipboard`。

```bash
bash scripts/install_local.sh
```

运行单元测试：

```bash
ctest --test-dir build --output-on-failure
```

命令行用法：

```bash
qshot gui              # 立即开始交互截图
qshot gui --delay 3000 # 延时 3 秒截图
qshot full             # 全屏快存并复制到剪贴板
qshot pin              # 将当前剪贴板图片贴到桌面置顶
qshot settings         # 打开快捷键与偏好设置
qshot --daemon         # 启动后台托盘服务
qshot quit             # 退出后台服务
```

---

## English

**QShot** is a native C++20 / Qt6 screenshot, annotation, and desktop pin utility built for Ubuntu Desktop (GNOME Wayland and X11), modeled after QQ Screenshot.

### Highlights

- **Global Wayland Shortcuts**: Syncs directly with GNOME custom keybindings (`Ctrl+Alt+A` for region capture and `Ctrl+Alt+P` for clipboard pin by default, customizable in Settings).
- **Native Fractional-HiDPI Fidelity**: Captures physical pixels via XDG Desktop Portal without extra prompts and exports crisp 1:1 physical-pixel crops on fractional-scaled 4K displays.
- **Annotation Suite**: Rectangle, ellipse, tapered vector arrow, 45°-snapped line, smooth pen, highlighter, brush & rectangle pixel mosaic, auto-incrementing step badges, Fcitx5-compatible inline text editing, object dragging, and multi-step undo/redo.
- **Desktop Pin & Tray Daemon**: Lightweight D-Bus single-instance tray daemon (`com.ganwen.QShot`) with Wayland clipboard persistence (`wl-copy` / `wl-paste`), delayed capture, and floating always-on-top pin windows.
