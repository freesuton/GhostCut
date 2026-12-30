"""Generate and validate windows-appcast.xml for GhostCut Windows releases."""
import argparse
import email.utils
import hashlib
import re
import sys
import urllib.parse
import xml.etree.ElementTree as ET
from pathlib import Path
from xml.sax.saxutils import escape


def validate_https(url: str) -> str:
    parsed = urllib.parse.urlparse(url.strip())
    if parsed.scheme.lower() != "https" or not parsed.netloc or "@" in parsed.netloc:
        raise ValueError(f"Update URL must be a plain HTTPS URL: {url}")
    return url.strip()


def validate_version(version: str) -> str:
    clean = version.strip()
    if not re.fullmatch(r"\d+\.\d+\.\d+(?:-[0-9A-Za-z.]+)?", clean):
        raise ValueError(f"Invalid release version: {version}")
    return clean


def build_appcast(
    version: str,
    url: str,
    link: str,
    length: int,
    sha256: str,
    notes: str = "",
    patches: list[dict] | None = None,
) -> str:
    version = validate_version(version)
    url = validate_https(url)
    link = validate_https(link)
    if length <= 0:
        raise ValueError("Installer length must be positive")
    sha256 = sha256.strip().lower()
    if not re.fullmatch(r"[0-9a-f]{64}", sha256):
        raise ValueError("Invalid SHA-256 hex digest")
    if "]]>" in notes:
        raise ValueError("Release notes cannot contain ']]>'")
    lines = [line.strip() for line in notes.splitlines() if line.strip()]
    changes_xml = ""
    if lines:
        changes_xml = "\n      <changes><![CDATA[" + "\n".join(lines) + "]]></changes>"

    deltas_xml = ""
    if patches:
        rows = []
        for patch in patches:
            p_from = validate_version(patch["fromVersion"])
            p_url = validate_https(patch["url"])
            p_len = int(patch["length"])
            p_sha = str(patch["sha256"]).strip().lower()
            if p_len <= 0:
                raise ValueError(f"Patch length must be positive for {p_from}")
            if not re.fullmatch(r"[0-9a-f]{64}", p_sha):
                raise ValueError(f"Invalid patch SHA-256 for {p_from}")
            # Use <sparkle:patch> (not <enclosure>) so pre-1.4.3 builds safely keep the full <enclosure>.
            rows.append(
                f'        <sparkle:patch url="{escape(p_url)}" sparkle:deltaFrom="{escape(p_from)}" '
                f'length="{p_len}" sparkle:os="windows" sparkle:sha256="{p_sha}" type="application/zip"/>'
            )
        deltas_xml = "\n      <sparkle:deltas>\n" + "\n".join(rows) + "\n      </sparkle:deltas>"

    pub_date = email.utils.formatdate(usegmt=True).replace("GMT", "+0000")
    xml_text = f"""<?xml version="1.0" encoding="utf-8"?>
<rss version="2.0" xmlns:sparkle="http://www.andymatuschak.org/xml-namespaces/sparkle">
  <channel>
    <title>GhostCut Windows</title>
    <item>
      <title>Version {escape(version)}</title>
      <pubDate>{escape(pub_date)}</pubDate>
      <sparkle:shortVersionString>{escape(version)}</sparkle:shortVersionString>
      <link>{escape(link)}</link>{changes_xml}
      <enclosure url="{escape(url)}" length="{length}" sparkle:os="windows" sparkle:sha256="{sha256}" type="application/octet-stream"/>{deltas_xml}
    </item>
  </channel>
</rss>
"""
    # Confirm generated XML parses cleanly.
    root = ET.fromstring(xml_text)
    if root.tag != "rss" or root.find("channel/item") is None:
        raise ValueError("Generated appcast failed XML validation")
    return xml_text


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description="Write a verified GhostCut Windows Sparkle appcast.xml.")
    parser.add_argument("--version", required=True)
    parser.add_argument("--url", required=True, help="Direct HTTPS installer download URL")
    parser.add_argument("--link", required=True, help="HTTPS GitHub Release page URL")
    parser.add_argument("--installer", type=Path, help="Local Setup.exe to measure length and SHA-256")
    parser.add_argument("--length", type=int, default=0)
    parser.add_argument("--sha256", default="")
    parser.add_argument("--notes", default="")
    parser.add_argument("--notes-file", type=Path)
    parser.add_argument(
        "--patch",
        action="append",
        default=[],
        help="Incremental patch spec: <fromVersion>|<httpsUrl>|<localPatchZipPath>",
    )
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args(argv)

    length = args.length
    sha256 = args.sha256
    if args.installer:
        data = args.installer.read_bytes()
        length = len(data)
        sha256 = hashlib.sha256(data).hexdigest()

    patches = []
    for raw in args.patch:
        parts = raw.split("|", 2)
        if len(parts) != 3:
            raise ValueError(f"Invalid --patch spec (expected fromVersion|url|file): {raw}")
        from_ver, patch_url, patch_file = parts[0].strip(), parts[1].strip(), Path(parts[2].strip())
        pdata = patch_file.read_bytes()
        patches.append({
            "fromVersion": from_ver,
            "url": patch_url,
            "length": len(pdata),
            "sha256": hashlib.sha256(pdata).hexdigest(),
        })

    notes = args.notes
    if args.notes_file:
        notes = args.notes_file.read_text(encoding="utf-8")

    xml_text = build_appcast(args.version, args.url, args.link, length, sha256, notes, patches=patches)
    args.output.write_text(xml_text, encoding="utf-8")
    print(f"Wrote {args.output} for GhostCut Windows {args.version} ({length} bytes, sha256={sha256[:12]}..., {len(patches)} patch(es))")
    return 0


if __name__ == "__main__":
    sys.exit(main())
