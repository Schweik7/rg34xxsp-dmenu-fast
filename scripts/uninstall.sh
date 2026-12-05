#!/bin/bash
set -e

SO_DST="/mnt/vendor/lib/dmenu_fast.so"
DMENU_LN="/mnt/vendor/ctrl/dmenu_ln"

if [ "$(id -u)" -ne 0 ]; then
    echo "Please run as root."
    exit 1
fi

if [ -f "${DMENU_LN}.orig" ]; then
    cp -af "${DMENU_LN}.orig" "$DMENU_LN"
    echo "Restored ${DMENU_LN} from ${DMENU_LN}.orig"
else
    sed -i 's|LD_PRELOAD=/mnt/vendor/lib/dmenu_fast.so ||g' "$DMENU_LN"
    echo "Removed LD_PRELOAD from ${DMENU_LN}"
fi

rm -f "$SO_DST" /tmp/dmenu_fast.log
echo "Removed $SO_DST"

# Safely restart dmenu.bin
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
echo "Uninstalled and restarted original dmenu.bin."
