#!/bin/bash
# Run against a built GhostCut executable. Requires ffmpeg and Python 3.
set -euo pipefail
binary="${1:?Pass the path to GhostCut.app/Contents/MacOS/GhostCut}"
scratch=$(mktemp -d)
trap 'rm -rf "$scratch"' EXIT
ffmpeg -v error -f lavfi -i "testsrc=size=704x424:rate=30:duration=4" \
    -vf "drawgrid=width=43:height=39:thickness=2:color=gray,drawbox=x=270:y=130:w=164:h=164:color=black:t=fill,drawbox=x=332:y=192:w=40:h=40:color=white:t=fill,crop=640:360:32+10*sin(n*1.6):32+6*cos(n*1.3)" \
    -c:v libx264 -crf 10 -pix_fmt yuv420p "$scratch/shake.mov"
"$binary" --selftest "$scratch/shake.mov" "$scratch/workflow.room" --stabilization-workflow
"$binary" --selftest "$scratch/shake.mov" "$scratch/result.mp4" --stabilization
python3 - "$scratch/shake.mov" "$scratch/result.mp4" <<'PY'
from statistics import pstdev
import subprocess,sys,math
def measure(file):
    data=subprocess.check_output(['ffmpeg','-loglevel','error','-i',file,'-vf','crop=100:100','-pix_fmt','gray','-f','rawvideo','-'])
    xy=[]
    for n in range(0,len(data),10000):
        pts=[i for i,v in enumerate(data[n:n+10000]) if v>180]
        assert len(pts)>500
        xy.append((sum(i%100 for i in pts)/len(pts),sum(i//100 for i in pts)/len(pts)))
    std=list(map(pstdev,zip(*xy)))
    print(file,len(xy),std)
    assert len(xy)==120
    return math.hypot(*std)
before,after=map(measure,sys.argv[1:])
print('reduction',1-after/before)
assert after/before<0.25
PY
