#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_DIR="$(cd "${SCRIPT_DIR}/.." && pwd)"
BUILD_DIR="${PROJECT_DIR}/build"

cmake -S "${PROJECT_DIR}" -B "${BUILD_DIR}" -DCMAKE_BUILD_TYPE=Release
cmake --build "${BUILD_DIR}" -j"$(nproc)"

mkdir -p "${HOME}/.local/bin" \
         "${HOME}/.local/share/applications" \
         "${HOME}/.local/share/icons/hicolor/scalable/apps" \
         "${HOME}/.config/systemd/user"

systemctl --user stop qshot.service >/dev/null 2>&1 || true
if [[ -x "${HOME}/.local/bin/qshot" ]]; then
    "${HOME}/.local/bin/qshot" quit >/dev/null 2>&1 || true
fi

install -m 0755 "${BUILD_DIR}/qshot" "${HOME}/.local/bin/qshot"
install -m 0644 "${PROJECT_DIR}/assets/qshot.svg" "${HOME}/.local/share/icons/hicolor/scalable/apps/qshot.svg"

QT_QPA_PLATFORM=offscreen "${HOME}/.local/bin/qshot" --render-icons "${HOME}/.local/share/icons/hicolor"

cat > "${HOME}/.local/share/applications/qshot.desktop" <<EOF
[Desktop Entry]
Type=Application
Name=QShot 轻截
Name[zh_CN]=QShot 轻截
GenericName=Screenshot & Annotation Tool
GenericName[zh_CN]=QQ 风格截图与标注工具
Comment=Screenshot, mosaic, arrow, text annotation and desktop pin tool
Comment[zh_CN]=支持全局快捷键、窗口识别、马赛克、箭头文字标注与桌面贴图
Exec=${HOME}/.local/bin/qshot gui
Icon=qshot
StartupWMClass=qshot
Terminal=false
Categories=Utility;
Keywords=screenshot;snip;paste;mosaic;record;screencast;qshot;截图;轻截;贴图;马赛克;录屏;录像;
StartupNotify=false
Actions=Daemon;Pin;DelayCapture;Record;Settings;

[Desktop Action Daemon]
Name=重启后台托盘服务
Exec=systemctl --user restart qshot.service

[Desktop Action Pin]
Name=剪贴板贴图
Exec=${HOME}/.local/bin/qshot pin

[Desktop Action DelayCapture]
Name=延时 3 秒截图
Exec=${HOME}/.local/bin/qshot gui --delay 3000

[Desktop Action Record]
Name=录屏
Exec=${HOME}/.local/bin/qshot record

[Desktop Action Settings]
Name=快捷键与偏好设置
Exec=${HOME}/.local/bin/qshot settings
EOF

cat > "${HOME}/.config/systemd/user/qshot.service" <<EOF
[Unit]
Description=QShot Screenshot & Desktop Pin Daemon
After=graphical-session.target
PartOf=graphical-session.target

[Service]
Type=simple
ExecStart=${HOME}/.local/bin/qshot --daemon
Restart=on-failure
RestartSec=2

[Install]
WantedBy=graphical-session.target
EOF

update-desktop-database "${HOME}/.local/share/applications" >/dev/null 2>&1 || true
gtk-update-icon-cache -f -t "${HOME}/.local/share/icons/hicolor" >/dev/null 2>&1 || true

systemctl --user daemon-reload
"${HOME}/.local/bin/qshot" --sync-desktop
systemctl --user enable --now qshot.service
echo "QShot 已编译安装，生成全尺寸图标并启动 systemd 后台托盘服务：${HOME}/.local/bin/qshot"
