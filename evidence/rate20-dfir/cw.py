import sys, numpy as np
fs=20e6; N=8192  # one bank
for path in sys.argv[1:]:
    x=np.fromfile(path,dtype=np.int16).astype(np.float32); z=x[0::2]+1j*x[1::2]
    z=z[:len(z)//N*N].reshape(-1,N)
    P=np.abs(np.fft.fftshift(np.fft.fft(z*np.hanning(N),axis=1),axes=1))**2
    f=np.fft.fftshift(np.fft.fftfreq(N,1/fs))
    # strongest bin in 4.5..5.5 MHz over the whole run = the tone's image
    win=(abs(f)>4.5e6)&(abs(f)<5.5e6); k=np.where(win)[0][np.argmax(P[:,win].max(axis=0))]
    tone=10*np.log10(P[:,k-2:k+3].sum(axis=1)+1)
    on=tone>np.median(tone)+10 if (tone.max()-np.median(tone))>20 else np.zeros(len(tone),bool)
    floor=10*np.log10(np.median(P[:,(f>-6e6)&(f<-3e6)],axis=1)+1)
    rms=np.sqrt(np.mean(np.abs(z)**2,axis=1))
    print(f"{path.split('/')[-1]:16s} image at {f[k]/1e6:+.4f} MHz; banks on {on.sum()}/{len(on)}; "
          f"image on {np.median(tone[on]) if on.any() else float('nan'):.1f} off {np.median(tone[~on]):.1f} dB; "
          f"image-over-floor(on) {np.median(tone[on]-floor[on]) if on.any() else float('nan'):.1f} dB; rms on {np.median(rms[on]) if on.any() else 0:.0f} off {np.median(rms[~on]):.0f}")
