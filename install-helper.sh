#!/bin/sh
set -eu

LABEL="com.abhbhate1.fanctld"
ROOT_DIR="$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)"
PLIST_DST="/Library/LaunchDaemons/$LABEL.plist"

if [ "$(id -u)" -ne 0 ]; then
  echo "Run this script with sudo." >&2
  exit 1
fi

TARGET_USER="${SUDO_USER:-$USER}"
TARGET_HOME="$(eval echo "~$TARGET_USER")"
HELPER_BIN="$TARGET_HOME/.local/bin/fanctld"
CLIENT_BIN="$TARGET_HOME/.local/bin/fanctl"

if [ ! -x "$HELPER_BIN" ] || [ ! -x "$CLIENT_BIN" ]; then
  echo "Run 'make install' in $ROOT_DIR first." >&2
  exit 1
fi

cat > "$PLIST_DST" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>Label</key>
  <string>$LABEL</string>
  <key>ProgramArguments</key>
  <array>
    <string>$HELPER_BIN</string>
  </array>
  <key>RunAtLoad</key>
  <true/>
  <key>KeepAlive</key>
  <true/>
  <key>EnvironmentVariables</key>
  <dict>
    <key>SUDO_USER</key>
    <string>$TARGET_USER</string>
  </dict>
  <key>StandardOutPath</key>
  <string>/tmp/fanctld.log</string>
  <key>StandardErrorPath</key>
  <string>/tmp/fanctld.log</string>
</dict>
</plist>
EOF
chmod 644 "$PLIST_DST"
launchctl bootout system "$PLIST_DST" >/dev/null 2>&1 || true
launchctl bootstrap system "$PLIST_DST"
launchctl kickstart -k "system/$LABEL"

echo "fanctl helper installed"
echo "Use: fanstatus | fanmax | fanauto"
