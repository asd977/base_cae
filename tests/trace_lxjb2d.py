import numpy as np

# In BL2:
# Element 1 nodes: (0,0), (1,0), (1,1), (0,1)
# Centroid: (0.5, 0.5)
# ICUT.DAT lines:
# 1: 0 0.1 1 0.5 1
# 2: 0 0.3 1 0.4 2
# 3: 0 0.5 1 0.3 3

def tran2d(xa, ya, xb, yb):
    dab = np.hypot(xb - xa, yb - ya)
    # Cosine and sine of angle from A to B
    c = (xb - xa) / dab
    s = (yb - ya) / dab
    # Transformation matrix Q
    q = np.array([[-s, c], [c, s]])
    return q

def zzh(p, q):
    return q @ p

def lxjb2d(xa, ya, xb, yb, xc, yc, tol=0.01):
    q = tran2d(xa, ya, xb, yb)
    pa = np.array([xa, ya])
    pb = np.array([xb, yb])
    pc = np.array([xc, yc])
    ppa = zzh(pa, q)
    ppb = zzh(pb, q)
    ppc = zzh(pc, q)
    xcp = ppc[0]
    xap = ppa[0]
    print(f"Line ({xa},{ya})-({xb},{yb}): XAP={xap:.4f}, XCP={xcp:.4f}, diff={xcp - xap:.4f}")
    if abs(xcp - xap) < tol:
        return 0
    elif xcp > xap:
        return 1
    else:
        return -1

cuts = [
    (0, 0.1, 1, 0.5),
    (0, 0.3, 1, 0.4),
    (0, 0.5, 1, 0.3)
]
xc, yc = 0.5, 0.5
for i, (xa, ya, xb, yb) in enumerate(cuts):
    lx = lxjb2d(xa, ya, xb, yb, xc, yc)
    print(f"Cut {i+1}: LX = {lx}")
