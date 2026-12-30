"""Build and verify minimal file-level Patch ZIP updates for GhostCut Windows portable installs."""
import argparse
import hashlib
import json
import shutil
import sys
import tempfile
import zipfile
from pathlib import Path, PurePosixPath


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def is_safe_relpath(rel: str) -> bool:
    if not rel or rel.startswith("/") or rel.startswith("\\") or "\\" in rel:
        return False
    p = PurePosixPath(rel)
    if p.is_absolute():
        return False
    for part in p.parts:
        if part in ("", ".", "..") or ":" in part:
            return False
    return True


def collect_files(root: Path) -> dict[str, tuple[str, int]]:
    out: dict[str, tuple[str, int]] = {}
    for p in sorted(root.rglob("*")):
        if not p.is_file() or p.name == ".DS_Store" or p.name.startswith("._"):
            continue
        rel = p.relative_to(root).as_posix()
        if not is_safe_relpath(rel):
            raise ValueError(f"Unsafe relative path in stage: {rel}")
        out[rel] = (sha256_file(p), p.stat().st_size)
    return out


def build_patch(
    old_stage: Path,
    new_stage: Path,
    from_version: str,
    to_version: str,
    output_zip: Path,
    verify: bool = True,
) -> tuple[int, str, list[str], list[str]]:
    old_map = collect_files(old_stage)
    new_map = collect_files(new_stage)

    changed: list[dict] = []
    for rel, (digest, size) in new_map.items():
        if rel == "manifest.json":
            raise ValueError("Stage directory cannot contain reserved manifest.json")
        if old_map.get(rel) != (digest, size):
            changed.append({"path": rel, "sha256": digest, "size": size})

    removed = sorted(rel for rel in old_map if rel not in new_map)
    if not changed and not removed:
        raise ValueError(f"No file differences between {old_stage} and {new_stage}")

    manifest = {
        "format": 1,
        "fromVersion": from_version.strip(),
        "toVersion": to_version.strip(),
        "files": changed,
        "removed": removed,
    }

    output_zip.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(output_zip, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=6) as zf:
        zf.writestr("manifest.json", json.dumps(manifest, indent=2) + "\n")
        for entry in changed:
            rel = entry["path"]
            zf.write(new_stage / rel, rel)

    with zipfile.ZipFile(output_zip, "r") as zf:
        bad = zf.testzip()
        if bad is not None:
            raise ValueError(f"Corrupted patch zip entry: {bad}")

    if verify:
        with tempfile.TemporaryDirectory(prefix="gc-win-patch-verify-") as tmp:
            copy_dir = Path(tmp) / "install"
            shutil.copytree(old_stage, copy_dir)
            apply_patch_dir(output_zip, copy_dir)
            after_map = collect_files(copy_dir)
            if after_map != new_map:
                diff_keys = sorted(set(after_map) ^ set(new_map))
                raise ValueError(f"Verified patched install did not match new stage (diff keys: {diff_keys[:5]})")

    zip_digest = sha256_file(output_zip)
    zip_size = output_zip.stat().st_size
    sha_file = Path(str(output_zip) + ".sha256")
    sha_file.write_text(f"{zip_digest}  {output_zip.name}\n", encoding="ascii")
    return zip_size, zip_digest, [e["path"] for e in changed], removed


def apply_patch_dir(patch_zip: Path, target_dir: Path) -> dict:
    with tempfile.TemporaryDirectory(prefix="gc-win-patch-stage-") as tmp:
        stage = Path(tmp)
        with zipfile.ZipFile(patch_zip, "r") as zf:
            for info in zf.infolist():
                if info.is_dir():
                    continue
                if not is_safe_relpath(info.filename):
                    raise ValueError(f"Unsafe zip entry: {info.filename}")
                mode = (info.external_attr >> 16) & 0o170000
                if mode == 0o120000:
                    raise ValueError(f"Symlink entry rejected: {info.filename}")
            zf.extractall(stage)

        manifest_path = stage / "manifest.json"
        manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
        if manifest.get("format") != 1:
            raise ValueError(f"Unsupported patch manifest format: {manifest.get('format')}")
        for entry in manifest.get("files", []):
            rel = entry["path"]
            if not is_safe_relpath(rel):
                raise ValueError(f"Unsafe manifest path: {rel}")
            src = stage / rel
            if not src.is_file():
                raise ValueError(f"Missing staged file: {rel}")
            if sha256_file(src) != entry["sha256"].lower():
                raise ValueError(f"SHA-256 mismatch for {rel}")
            dst = target_dir / rel
            dst.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(src, dst)
        for rel in manifest.get("removed", []):
            if not is_safe_relpath(rel):
                raise ValueError(f"Unsafe removed path: {rel}")
            dst = target_dir / rel
            if dst.is_file():
                dst.unlink()
        return manifest


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description="Create and verify a GhostCut Windows incremental patch ZIP.")
    parser.add_argument("--old-stage", type=Path, required=True)
    parser.add_argument("--new-stage", type=Path, required=True)
    parser.add_argument("--from-version", required=True)
    parser.add_argument("--to-version", required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--no-verify", action="store_true")
    args = parser.parse_args(argv)

    size, digest, changed, removed = build_patch(
        args.old_stage, args.new_stage, args.from_version, args.to_version, args.output, verify=not args.no_verify
    )
    print(f"Created {args.output.name}: {size} bytes ({size / (1024 * 1024):.2f} MB), sha256={digest}")
    print(f"Changed ({len(changed)}): {', '.join(changed)}")
    if removed:
        print(f"Removed ({len(removed)}): {', '.join(removed)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
