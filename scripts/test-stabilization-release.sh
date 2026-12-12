#!/bin/bash
# macOS release smoke checks. Use a fresh directory, a landscape 4K SDR clip,
# and a copy of a pre-stabilization project. Needs ffmpeg with VideoToolbox.
set -euo pipefail
bin="${1:?GhostCut executable}"
out="${2:?New folder for outputs}"
sdr="${3:?Short landscape 4K SDR footage}"
legacy="${4:?Older GhostCut or Editroom project}"
mkdir "$out"
run_check() {
    local label=$1
    shift
    /usr/bin/time -l "$bin" --selftest "$@" 2>&1 | tee "$out/$label.log"
}
run_check legacy "$legacy" "$out/resaved.room" --stabilization-legacy
grep -q 'LEGACY OK' "$out/legacy.log"
run_check fourk "$sdr" "$out/fourk.mp4" --stabilization --perspective --parity

# Known HLG signals at 75% and 95% in the two static gray patches.
ffmpeg -nostdin -v error -n -f lavfi -i 'testsrc2=size=1280x720:rate=30:duration=3' \
    -vf 'drawgrid=width=87:height=81:thickness=4:color=gray,drawbox=x=220:y=120:w=300:h=230:color=0xbfbfbf:t=fill,drawbox=x=750:y=120:w=300:h=230:color=0xf2f2f2:t=fill,crop=1152:648:64+12*sin(n*1.6):36+8*cos(n*1.3),scale=3840:2160:out_color_matrix=bt2020,format=yuv420p10le' \
    -c:v hevc_videotoolbox -b:v 35000k -tag:v hvc1 -color_primaries bt2020 -color_trc arib-std-b67 -colorspace bt2020nc "$out/raw.mov"
ffmpeg -nostdin -v error -n -i "$out/raw.mov" -c copy \
    -bsf:v hevc_metadata=colour_primaries=9:transfer_characteristics=18:matrix_coefficients=9 \
    -color_primaries bt2020 -color_trc arib-std-b67 -colorspace bt2020nc -tag:v hvc1 -movflags +write_colr "$out/chart.mov"
run_check hdr "$out/chart.mov" "$out/hdr.mp4" --stabilization --perspective --hlg --parity
for t in fourk hdr; do grep -q 'PARITY frames=' "$out/$t.log"; done

ffmpeg -nostdin -v error -n -f lavfi -i 'testsrc=size=704x424:rate=30:duration=4' \
    -vf 'drawgrid=width=43:height=39:thickness=2:color=gray,crop=640:360:32+10*sin(n*1.6):32+6*cos(n*1.3)' \
    -c:v libx264 -crf 10 -pix_fmt yuv420p "$out/short.mov"
ffmpeg -nostdin -v error -n -stream_loop 149 -i "$out/short.mov" -c copy "$out/ten-min.mov"
run_check long "$out/ten-min.mov" "$out/long.mp4" --stabilization --perspective
python3 - "$out" "$sdr" "$legacy" <<'PY'
import array, json, subprocess, sys
from pathlib import Path
out = Path(sys.argv[1])
assert json.loads(Path(sys.argv[3]).read_bytes()) == json.loads((out/'resaved.room').read_bytes()), 'Legacy JSON changed'
def decoded_frames(f):
    proc = subprocess.run(['ffmpeg','-nostdin','-v','error','-xerror','-i',f,'-map','0:v:0',
                           '-fps_mode','passthrough','-progress','pipe:1','-f','null','-'],
                          stdout=subprocess.PIPE, text=True, check=True)
    return int([line for line in proc.stdout.splitlines() if line.startswith('frame=')][-1].split('=')[1])
def probe(f):
    value = subprocess.check_output(['ffprobe', '-v', 'error', '-select_streams', 'v:0',
                                     '-show_streams', '-of', 'json', f])
    return json.loads(value)['streams'][0]
def patches(f):
    values = []
    for x in (1024, 2816):
        data = subprocess.check_output(['ffmpeg', '-v', 'error', '-ss', '1', '-i', f, '-frames:v', '1',
                     '-vf', f'crop=64:64:{x}:600,extractplanes=y', '-pix_fmt', 'gray10le', '-f', 'rawvideo', '-'])
        pixels = array.array('H', data)
        assert len(pixels) == 4096
        values.append((sum(pixels)/len(pixels)-64)/876)
    return values
hdr = probe(out/'hdr.mp4')
assert (hdr['codec_name'], hdr['pix_fmt'], hdr['color_transfer'], hdr['color_primaries'], hdr['color_space']) == (
    'hevc', 'yuv420p10le', 'arib-std-b67', 'bt2020', 'bt2020nc')
assert (hdr['width'],hdr['height'],int(hdr['nb_frames'])) == (3840,2160,90)
for f in ('chart.mov','hdr.mp4'):
    a,b = patches(out/f)
    print(f, 'HLG', a, b)
    assert abs(a-.75)<.04 and abs(b-.95)<.04
clip = probe(out/'fourk.mp4')
assert (clip['width'],clip['height']) == (3840,2160)
assert abs(float(clip['duration'])-float(probe(sys.argv[2])['duration'])) < .05
long = probe(out/'long.mp4')
assert int(long['nb_frames']) == 18000 and abs(float(long['duration'])-600)<.001
assert decoded_frames(out/'long.mp4') == 18000
assert decoded_frames(out/'hdr.mp4') == 90
assert decoded_frames(sys.argv[2]) == decoded_frames(out/'fourk.mp4'), 'Use a clean constant-rate source clip'
print('STABILIZATION RELEASE CHECKS PASSED')
PY
