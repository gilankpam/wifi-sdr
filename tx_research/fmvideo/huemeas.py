import sys, glob, numpy as np
from PIL import Image
pre = sys.argv[1]
files = sorted(glob.glob(pre + '-*.ppm'))[1:]
bars = np.array([[1,1,1],[1,1,0],[0,1,1],[0,1,0],[1,0,1],[1,0,0],[0,0,1]], float) * .75
def uv(rgb):
    y = rgb @ np.array([.299,.587,.114]); return np.stack([.492*(rgb[...,2]-y), .877*(rgb[...,0]-y)], -1), y
eu, ey = uv(bars)
t0 = float(sys.argv[2]) if len(sys.argv) > 2 else 11.4 + 0.339
res = []; noise = []
for f in files:
    im = np.asarray(Image.open(f).convert('RGB'), float) / 255
    H, W = im.shape[:2]
    rows = slice(int(H * .08), int(H * .42))
    out = []
    for i in range(7):
        ta, tb = t0 + (i + .25) * 47.2 / 7, t0 + (i + .75) * 47.2 / 7
        xa, xb = int((ta - 9.4) / 52.6 * W), int((tb - 9.4) / 52.6 * W)
        out.append(im[rows, xa:xb].reshape(-1, 3).mean(0))
        if i == 0: noise.append((im[rows, xa:xb] @ np.array([.299,.587,.114])).std())
    res.append(out)
m = np.mean(res, 0)
du, dy = uv(m)
ang = np.degrees(np.arctan2(du[:,1], du[:,0]) - np.arctan2(eu[:,1], eu[:,0]))
ang = (ang + 180) % 360 - 180
mag = np.linalg.norm(du, axis=1) / np.maximum(np.linalg.norm(eu, axis=1), 1e-9)
names = ['white','yellow','cyan','green','magenta','red','blue']
for i in range(7):
    print(f'{names[i]:8s} rgb {np.round(m[i],2)}  Y {dy[i]:.2f} (exp {ey[i]:.2f})' + ('' if i == 0 else f'  hue err {ang[i]:+6.1f} deg  sat x{mag[i]:.2f}'))
w = np.linalg.norm(eu[1:], axis=1)
print(f'white-bar luma noise (std, 0..1): {np.mean(noise):.4f}')
print(f'MEAN hue err {np.degrees(np.angle(np.sum(w*np.exp(1j*np.radians(ang[1:]))))):+.1f} deg, sat x{np.mean(mag[1:]):.2f}, frames {len(files)}')
