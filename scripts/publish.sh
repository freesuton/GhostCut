#!/bin/zsh
# Publishes the DMG that release.sh built: a GitHub Release (v<version>) holding GhostCut.dmg, then the Sparkle
# update feed (appcast.xml, committed to main) pointing at it.
#
# Run release.sh first. Needs the Sparkle signing key (keychain account "ghostcut", made with generate_keys --account ghostcut)
# in the login keychain and `gh` signed in.
# Release notes, a change a line: RELEASE_NOTES=$'First change\nSecond change' ./scripts/publish.sh
# They're listed on the GitHub Release and in the update alert (the feed item's <changes>).
set -euo pipefail

PROJECT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
APP=GhostCut
REPO=freesuton/GhostCut
DELTA_REPO="${DELTA_REPO:-freesuton/GhostCut-updates}"
WORK="$HOME/Library/Caches/GhostCutRelease"
SIGN_UPDATE="$WORK/DerivedData/SourcePackages/artifacts/sparkle/Sparkle/bin/sign_update"
[[ -x "$SIGN_UPDATE" ]] || SIGN_UPDATE="$PROJECT_DIR/build/sparkle-tools/bin/sign_update"

settings=$(xcodebuild -project "$PROJECT_DIR/$APP.xcodeproj" -scheme "$APP" -configuration Release -showBuildSettings 2>/dev/null)
VERSION=$(print -r -- "$settings" | awk -F' = ' '/ MARKETING_VERSION = /{print $2; exit}')
BUILD=$(print -r -- "$settings" | awk -F' = ' '/ CURRENT_PROJECT_VERSION = /{print $2; exit}')
MINIMUM=$(print -r -- "$settings" | awk -F' = ' '/ MACOSX_DEPLOYMENT_TARGET = /{print $2; exit}')
TAG="v$VERSION"
SOURCE="$PROJECT_DIR/dist/$APP-$VERSION.dmg"
[[ -f "$SOURCE" ]] || { echo "No $SOURCE — run scripts/release.sh first."; exit 1; }
[[ -x "$SIGN_UPDATE" ]] || { echo "Sparkle's sign_update isn't built — run scripts/release.sh first."; exit 1; }
if gh release view "$TAG" --repo "$REPO" >/dev/null 2>&1; then
  echo "Release $TAG already exists. Raise the version (and build number) first."
  exit 1
fi

echo "==> $APP $VERSION ($BUILD)"
# Every release names its file GhostCut.dmg, so …/releases/latest/download/GhostCut.dmg always works.
mkdir -p "$WORK/publish"
DMG="$WORK/publish/$APP.dmg"
cp "$SOURCE" "$DMG"

echo "==> Signing the update for Sparkle"
signature=$("$SIGN_UPDATE" --account ghostcut "$DMG")

changes=("${(@f)${RELEASE_NOTES:-}}")
changes=(${changes:#})
[[ "${RELEASE_NOTES:-}" != *']]>'* ]] || { echo "RELEASE_NOTES can't contain ]]>."; exit 1; }
notes="$APP $VERSION"
(( ${#changes} )) && notes=$(printf -- '- %s\n' "${changes[@]}")
changes_xml=""
(( ${#changes} )) && changes_xml="
      <changes><![CDATA[${(pj:\n:)changes}]]></changes>"

UPLOAD_ASSETS=("$DMG")
DELTA_FILES=()
if [[ -n "${PREVIOUS_APPS:-}" && -d "$WORK/export/$APP.app" ]]; then
  DELTA_DIR="$WORK/publish/deltas"
  rm -rf "$DELTA_DIR"
  mkdir -p "$DELTA_DIR"
  DELTA_ARGS=(--new-app "$WORK/export/$APP.app" --dmg "$DMG" --out-dir "$DELTA_DIR" --appcast "$WORK/publish/appcast.xml" --repo "$REPO" --delta-repo "$DELTA_REPO" --tag "$TAG" --account ghostcut --notes "${RELEASE_NOTES:-}")
  for prev in ${(s.:.)PREVIOUS_APPS}; do
    [[ -d "$prev" ]] && DELTA_ARGS+=(--old-app "$prev")
  done
  python3 "$PROJECT_DIR/scripts/make-mac-delta.py" "${DELTA_ARGS[@]}"
  for df in "$DELTA_DIR"/*.delta(N); do
    DELTA_FILES+=("$df")
  done
fi

if (( ${#DELTA_FILES} )); then
  if [[ "$DELTA_REPO" == "$REPO" ]]; then
    UPLOAD_ASSETS+=("${DELTA_FILES[@]}")
  else
    echo "==> Uploading ${#DELTA_FILES} delta patch(es) to $DELTA_REPO ($TAG)"
    gh release create "$TAG" "${DELTA_FILES[@]}" --repo "$DELTA_REPO" --title "$APP $VERSION Incremental Patches" --notes "Automated incremental update patches for $APP $VERSION."
  fi
fi

echo "==> Creating GitHub Release $TAG"
gh release create "$TAG" "${UPLOAD_ASSETS[@]}" --repo "$REPO" --title "$APP $VERSION" --notes "$notes"

echo "==> Publishing the update feed"
if [[ -f "$WORK/publish/appcast.xml" ]]; then
  cp "$WORK/publish/appcast.xml" "$PROJECT_DIR/appcast.xml"
else
  cat > "$PROJECT_DIR/appcast.xml" <<XML
<?xml version="1.0" encoding="utf-8"?>
<rss version="2.0" xmlns:sparkle="http://www.andymatuschak.org/xml-namespaces/sparkle">
  <channel>
    <title>$APP</title>
    <item>
      <title>Version $VERSION</title>
      <pubDate>$(LC_ALL=C date -u "+%a, %d %b %Y %H:%M:%S +0000")</pubDate>
      <sparkle:version>$BUILD</sparkle:version>
      <sparkle:shortVersionString>$VERSION</sparkle:shortVersionString>
      <sparkle:minimumSystemVersion>$MINIMUM</sparkle:minimumSystemVersion>
      <link>https://github.com/$REPO/releases/tag/$TAG</link>$changes_xml
      <enclosure url="https://github.com/$REPO/releases/download/$TAG/$APP.dmg" $signature type="application/octet-stream"/>
    </item>
  </channel>
</rss>
XML
fi
git -C "$PROJECT_DIR" add appcast.xml
git -C "$PROJECT_DIR" commit -q -m "Publish update feed for $APP $VERSION"
git -C "$PROJECT_DIR" push -q
echo "==> Done: https://github.com/$REPO/releases/tag/$TAG"
