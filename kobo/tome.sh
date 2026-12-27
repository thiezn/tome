#!/bin/sh
# Tome standalone chroot launcher for Kobo Libra Colour (MT8113)
# Preserves existing KOReader installation, Plato, and user EPUB files.

set -u

TOME_DIR="/mnt/onboard/.adds/tome"
TOME_BIN="${TOME_DIR}/bin/tome"
TOME_LIB="${TOME_DIR}/lib"
TOME_DATA="${TOME_DIR}/data"
LOG_FILE="${TOME_DIR}/tome.log"
CHROOT_DIR="/tmp/tome_root"

# Detach from parent signals so stopping nickel does not kill this launcher.
trap '' HUP TERM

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

mkdir -p "${TOME_DATA}" "${CHROOT_DIR}/dev" "${CHROOT_DIR}/proc" "${CHROOT_DIR}/sys" \
         "${CHROOT_DIR}/tmp" "${CHROOT_DIR}/run" "${CHROOT_DIR}/mnt/onboard" \
         "${CHROOT_DIR}/bin" "${CHROOT_DIR}/lib" "${CHROOT_DIR}/etc"

cleanup_mounts() {
    for m in mnt/onboard run tmp sys proc dev; do
        umount -l "${CHROOT_DIR}/${m}" 2>/dev/null || true
    done
}

# Stop stock nickel UI cleanly while keeping kernel drivers and dbus/bluez alive.
sync
killall -TERM nickel hindenburg sickel fickel adobehost foxitpdf iink dhcpcd-dbus dhcpcd fmon 2>/dev/null || true
sleep 1
killall -KILL nickel 2>/dev/null || true

# Bind-mount kernel/device interfaces and onboard book partition into minimal runtime root.
mount --rbind /dev "${CHROOT_DIR}/dev" 2>/dev/null || mount -o bind /dev "${CHROOT_DIR}/dev"
mount -t proc proc "${CHROOT_DIR}/proc" 2>/dev/null || true
mount -o bind /sys "${CHROOT_DIR}/sys" 2>/dev/null || true
mount -o bind /tmp "${CHROOT_DIR}/tmp" 2>/dev/null || true
mount -o bind /run "${CHROOT_DIR}/run" 2>/dev/null || true
mount -o bind /mnt/onboard "${CHROOT_DIR}/mnt/onboard"

# Copy binary and bundled ARMv7 libs into tmpfs chroot (log disk usage if anything fails).
df -h /tmp
cp -f "${TOME_BIN}" "${CHROOT_DIR}/bin/tome" || echo "WARN: failed copying tome binary"
chmod +x "${CHROOT_DIR}/bin/tome"

if [ -d "${TOME_LIB}" ]; then
    cp -rf "${TOME_LIB}/"* "${CHROOT_DIR}/lib/" || echo "WARN: failed copying shared libs"
fi

# Copy minimal TLS CA certs & DNS config if present for OPDS HTTPS.
[ -f /etc/resolv.conf ] && cp -f /etc/resolv.conf "${CHROOT_DIR}/etc/resolv.conf"
if [ -d /etc/ssl ]; then
    mkdir -p "${CHROOT_DIR}/etc/ssl"
    cp -rf /etc/ssl/* "${CHROOT_DIR}/etc/ssl/" 2>/dev/null || true
fi

echo "Starting chroot /bin/tome ..."
LD_LIBRARY_PATH="/lib:/usr/lib" chroot "${CHROOT_DIR}" \
    /bin/tome --library-dir /mnt/onboard --data-dir /mnt/onboard/.adds/tome/data
EXIT_CODE=$?
echo "Tome exited with code ${EXIT_CODE}"

sync
cleanup_mounts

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
