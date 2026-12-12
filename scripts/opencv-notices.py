"""Collect the original notices from the pinned OpenCV source and CMake install."""
from collections import defaultdict
from pathlib import Path
import re

root = Path(__file__).resolve().parents[1]
cv = root / 'build/cv/opencv-4.12.0'
licenses = root / 'build/cv/install/share/licenses/opencv4'
if not (cv / 'LICENSE').is_file() or not licenses.is_dir():
    raise SystemExit('Run scripts/build-opencv.sh first.')
notices = defaultdict(set)
folders = ['hal/carotene'] + ['modules/' + m for m in
                             ('core', 'imgproc', 'features2d', 'calib3d', 'flann', 'video')]
comments = re.compile(r'/\*.*?\*/|(?:^[ \t]*//[^\n]*\n)+', re.S | re.M)
for folder in folders:
    for path in sorted((cv / folder).rglob('*')):
        if path.suffix not in ('.cpp', '.hpp', '.h', '.c', '.inl') or not path.is_file():
            continue
        if folder.startswith('modules/') and path.relative_to(cv / folder).parts[0] not in ('src', 'include'):
            continue
        for match in comments.finditer(path.read_text(errors='replace')):
            block = match.group().strip()
            if not re.search(r'copyright|redistribution and use|permission is hereby', block, re.I):
                continue
            if block.startswith('//') or block.startswith(' //'):
                block = re.sub(r'^[ \t]*// ?', '', block, flags=re.M)
            else:
                block = re.sub(r'^[ \t]*\* ?', '', block[2:-2], flags=re.M)
            text = '\n'.join(line.rstrip() for line in block.strip().splitlines())
            notices[text].add(folder)
for p in sorted(licenses.iterdir()):
    if p.is_file():
        lines = (line.rstrip() for line in p.read_text().strip().splitlines())
        notice = '\n'.join(' ' + line if line.startswith('=======') else line for line in lines)
        notices[notice].add(p.name)
assert any('NVIDIA Corporation' in n for n in notices)
assert any('Edward Rosten' in n for n in notices)
assert any('SoftFloat' in n for n in notices)
output = root / 'GhostCut/Resources/OpenCV-Notices.txt'
with output.open('w') as f:
    f.write('OpenCV 4.12.0\nNotices from source modules and the CMake install.\n')
    f.write('Some notices cover optional components that are not linked into GhostCut.\n')
    for text, owners in notices.items():
        f.write('\n' + '-'*72 + '\n' + ', '.join(sorted(owners)) + '\n\n' + text + '\n')
