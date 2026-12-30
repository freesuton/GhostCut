#!/usr/bin/env python3
"""Generate verified Sparkle binary delta patches (.delta) and signed macOS appcast.xml."""
import argparse
import email.utils
import plistlib
import shutil
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET
from pathlib import Path
from xml.sax.saxutils import escape


def find_sparkle_tool(project_dir: Path, name: str) -> Path:
    candidates = [
        project_dir / "build/sparkle-tools/bin" / name,
        Path.home() / "Library/Caches/GhostCutRelease/DerivedData/SourcePackages/artifacts/sparkle/Sparkle/bin" / name,
    ]
    for path in candidates:
        if path.is_file() and path.stat().st_mode & 0o111:
            return path
    found = shutil.which(name)
    if found:
        return Path(found)
    raise SystemExit(f"Missing Sparkle CLI tool '{name}'. Checked: {', '.join(str(c) for c in candidates)}")


def bundle_versions(app: Path) -> tuple[str, str, str]:
    plist_path = app / "Contents/Info.plist"
    with plist_path.open("rb") as f:
        info = plistlib.load(f)
    short = str(info.get("CFBundleShortVersionString", "")).strip()
    build = str(info.get("CFBundleVersion", "")).strip()
    minimum = str(info.get("LSMinimumSystemVersion", "14.0")).strip() or "14.0"
    if not short or not build:
        raise SystemExit(f"Missing CFBundleShortVersionString or CFBundleVersion in {plist_path}")
    return short, build, minimum


def sign_and_verify(sign_update: Path, account: str, artifact: Path) -> str:
    attrs = subprocess.check_output(
        [str(sign_update), "--account", account, str(artifact)],
        text=True,
    ).strip()
    sig = subprocess.check_output(
        [str(sign_update), "--account", account, "-p", str(artifact)],
        text=True,
    ).strip()
    subprocess.run(
        [str(sign_update), "--account", account, "--verify", str(artifact), sig],
        check=True,
        stdout=subprocess.DEVNULL,
    )
    return attrs


def build_delta(binary_delta: Path, old_app: Path, new_app: Path, out_delta: Path) -> None:
    if out_delta.exists():
        out_delta.unlink()
    subprocess.run(
        [str(binary_delta), "create", str(old_app), str(new_app), str(out_delta)],
        check=True,
    )
    # Verify the generated patch applies cleanly and preserves the exact code signature.
    with tempfile.TemporaryDirectory(prefix="gc-delta-verify-") as tmp:
        patched = Path(tmp) / "GhostCut.app"
        subprocess.run(
            [str(binary_delta), "apply", str(old_app), str(patched), str(out_delta)],
            check=True,
        )
        subprocess.run(
            ["codesign", "--verify", "--deep", "--strict", str(patched)],
            check=True,
        )


