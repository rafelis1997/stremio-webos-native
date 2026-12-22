#!/usr/bin/env bash
set -euo pipefail

# Copy to scripts/deploy.sh and set TV_HOST to your rooted LG webOS TV SSH target.
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
TV_HOST="${TV_HOST:-root@192.168.1.50}"
APP_ID="com.github.rafelis1997.stremionative"

ninja -j2 -C "$ROOT/build-arm"
python3 "$ROOT/packaging/pack_ipk.py"

IPK=$(ls -t "$ROOT"/dist/${APP_ID}_*_arm.ipk | head -n 1)
scp -O "$IPK" "$TV_HOST:/tmp/stremionative.ipk"

ssh "$TV_HOST" '
  killall stremio-native 2>/dev/null || true
  luna-send -n 1 luna://com.webos.appInstallService/dev/install "{\"id\":\"com.github.rafelis1997.stremionative\",\"ipkUrl\":\"/tmp/stremionative.ipk\",\"subscribe\":false}"
  sleep 6
  luna-send -n 1 luna://com.webos.service.applicationManager/launch "{\"id\":\"com.github.rafelis1997.stremionative\"}"
'
