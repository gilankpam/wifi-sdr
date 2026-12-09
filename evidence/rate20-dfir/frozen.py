import sys, numpy as np
N=8192
for path in sys.argv[1:]:
    x=np.fromfile(path,dtype=np.int16).reshape(-1,2); n=len(x)//N*N; x=x[:n]
    rms=np.sqrt((x.astype(np.float32)**2).sum(1).reshape(-1,N).mean(1)); on=rms>np.percentile(rms,10)*3  # signal: 3x the quiet banks
    same=np.all(x[1:]==x[:-1],axis=1)
    # run lengths of identical consecutive samples, not crossing banks
    same=same.reshape(-1)[: n-1]; idx=np.arange(n-1); same&=((idx+1)%N)!=0
    d=np.diff(np.r_[0,same.astype(np.int8),0]); st=np.where(d==1)[0]; en=np.where(d==-1)[0]; L=en-st+1
    bank=st//N; onb=on[bank]
    secs=n/20e6*1.0
    for name,m in (("on",onb),("off",~onb)):
        nb=(on if name=="on" else ~on).sum()
        LL=L[m]; print(f"{path.split('/')[-1]:20s} {name:3s} banks {nb:5d}: runs>=16 {np.sum(LL>=16):6d}  >=64 {np.sum(LL>=64):6d}  >=100 {np.sum(LL>=100):6d}  max {LL.max() if len(LL) else 0}  per-bank(>=64) {np.sum(LL>=64)/max(nb,1):.3f}  rms {np.median(rms[on if name=='on' else ~on]):.0f}")