def build_appcast_xml(
    short_version: str,
    build_version: str,
    minimum_os: str,
    repo: str,
    tag: str,
    dmg_name: str,
    dmg_sig_attrs: str,
    deltas: list[tuple[str, str, str]],
    notes: str = "",
    delta_repo: str = "",
) -> str:
    if "]]>" in notes:
        raise ValueError("Release notes cannot contain ']]>'")
    lines = [line.strip() for line in notes.splitlines() if line.strip()]
    changes_xml = ""
    if lines:
        changes_xml = "\n      <changes><![CDATA[" + "\n".join(lines) + "]]></changes>"

    effective_delta_repo = delta_repo or repo
    deltas_xml = ""
    if deltas:
        entries = []
        for from_build, filename, sig_attrs in deltas:
            url = f"https://github.com/{effective_delta_repo}/releases/download/{tag}/{filename}"
            entries.append(
                f'        <enclosure url="{escape(url)}" sparkle:deltaFrom="{escape(from_build)}" '
                f'{sig_attrs} type="application/octet-stream"/>'
            )
        deltas_xml = "\n      <sparkle:deltas>\n" + "\n".join(entries) + "\n      </sparkle:deltas>"

    pub_date = email.utils.formatdate(usegmt=True).replace("GMT", "+0000")
    dmg_url = f"https://github.com/{repo}/releases/download/{tag}/{dmg_name}"
    xml_text = f"""<?xml version="1.0" encoding="utf-8"?>
<rss version="2.0" xmlns:sparkle="http://www.andymatuschak.org/xml-namespaces/sparkle">
  <channel>
    <title>GhostCut</title>
    <item>
      <title>Version {escape(short_version)}</title>
      <pubDate>{escape(pub_date)}</pubDate>
      <sparkle:version>{escape(build_version)}</sparkle:version>
      <sparkle:shortVersionString>{escape(short_version)}</sparkle:shortVersionString>
      <sparkle:minimumSystemVersion>{escape(minimum_os)}</sparkle:minimumSystemVersion>
      <link>https://github.com/{escape(repo)}/releases/tag/{escape(tag)}</link>{changes_xml}
      <enclosure url="{escape(dmg_url)}" {dmg_sig_attrs} type="application/octet-stream"/>{deltas_xml}
    </item>
  </channel>
</rss>
"""
    root = ET.fromstring(xml_text)
    if root.tag != "rss" or root.find("channel/item") is None:
        raise ValueError("Generated macOS appcast failed XML validation")
    return xml_text


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description="Create verified Sparkle .delta patches and signed appcast.xml.")
    parser.add_argument("--new-app", type=Path, required=True, help="Path to new GhostCut.app bundle")
    parser.add_argument("--old-app", type=Path, action="append", default=[], help="Previous GhostCut.app bundle(s) to diff from")
    parser.add_argument("--dmg", type=Path, required=True, help="Full release GhostCut.dmg")
    parser.add_argument("--dmg-name", default="GhostCut.dmg", help="Uploaded DMG asset filename")
    parser.add_argument("--out-dir", type=Path, required=True, help="Directory to write generated .delta files")
    parser.add_argument("--appcast", type=Path, required=True, help="Output path for appcast.xml")
    parser.add_argument("--repo", default="freesuton/GhostCut")
    parser.add_argument("--delta-repo", default="", help="Separate GitHub repo hosting .delta patch files (defaults to --repo)")
    parser.add_argument("--tag", default="", help="GitHub Release tag (defaults to v<shortVersion>)")
    parser.add_argument("--account", default="ghostcut", help="Sparkle Keychain account name")
    parser.add_argument("--notes", default="")
    parser.add_argument("--notes-file", type=Path)
    args = parser.parse_args(argv)

    project_dir = Path(__file__).resolve().parents[1]
    binary_delta = find_sparkle_tool(project_dir, "BinaryDelta")
    sign_update = find_sparkle_tool(project_dir, "sign_update")

    new_short, new_build, min_os = bundle_versions(args.new_app)
    tag = args.tag or f"v{new_short}"
    args.out_dir.mkdir(parents=True, exist_ok=True)

    dmg_sig_attrs = sign_and_verify(sign_update, args.account, args.dmg)
    print(f"Signed {args.dmg.name} ({args.dmg.stat().st_size} bytes)")

    deltas: list[tuple[str, str, str]] = []
    seen_builds: set[str] = set()
    for old_app in args.old_app:
        old_short, old_build, _ = bundle_versions(old_app)
        if old_build == new_build or old_build in seen_builds:
            continue
        seen_builds.add(old_build)
        delta_name = f"GhostCut{new_build}-{old_build}.delta"
        delta_path = args.out_dir / delta_name
        print(f"Creating delta {old_short} ({old_build}) -> {new_short} ({new_build})...")
        build_delta(binary_delta, old_app, args.new_app, delta_path)
        delta_sig_attrs = sign_and_verify(sign_update, args.account, delta_path)
        print(f"Verified & signed {delta_name} ({delta_path.stat().st_size} bytes)")
        deltas.append((old_build, delta_name, delta_sig_attrs))

    notes = args.notes
    if args.notes_file:
        notes = args.notes_file.read_text(encoding="utf-8")

    xml_text = build_appcast_xml(
        short_version=new_short,
        build_version=new_build,
        minimum_os=min_os,
        repo=args.repo,
        tag=tag,
        dmg_name=args.dmg_name,
        dmg_sig_attrs=dmg_sig_attrs,
        deltas=deltas,
        notes=notes,
        delta_repo=args.delta_repo,
    )
    args.appcast.write_text(xml_text, encoding="utf-8")
    print(f"Wrote {args.appcast} with {len(deltas)} delta patch(es)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
