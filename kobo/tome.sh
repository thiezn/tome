#!/bin/sh
# Tome standalone direct ld-linux launcher for Kobo Libra Colour (MT8113)
# Preserves existing KOReader installation, Plato, and user EPUB files.
# Runs Tome with its own bundled ARMv7 glibc/libs while keeping Kobo's rootfs
# visible so native system daemons (wpa_supplicant, dhcpcd, bluetoothctl, etc.)
# run directly against stock Kobo libraries.

set -u

TOME_DIR="/mnt/onboard/.adds/tome"
TOME_BIN="${TOME_DIR}/bin/tome"
TOME_LIB="${TOME_DIR}/lib"
TOME_DATA="${TOME_DIR}/data"
LOG_FILE="${TOME_DIR}/tome.log"
TOME_RUNTIME="/tmp/tome_runtime"

# Detach from parent signals so stopping nickel does not kill this launcher.
trap '' HUP
on_launcher_term() {
    echo "Launcher received TERM/INT — cleaning up"
    if [ "${TOME_SUSPEND_NICKEL:-0}" = "1" ]; then
        killall -CONT nickel hindenburg sickel fickel adobehost foxitpdf iink 2>/dev/null || true
    fi
    exit 0
}
trap on_launcher_term TERM INT

# Rotate log if larger than 256 KB.
if [ -e "${LOG_FILE}" ] && [ "$(wc -c < "${LOG_FILE}")" -gt 262144 ]; then
    mv -f "${LOG_FILE}" "${LOG_FILE}.old"
fi

exec >> "${LOG_FILE}" 2>&1
echo "=== Tome launch $(date) ==="

if [ ! -x "${TOME_BIN}" ]; then
    echo "ERROR: Tome binary not found at ${TOME_BIN}"
    exit 1
fi

# Capture Nickel's environment before stopping it (matching Plato/KOReader).
NICKEL_PID="$(pidof -s nickel 2>/dev/null || true)"
if [ -n "${NICKEL_PID}" ] && [ -r "/proc/${NICKEL_PID}/environ" ]; then
    # shellcheck disable=SC2046
    export $(grep -sE '^(INTERFACE|WIFI_MODULE|DBUS_SESSION_BUS_ADDRESS|NICKEL_HOME|LANG|PLATFORM)=' "/proc/${NICKEL_PID}/environ" | tr '\0' '\n' 2>/dev/null || true)
fi

mkdir -p "${TOME_DATA}" "${TOME_RUNTIME}/bin" "${TOME_RUNTIME}/lib"

# Stop or suspend stock nickel UI cleanly while keeping kernel drivers and dbus/bluez alive.
# Set TOME_SUSPEND_NICKEL=1 to use SIGSTOP/SIGCONT instead of kill-and-restart.
sync
SUSPEND_NICKEL="${TOME_SUSPEND_NICKEL:-0}"
if [ "${SUSPEND_NICKEL}" = "1" ]; then
    echo "Suspending stock Nickel processes (SIGSTOP)"
    killall -STOP nickel hindenburg sickel fickel adobehost foxitpdf iink 2>/dev/null || true
else
    killall -TERM nickel hindenburg sickel fickel adobehost foxitpdf iink dhcpcd-dbus dhcpcd fmon 2>/dev/null || true
    WAIT_COUNT=0
    while [ "${WAIT_COUNT}" -lt 20 ] && pidof nickel >/dev/null 2>&1; do
        sleep 0.1 2>/dev/null || sleep 1
        WAIT_COUNT=$((WAIT_COUNT + 1))
    done
    if pidof nickel >/dev/null 2>&1; then
        echo "Nickel still running after TERM wait; sending SIGKILL"
        killall -KILL nickel 2>/dev/null || true
        WAIT_COUNT=0
        while [ "${WAIT_COUNT}" -lt 10 ] && pidof nickel >/dev/null 2>&1; do
            sleep 0.1 2>/dev/null || sleep 1
            WAIT_COUNT=$((WAIT_COUNT + 1))
        done
    fi
fi

# Copy bundled ARMv7 libs and helper binaries into tmpfs runtime
# (onboard FAT32 may be mounted noexec).
df -h /tmp
if [ -d "${TOME_LIB}" ]; then
    cp -rf "${TOME_LIB}/"* "${TOME_RUNTIME}/lib/" || echo "WARN: failed copying shared libs"
fi
if [ -f "${TOME_RUNTIME}/lib/ld-linux-armhf.so.3" ]; then
    chmod +x "${TOME_RUNTIME}/lib/ld-linux-armhf.so.3" || true
