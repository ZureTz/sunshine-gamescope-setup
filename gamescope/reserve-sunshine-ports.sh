#!/usr/bin/env bash
set -euo pipefail

CONF="/etc/sysctl.d/99-sunshine-ports.conf"
PORTS="47984-48010"

notify_ok() {
    local msg="$1"
    printf '%s\n' "$msg"
    if [[ -n "${DISPLAY:-}${WAYLAND_DISPLAY:-}" ]] && command -v kdialog >/dev/null 2>&1; then
        kdialog --title "Sunshine 端口锁定" --msgbox "$msg"
    fi
}

notify_err() {
    local msg="$1"
    printf '%s\n' "$msg" >&2
    if [[ -n "${DISPLAY:-}${WAYLAND_DISPLAY:-}" ]] && command -v kdialog >/dev/null 2>&1; then
        kdialog --title "Sunshine 端口锁定失败" --error "$msg"
    fi
}

set +e
err_out="$(pkexec /usr/bin/sh -c "printf '%s\n' 'net.ipv4.ip_local_reserved_ports = ${PORTS}' > '${CONF}' && /usr/bin/sysctl -p '${CONF}'" 2>&1)"
rc=$?
set -e

if [[ $rc -eq 126 || $rc -eq 127 ]]; then
    # User dismissed or cancelled the pkexec authentication dialog.
    exit 0
fi

if [[ $rc -ne 0 ]]; then
    notify_err "写入 ${CONF} 或应用 sysctl 失败（退出码 ${rc}）：\n${err_out}"
    exit "$rc"
fi

actual="$(cat /proc/sys/net/ipv4/ip_local_reserved_ports 2>/dev/null || true)"
notify_ok "已写入 ${CONF} 并立即生效。\n当前内核保留端口：${actual:-（读取失败）}\n重启后也会自动保持生效。"
