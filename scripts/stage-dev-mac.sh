#!/bin/bash
# Stage an already compiled executable for local Dev tests, never over a live MCP bridge.
set -euo pipefail
binary=${1:?Usage: stage-dev-mac.sh executable build-number [dev-bundle]}
version=${2:?Expected a Dev build number}
template=${3:-/Applications/GhostCut Dev.app}
plist=/usr/libexec/PlistBuddy
if [[ ! -x "$binary" || ! -f "$binary" || ! "$version" =~ ^[0-9]+(\.[0-9]+){0,2}$ ]]; then
    echo "Expected an executable file and a numeric build number." >&2
    exit 1
fi
if [[ "$("$plist" -c 'Print :CFBundleIdentifier' "$template/Contents/Info.plist")" != com.freesuton.GhostCut.Dev ]]; then
    echo "Expected a GhostCut Dev template." >&2
    exit 1
fi
root=$(cd "$(dirname "$0")/.." && pwd)
mkdir -p "$root/build"
stage=$(mktemp -d "$root/build/dev-$version.XXXXXX")
app="$stage/GhostCut Dev.app"
ditto "$template" "$app"
cp "$binary" "$app/Contents/MacOS/GhostCut"
for key in CFBundleVersion CFBundleShortVersionString; do
    "$plist" -c "Set :$key $version" "$app/Contents/Info.plist"
done
codesign --force --sign - "$app"
codesign --verify --strict --deep "$app"
printf '%s\n' "$app"
