#!/bin/bash
set -e

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
SO_SRC="$ROOT_DIR/prebuilt/dmenu_fast.so"
SO_DST="/mnt/vendor/lib/dmenu_fast.so"
DMENU_LN="/mnt/vendor/ctrl/dmenu_ln"
DMENU_BIN="/mnt/vendor/bin/dmenu.bin"

if [ "$(id -u)" -ne 0 ]; then
    echo "Please run as root."
    exit 1
fi

if [ ! -f "$SO_SRC" ]; then
    echo "Missing $SO_SRC"
    exit 1
fi

if [ ! -f "$DMENU_LN" ] || [ ! -f "$DMENU_BIN" ]; then
    echo "This does not look like an Anbernic Stock OS environment."
    exit 1
fi

echo "Checking dmenu.bin fingerprint..."
if command -v readelf >/dev/null 2>&1; then
    BUILD_ID=$(readelf -n "$DMENU_BIN" 2>/dev/null | awk '/Build ID:/{print $3}')
    echo "dmenu.bin Build ID: ${BUILD_ID:-unknown}"
    if [ "$BUILD_ID" != "879d25b2891857831af6496c291b7b79422e977c" ]; then
        echo "Warning: Build ID differs from tested RG34XXSP binary (879d25b2891857831af6496c291b7b79422e977c)."
        echo "dmenu_fast.so will safely fall back to Plan A (cache optimization only) if memory bytes mismatch."
    fi
fi

# Backup original dmenu_ln once
if [ ! -f "${DMENU_LN}.orig" ]; then
    cp -a "$DMENU_LN" "${DMENU_LN}.orig"
    echo "Backed up original script to ${DMENU_LN}.orig"
fi

cp -f "$SO_SRC" "$SO_DST"
chmod 755 "$SO_DST"

# Patch dmenu_ln cleanly from backup
cp -f "${DMENU_LN}.orig" "$DMENU_LN"
sed -i 's|if \$CMD >|if LD_PRELOAD=/mnt/vendor/lib/dmenu_fast.so \$CMD >|g' "$DMENU_LN"
chmod 755 "$DMENU_LN"
echo "Installed $SO_DST and updated $DMENU_LN"

# Safely restart dmenu.bin with VT unlock
echo "Restarting dmenu.bin..."
P_LOAD=$(pgrep -f "/mnt/vendor/ctrl/[l]oadapp.sh" || true)
P_LN=$(pgrep -f "/mnt/vendor/ctrl/[d]menu_ln" || true)
P_BIN=$(pidof dmenu.bin || true)
[ -n "$P_LOAD" ] && kill -STOP $P_LOAD 2>/dev/null || true
[ -n "$P_BIN" ] || [ -n "$P_LN" ] && kill -9 $P_BIN $P_LN 2>/dev/null || true

if command -v python3 >/dev/null 2>&1; then
    python3 - <<'PYEOF'
import fcntl, os
for i in range(1, 7):
    try:
        fd = os.open(f"/dev/tty{i}", os.O_RDWR | os.O_NONBLOCK)
        fcntl.ioctl(fd, 0x4B3A, 0)
        os.close(fd)
    except Exception:
        pass
try:
    fd = os.open("/dev/tty0", os.O_RDWR | os.O_NONBLOCK)
    for cmd, arg in [(0x560C, 0), (0x5608, 2), (0x5608, 3), (0x5608, 4)]:
        try:
            fcntl.ioctl(fd, cmd, arg)
        except Exception:
            pass
    os.close(fd)
except Exception:
    pass
PYEOF
fi

[ -n "$P_LOAD" ] && kill -CONT $P_LOAD 2>/dev/null || true
sleep 2

echo "Done! Check status:"
cat /tmp/dmenu_fast.log 2>/dev/null || echo "(Log will appear after dmenu.bin starts)"
