import sys, difflib, re
def load(p):
    out=[]
    for l in open(p):
        k,d,rq,a,i,n,v,rc=l.split()
        out.append((k,d,a[2:],n[2:], v[2:] if d=='W' else ''))
    return out
A,B=load(sys.argv[1]),load(sys.argv[2])
sm=difflib.SequenceMatcher(None,A,B,autojunk=False)
for tag,i1,i2,j1,j2 in sm.get_opcodes():
    if tag=='equal': continue
    print(f"--- {tag} base[{i1}:{i2}] pr40[{j1}:{j2}]")
    for x in A[i1:i2][:40]: print("  -", *x)
    for x in B[j1:j2][:40]: print("  +", *x)
