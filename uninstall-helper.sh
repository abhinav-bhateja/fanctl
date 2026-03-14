#!/bin/sh
set -eu

LABEL="com.abhbhate1.fanctld"
PLIST_DST="/Library/LaunchDaemons/$LABEL.plist"

if [ "$(id -u)" -ne 0 ]; then
  echo "Run this script with sudo." >&2
  exit 1
fi

TARGET_USER="${SUDO_USER:-$USER}"
TARGET_HOME="$(eval echo "~$TARGET_USER")"
SOCKET_PATH="$TARGET_HOME/.fanctld.sock"

launchctl bootout system "$PLIST_DST" >/dev/null 2>&1 || true
rm -f "$PLIST_DST"
rm -f "$SOCKET_PATH"

echo "fanctl helper uninstalled"
