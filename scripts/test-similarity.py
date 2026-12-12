"""Usage: python3 scripts/test-similarity.py /path/to/GhostCut output-folder [--perspective]
Requires numpy and ffmpeg. Synthetic chart with independent roll, zoom and XY jitter.
"""
import subprocess
import sys
from pathlib import Path
import numpy as np

binary, folder = sys.argv[1:3]
perspective = "--perspective" in sys.argv[3:]
root = Path(folder).resolve()
root.mkdir(exist_ok=True, parents=True)
source = root / "similarity.mov"
result = root / "result.mp4"
width, height = 960, 540
n = 120
y, x = np.mgrid[:height, :width].astype('float32')
texture = np.random.default_rng(331).integers(32, 185, (128, 192), dtype=np.uint8)
cmd = ['ffmpeg','-v','error','-n','-f','rawvideo','-pix_fmt','gray','-s','960x540',
       '-framerate','30','-i','-','-c:v','libx264','-crf','10','-pix_fmt','yuv420p',str(source)]
with subprocess.Popen(cmd, stdin=subprocess.PIPE) as encoder:
    for i in range(n):
        theta = 0.022 * np.sin(i * 0.79)
        zoom = 1 + 0.018 * np.cos(i * 0.83)
        dx = x - width/2 - 6 * np.sin(i * 1.18)
        dy = y - height/2 - 4 * np.cos(i * 0.94)
        u = (np.cos(theta)*dx + np.sin(theta)*dy) / zoom
        v = (np.cos(theta)*dy - np.sin(theta)*dx) / zoom
        if perspective:
            denominator = 1 + 0.055*np.sin(i*0.71)*u/width + 0.045*np.cos(i*0.68)*v/height
            u, v = u/denominator, v/denominator
        frame = texture[(v/9 + 64).astype(int), (u/9 + 96).astype(int)]
        row = np.abs(v)-135 if perspective else v
        frame[(np.abs(u)-255)**2 + row**2 < 15**2] = 255
        encoder.stdin.write(frame.tobytes())
assert encoder.returncode == 0
subprocess.run([binary,'--selftest',str(source),str(result),'--stabilization',*sys.argv[3:]], check=True)

def measure(file):
    data = subprocess.check_output(['ffmpeg','-v','error','-i',str(file),'-pix_fmt','gray','-f','rawvideo','-'])
    frames = np.frombuffer(data,np.uint8).reshape(n,height,width)
    if perspective:
        deviations = []
        for a in [slice(0,height//2),slice(height//2,height)]:
            for b in [slice(0,width//2),slice(width//2,width)]:
                masks = frames[:,a,b] > 218
                assert (masks.sum(axis=(1,2)) > 350).all()
                coords = np.array([(x[a,b][m].mean(),y[a,b][m].mean()) for m in masks])
                deviations.append(np.linalg.norm(coords.std(axis=0)))
        print(file.name, 'four marker RMS displacement (px)',deviations)
        return np.array(deviations)
    centers = []
    for region in (slice(0,width//2),slice(width//2,width)):
        a = frames[:,:,region] > 218
        assert (a.sum(axis=(1,2)) > 400).all()
        centers.append(np.array([(x[:,region][m].mean(), y[:,region][m].mean()) for m in a]))
    left, right = centers
    cx, cy = ((left+right)*0.5).T
    vx, vy = (right-left).T
    dist = np.hypot(vx,vy)
    stats = np.array([np.hypot(cx.std(),cy.std()), np.degrees(np.arctan2(vy,vx)).std(),
                      100 * dist.std() / dist.mean()])
    print(file.name, 'RMS displacement (px), roll (degrees), scale (%)', stats)
    return stats

before, after = measure(source), measure(result)
print('Reduction (%)', (1-after/before)*100)
assert (after < 0.35*before).all()
