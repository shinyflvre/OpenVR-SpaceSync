#!/bin/bash
# Added for SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md
#
#   ./install.sh             install or update SpaceSync for this user
#   ./install.sh uninstall   remove it again, settings and calibration stay
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
target="$HOME/.local/lib/SpaceSync"
menu="${XDG_DATA_HOME:-$HOME/.local/share}/applications/spacesync.desktop"

stop() { echo "$1" >&2; exit 1; }

[ "$(id -u)" != 0 ] || stop "Run this as your normal user, not as root."
if pgrep -x vrserver > /dev/null; then stop "Close SteamVR first."; fi
if pgrep -x SpaceSync > /dev/null; then stop "Close SpaceSync first."; fi

paths="${XDG_CONFIG_HOME:-$HOME/.config}/openvr/openvrpaths.vrpath"
[ -f "$paths" ] || stop "SteamVR was not found. Start it once and try again."

# the program knows where SteamVR is, other OpenVR runtimes do not have this tool
program="$here/SpaceSync"
[ -x "$program" ] || program="$target/SpaceSync"
steamvr=$("$program" -openvrpath) || stop "SteamVR was not found."
register="$steamvr/bin/vrpathreg.sh"
[ -f "$register" ] || stop "$steamvr is not SteamVR. Make SteamVR the active OpenVR runtime and try again."

if [ "${1:-}" = uninstall ]; then
	"$target/SpaceSync" -removemanifest || true
	bash "$register" removedriver "$target/driver" || true
	rm -rf "$target" "$menu"
	echo "SpaceSync is removed. Your settings are still in ${XDG_CONFIG_HOME:-$HOME/.config}/SpaceSync"
	exit
fi

if [ "$here" != "$target" ]; then
	mkdir -p "$(dirname "$target")"
	rm -rf "$target.new"
	cp -r "$here" "$target.new"
	rm -rf "$target"
	mv "$target.new" "$target"
fi

bash "$register" removedriver "$target/driver" > /dev/null 2>&1 || true
bash "$register" adddriver "$target/driver"
grep -qF "$target/driver" "$paths" || stop "SteamVR did not accept the driver."
"$target/SpaceSync" -activatemultipledrivers
"$target/SpaceSync" -installmanifest

mkdir -p "$(dirname "$menu")"
cat > "$menu" <<END
[Desktop Entry]
Type=Application
Name=SpaceSync
Comment=Aligns lighthouse devices with SLAM headsets
Exec="$target/SpaceSync"
Icon=$target/icon.png
Categories=Utility;
END
echo "SpaceSync is installed. It starts together with SteamVR."
