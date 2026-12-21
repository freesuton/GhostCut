"""Download exactly one GhostCut installer from this repository's GitHub Release."""
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile


TAG = re.compile(r"(?:win-)?v([0-9]+\.[0-9]+\.[0-9]+)(?:-[A-Za-z0-9.]+)?")


def select_installer(release, tag, expected):
    match = TAG.fullmatch(tag)
    if not match or release["tag_name"] != tag:
        raise ValueError("Expected a matching release tag such as v1.4.0")
    version = match.group(1)
    names = {f"GhostCut-{prefix}{version}-x64-Setup.exe" for prefix in ("", "Dev-")}
    assets = [a for a in release["assets"] if a["name"] in names and a["state"] == "uploaded"]
    if len(assets) != 1:
        raise ValueError(f"Expected one uploaded Windows x64 installer for {tag}, found {len(assets)}")
    asset = assets[0]
    digest = re.fullmatch(r"sha256:([0-9a-f]{64})", asset.get("digest") or "")
    if not digest or asset["size"] <= 0:
        raise ValueError("Missing release asset SHA-256 or size")
    if expected and digest.group(1) != expected.lower():
        raise ValueError("The release asset differs from the local SHA-256")
    return version, asset


def verify_file(path, asset):
    if path.stat().st_size != asset["size"]:
        raise ValueError("Incomplete installer download")
    sha = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            sha.update(block)
    if "sha256:" + sha.hexdigest() != asset["digest"]:
        raise ValueError("Downloaded installer SHA-256 mismatch")
    return sha.hexdigest()


def main():
    repo = os.environ["GITHUB_REPOSITORY"]
    tag = os.environ["RELEASE_TAG"].strip()
    if not TAG.fullmatch(tag):
        raise ValueError("Invalid release tag")
    release = json.loads(subprocess.check_output(["gh", "api", f"repos/{repo}/releases/tags/{tag}"]))
    version, asset = select_installer(release, tag, os.getenv("EXPECTED_SHA256", "").strip())
    folder = Path(tempfile.mkdtemp(dir=os.environ["RUNNER_TEMP"]))
    path = folder / asset["name"]
    # Pin the asset ID. A replacement under the same filename must not change this run.
    with path.open("xb") as out:
        subprocess.run(["gh", "api", "-H", "Accept: application/octet-stream",
                        f"repos/{repo}/releases/assets/{asset['id']}"], stdout=out, check=True)
    digest = verify_file(path, asset)
    print(f"Verified {path.name} ({asset['size']} bytes) SHA-256 {digest}")
    with open(os.environ["GITHUB_OUTPUT"], "a", encoding="utf-8") as out:
        print(f"installer={path}\nversion={version}", file=out)
    with open(os.environ["GITHUB_STEP_SUMMARY"], "a", encoding="utf-8") as out:
        print(f"Verified {path.name} from {tag}\n\nSHA-256 {digest}", file=out)


if __name__ == "__main__":
    main()
