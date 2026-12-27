#!/bin/sh
# Tome standalone chroot launcher for Kobo Libra Colour (MT8113)
# Preserves existing KOReader installation and user EPUB files.

set -u

TOME_DIR="/mnt/onboard/.adds/tome"
TOME_BIN="${TOME_DIR}/bin/tome"
TOME_LIB="${TOME_DIR}/lib"
TOME_DATA="${TOME_DIR}/data"
CHROOT_DIR="/tmp/tome_root"

if [ ! -x "${TOME_BIN}" ]; then
    echo "Tome binary not found at ${TOME_BIN}" >&2
    exit 1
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
killall -TERM nickel hindenburg fickel 2>/dev/null || true
sleep 1
killall -KILL nickel 2>/dev/null || true

# Bind-mount kernel/device interfaces and onboard book partition into minimal runtime root.
mount --rbind /dev "${CHROOT_DIR}/dev" 2>/dev/null || mount -o bind /dev "${CHROOT_DIR}/dev"
mount -t proc proc "${CHROOT_DIR}/proc" 2>/dev/null || true
mount -o bind /sys "${CHROOT_DIR}/sys" 2>/dev/null || true
mount -o bind /tmp "${CHROOT_DIR}/tmp" 2>/dev/null || true
mount -o bind /run "${CHROOT_DIR}/run" 2>/dev/null || true
mount -o bind /mnt/onboard "${CHROOT_DIR}/mnt/onboard"

cp -f "${TOME_BIN}" "${CHROOT_DIR}/bin/tome"
chmod +x "${CHROOT_DIR}/bin/tome"

if [ -d "${TOME_LIB}" ]; then
    cp -rf "${TOME_LIB}/"* "${CHROOT_DIR}/lib/" 2>/dev/null || true
fi

# Copy minimal TLS CA certs & DNS config if present for OPDS HTTPS.
[ -f /etc/resolv.conf ] && cp -f /etc/resolv.conf "${CHROOT_DIR}/etc/resolv.conf"
if [ -d /etc/ssl ]; then
    mkdir -p "${CHROOT_DIR}/etc/ssl"
    cp -rf /etc/ssl/* "${CHROOT_DIR}/etc/ssl/" 2>/dev/null || true
fi

LD_LIBRARY_PATH="/lib:/usr/lib" chroot "${CHROOT_DIR}" \
    /bin/tome --library-dir /mnt/onboard --data-dir /mnt/onboard/.adds/tome/data
EXIT_CODE=$?

sync
cleanup_mounts

if [ "${EXIT_CODE}" -eq 42 ]; then
    # Explicit "Reboot to Nickel" requested by user.
    reboot
    exit 0
fi

# Exit code 0: gracefully restart stock Nickel UI.
if [ -x /usr/local/Kobo/nickel ]; then
    export LD_LIBRARY_PATH=/usr/local/Kobo:/usr/lib:/lib
    export QWS_DISPLAY=Transformed:Rot0
    /usr/local/Kobo/nickel -platform kobo &
fi

exit 0
