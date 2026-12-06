# QShot 轻截

面向 Ubuntu Desktop（GNOME Wayland / X11）的原生 Qt6 截图、标注与桌面贴图工具，交互参考 QQ 截图与 Snipaste。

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
- **桌面录屏**（`Ctrl+Alt+R` 打开录屏面板 / 停止并保存，`Ctrl+Alt+E` 暂停 / 继续）：
  - 录整个屏幕或框选区域，15/24/30/60 帧，三档画质，H.264 + AAC 输出 MP4；
  - 成品按 YouTube 上传建议编码，可直接上传：H.264 High、4:2:0、BT.709、固定帧率、关键帧间隔半秒、2 个 B 帧、AAC-LC 48 kHz 立体声 384 kbps、MP4 文件头前置；
  - 可录电脑声音、麦克风或两者混音；可选具体麦克风、调节麦克风音量，内置 WebRTC 语音降噪（标准 / 强 / 极强，只作用于麦克风）；
  - 录屏面板带麦克风试音电平条，提示“没有声音 / 偏小 / 合适 / 太大会破音”；
  - 人声增强（默认开启，录了麦克风时生效）：保存前量出整段响度，统一调到 YouTube 的 -14 LUFS 并限幅防破音；录制时声音存无损，最后只编码一次 AAC；
  - 高刷新率屏幕在源头限帧，只按录制帧率取画面，不做无用的整帧拷贝；
  - 自动检测硬件：首次使用时实测 NVIDIA NVENC、VA-API 核显与 x264 的编码速度，按录制分辨率和帧率自动选编码器；只能用 CPU 时自动选 x264 预设，性能不够会先降帧率再降分辨率；硬件编码启动失败自动改用 CPU 编码；
  - 文字水印：自定义文字、位置、字号、颜色、不透明度，可附加实时日期时间；
  - 随时暂停 / 继续，暂停期间不计入视频；录制控制条与托盘菜单均可暂停、停止、放弃；
  - 通过 XDG Desktop Portal ScreenCast 采集，首次录制在系统弹窗中选择屏幕后自动记住。
  - 托盘图标随状态变化：倒计时（灰底数字）、录制中（红点闪烁）、已暂停（橙色）、保存中（蓝色）。
- **记住设置与防呆**：
  - 每种标注工具单独记住颜色、粗细 / 字号和填充，下次截图直接沿用；录屏面板关闭（含取消）时也会保存全部设置；
  - 快捷键不能重复、必须带 Ctrl / Alt / Super（F 键除外），与系统快捷键相同会提醒；保存后若被系统占用导致无效，托盘会提示；
  - 录屏前检查保存目录是否可写、剩余空间是否足够（至少 1 GB），录制中空间低于 400 MB 自动停止并保存；同名文件自动加序号不覆盖；
  - 水印文字过长时自动缩小字号；快捷键连按 1 秒内只认一次；录制超过 3 秒后放弃需二次确认。
- **置顶贴图与后台托盘**：支持将选区或剪贴板图像钉在桌面最前端（滚轮缩放、`Shift+滚轮` 调节透明度、右键保存或复制），支持延时 3 秒截取右键菜单与开机自启动。

## 编译与安装

依赖 Ubuntu 系统包：`cmake`、`g++`、`qt6-base-dev`、`libqt6svg6-dev`、`wl-clipboard`；录屏另需 `gstreamer1.0-tools`、`gstreamer1.0-pipewire`、`gstreamer1.0-plugins-good`（含 FLAC、电平检测）、`gstreamer1.0-plugins-ugly`（x264）、`gstreamer1.0-libav`（AAC）与 `ffmpeg`；硬件编码与麦克风降噪需要 `gstreamer1.0-plugins-bad`（h264parse、nvh264enc、webrtcdsp）。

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
qshot record           # 打开录屏面板；录制中则停止并保存
qshot record-pause     # 暂停 / 继续录屏
qshot record-stop      # 停止录屏并保存
qshot settings         # 打开快捷键与偏好设置
qshot --probe-hardware # 检测硬件与编码速度，打印各分辨率的自动录制方案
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
- **Screen Recording**: Full-screen or region recording via the XDG ScreenCast portal and GStreamer (H.264/AAC MP4), YouTube-ready output (High profile, BT.709, constant frame rate, half-second GOP with 2 B-frames, AAC-LC 48 kHz stereo 384 kbps, faststart), system audio and/or microphone (device selection, gain, live level meter, WebRTC noise suppression, loudness normalization to -14 LUFS with a limiter when the microphone is recorded), capture rate capped at the source on high-refresh displays, hardware-adaptive encoding (benchmarks NVENC / VA-API / x264 and picks the encoder, preset, frame rate and resolution automatically, falling back to CPU if a GPU encoder fails), customizable text watermark with optional live clock, and pause/resume (`Ctrl+Alt+R` start/stop, `Ctrl+Alt+E` pause/resume).
- **Remembered Settings & Safeguards**: Per-tool color/size/fill memory, recorder settings saved even when the dialog is cancelled, shortcut validation (duplicates, missing modifiers, clashes with GNOME shortcuts, failed grabs reported in the tray), free-space and writable-folder checks before and during recording, non-overwriting file names, auto-shrinking watermark text, hotkey debounce, discard confirmation, and distinct tray icons for countdown / recording / paused / saving.
- **Desktop Pin & Tray Daemon**: Lightweight D-Bus single-instance tray daemon (`com.ganwen.QShot`) with Wayland clipboard persistence (`wl-copy` / `wl-paste`), delayed capture, and floating always-on-top pin windows.
