import sys, numpy as np
fs=20e6; N=1024
def psd(path, bank=8192):
    x=np.fromfile(path,dtype=np.int16).astype(np.float32)
    z=(x[0::2]+1j*x[1::2]); n=len(z)//N*N; z=z[:n].reshape(-1,N)
    p=np.mean(np.abs(np.fft.fftshift(np.fft.fft(z*np.hanning(N),axis=1),axes=1))**2,axis=0)
    return np.fft.fftshift(np.fft.fftfreq(N,1/fs)), 10*np.log10(p+1e-9), z
if __name__=="__main__":
  for path in sys.argv[1:]:
      f,p,z=psd(path); ref=np.median(p[np.abs(f)<3e6])
      bands=[(-10,-9),(-9,-8),(-8,-6),(-6,-3),(-3,3),(3,6),(6,8),(8,9),(9,10)]
      s=" ".join(f"{a:+}..{b:+}:{np.mean(p[(f>=a*1e6)&(f<b*1e6)])-ref:+5.1f}" for a,b in bands)
      rms=np.sqrt(np.mean(np.abs(z)**2))
      print(f"{path.split('/')[-1]:22s} centre(|f|<3MHz)={ref:6.1f} dB  rms={rms:6.1f}  rel: {s}")
