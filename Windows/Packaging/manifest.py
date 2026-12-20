"""Generate an explicit NSIS uninstall list. Never recursively remove user files."""
import sys
from pathlib import Path

root, output = map(Path, sys.argv[1:])
paths = sorted(root.rglob('*'), key=lambda f: (-len(f.parts), f.as_posix()))
with output.open("w", encoding="utf-8-sig") as stream:
    for f in paths:
        if f.is_file():
            name = str(f.relative_to(root)).replace("/", "\\").replace("$", "$$")
            print(f'Delete "$INSTDIR\\{name}"', file=stream)
    # A failed file deletion should keep the uninstaller registered for a retry.
    # Non-empty folders containing the user's own files are allowed to remain.
    print('IfErrors gc_delete_failed', file=stream)
    for f in paths:
        if f.is_dir():
            name = str(f.relative_to(root)).replace("/", "\\").replace("$", "$$")
            print(f'RMDir "$INSTDIR\\{name}"', file=stream)
    print('ClearErrors\nGoto gc_delete_done\ngc_delete_failed:\nSetErrors\ngc_delete_done:', file=stream)