fi
for helper in dropbear dropbearkey scp; do
    if [ -f "${TOME_DIR}/bin/${helper}" ]; then
        cp -f "${TOME_DIR}/bin/${helper}" "${TOME_RUNTIME}/bin/${helper}" || echo "WARN: failed copying ${helper}"
        chmod +x "${TOME_RUNTIME}/bin/${helper}" || true
    fi
done

# Sync SSH authorized_keys to all candidate root home directories (Kobo root home is often `/`)
# and into ${TOME_RUNTIME}/ssh for explicit `dropbear -D` lookup.
if [ -f "${TOME_DIR}/ssh/authorized_keys" ]; then
    ROOT_HOME="$(awk -F: '$1 == "root" { print $6; exit }' /etc/passwd 2>/dev/null || true)"
    for ssh_dir in "${ROOT_HOME%/}/.ssh" "/root/.ssh" "/.ssh" "${TOME_RUNTIME}/ssh"; do
        [ -z "${ssh_dir}" ] && continue
        mkdir -p "${ssh_dir}" 2>/dev/null || true
        cp -f "${TOME_DIR}/ssh/authorized_keys" "${ssh_dir}/authorized_keys" 2>/dev/null || true
        chmod 700 "${ssh_dir}" 2>/dev/null || true
        chmod 600 "${ssh_dir}/authorized_keys" 2>/dev/null || true
    done
fi

# Keep stock rootfs paths clean so child processes (wpa_supplicant, dhcpcd,
# udhcpc, bluetoothctl, hciconfig, ifconfig, dropbear) use Kobo's native libs.
export PATH="${TOME_RUNTIME}/bin:/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin"
unset LD_LIBRARY_PATH

LD_LOADER="${TOME_RUNTIME}/lib/ld-linux-armhf.so.3"

while true; do
    cp -f "${TOME_BIN}" "${TOME_RUNTIME}/bin/tome" || echo "WARN: failed copying tome binary"
    chmod +x "${TOME_RUNTIME}/bin/tome"

    if [ -x "${LD_LOADER}" ]; then
        echo "Starting direct ld-linux ${TOME_RUNTIME}/bin/tome ..."
        "${LD_LOADER}" --library-path "${TOME_RUNTIME}/lib" \
            "${TOME_RUNTIME}/bin/tome" \
            --library-dir /mnt/onboard --data-dir /mnt/onboard/.adds/tome/data \
            --fonts-dir /mnt/onboard/.adds/tome/fonts
    else
        echo "WARN: ${LD_LOADER} missing; running with LD_LIBRARY_PATH"
        LD_LIBRARY_PATH="${TOME_RUNTIME}/lib:/lib:/usr/lib" \
            "${TOME_RUNTIME}/bin/tome" \
            --library-dir /mnt/onboard --data-dir /mnt/onboard/.adds/tome/data \
            --fonts-dir /mnt/onboard/.adds/tome/fonts
    fi
    EXIT_CODE=$?
    echo "Tome exited with code ${EXIT_CODE}"

    if [ "${EXIT_CODE}" -eq 44 ]; then
        echo "Hot-restart requested (exit 44) — relaunching Tome"
        sync
        continue
    fi
    break
done

sync

if [ "${EXIT_CODE}" -eq 42 ]; then
    echo "Reboot requested (exit 42)"
    reboot
    exit 0
fi

if [ "${EXIT_CODE}" -eq 43 ]; then
    echo "Power off requested (exit 43)"
    poweroff -f
    exit 0
fi

if [ "${SUSPEND_NICKEL}" = "1" ] && pidof nickel >/dev/null 2>&1; then
    echo "Resuming suspended Nickel processes (SIGCONT)"
    killall -CONT nickel hindenburg sickel fickel adobehost foxitpdf iink 2>/dev/null || true
    command -v udevadm >/dev/null 2>&1 && udevadm trigger &
    exit 0
fi

# Restart stock Nickel UI using Plato/Kobo's proven startup sequence.
cd /
export LD_LIBRARY_PATH=/usr/local/Kobo
export QT_GSTREAMER_PLAYBIN_AUDIOSINK=alsasink
export QT_GSTREAMER_PLAYBIN_AUDIOSINK_DEVICE_PARAMETER=bluealsa:DEV=00:00:00:00:00:00
if [ -x /usr/local/Kobo/hindenburg ]; then
    /usr/local/Kobo/hindenburg &
fi
if [ -x /usr/local/Kobo/nickel ]; then
    LIBC_FATAL_STDERR_=1 /usr/local/Kobo/nickel -platform kobo -skipFontLoad &
fi
command -v udevadm >/dev/null 2>&1 && udevadm trigger &

exit 0
