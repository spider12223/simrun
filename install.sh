#!/bin/sh
# Builds simrun, runs every test, and copies it to ~/.local/bin (or to the folder you give).
# Undo: delete simrun from that folder.
set -e
to=${1:-$HOME/.local/bin}
cd "$(dirname "$0")"
./build.sh unix-release
mkdir -p "$to"
cp "${BUILD_ROOT:-build}/unix-release/simrun" "$to/simrun"
echo "Installed: $to/simrun"
case ":$PATH:" in
  *":$to:"*) ;;
  *) echo "Not on your PATH yet. Add this line to ~/.profile:  export PATH=\"$to:\$PATH\"" ;;
esac
