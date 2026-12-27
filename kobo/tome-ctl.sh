#!/bin/sh
# On-device control helper for Tome (used by coding agent over SSH)
set -eu

TOME_DIR="/mnt/onboard/.adds/tome"
LOG_FILE="${TOME_DIR}/tome.log"
PID_FILE="/tmp/tome_dropbear.pid"

cmd="${1:-status}"
case "$cmd" in
    status)
        echo "tome_pid=$(pidof tome || echo none)"
        echo "ssh_pid=$(cat "$PID_FILE" 2>/dev/null || echo none)"
        echo "wifi_ip=$(ip -4 addr show wlan0 2>/dev/null | awk '/inet /{print $2}' | cut -d/ -f1 || true)"
        echo "uptime=$(uptime)"
        ;;
    logs)
        lines="${2:-120}"
        tail -n "$lines" "$LOG_FILE" 2>/dev/null || echo "no log file"
        ;;
    restart)
        killall -TERM tome 2>/dev/null || true
        sleep 1
        nohup "${TOME_DIR}/tome.sh" >/dev/null 2>&1 &
        echo "restarted"
        ;;
    stop)
        killall -TERM tome 2>/dev/null || true
        echo "stopped"
        ;;
    reboot)
        sync
        reboot
        ;;
    *)
        echo "Usage: $0 {status|logs [N]|restart|stop|reboot}" >&2
        exit 1
        ;;
esac
