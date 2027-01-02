"""Search sdr_capture.py recordings for LTE (4G, FDD) cells. Needs numpy only.
Usage: python find_cells.py captures   (prints a summary, writes captures/result.json)"""
import json, os, sys, time
import numpy as np
FS, N, M = 16e6, 16384, 2048          # M bins of FS/N = 2 MS/s around a candidate centre
BIN, FM = FS / N, FS / N * M
SYM = round(FM / 15e3)
IDX = np.r_[-31:0, 1:32]
def pss_f(u):
    n = np.arange(62); return np.exp(-1j*np.pi*{0:25,1:29,2:34}[u]*np.where(n < 31, n*(n+1), (n+1)*(n+2))/63)
T = np.arange(SYM) / FM
E = np.exp(2j*np.pi*15e3*np.outer(IDX, T))
REF = np.array([pss_f(u) @ E for u in range(3)]); REF /= np.sqrt((abs(REF)**2).sum(1, keepdims=True))
REFF = np.conj(np.fft.fft(REF, M, axis=1))
K = np.fft.fftfreq(M, 1/M); PASS = abs(K) * BIN < 0.50e6
def mseq(t):
    s = [0,0,0,0,1]
    for i in range(26): s.append(sum(s[i+k] for k in t) % 2)
    return 1 - 2*np.array(s)
S, C, Z = mseq((0,2)), mseq((0,3)), mseq((0,1,2,4))
def sss_all():
    out = np.zeros((168, 2, 3, 62))
    for g in range(168):
        q = g//30; q = (g + q*(q+1)//2)//30; m = g + q*(q+1)//2; m0 = m % 31; m1 = (m0 + m//31 + 1) % 31
        n = np.arange(31); s0, s1 = S[(n+m0)%31], S[(n+m1)%31]; z0, z1 = Z[(n+m0%8)%31], Z[(n+m1%8)%31]
        for u in range(3):
            c0, c1 = C[(n+u)%31], C[(n+u+3)%31]
            out[g,0,u,0::2], out[g,0,u,1::2] = s0*c0, s1*c1*z0
            out[g,1,u,0::2], out[g,1,u,1::2] = s1*c0, s0*c1*z1
    return out
SSS = sss_all()
def unpack(raw):
    b = np.frombuffer(raw, np.uint8).reshape(-1, 5).astype(np.int32)
    i = b[:,0] | (b[:,1]&3) << 8; q = b[:,1]>>2 | (b[:,2]&15) << 6
    i2 = b[:,2]>>4 | (b[:,3]&63) << 4; q2 = b[:,3]>>6 | b[:,4] << 2
    s = lambda v: ((v ^ 512) - 512)
    return np.stack([s(i) - 1j*s(q), s(i2) - 1j*s(q2)], 1).ravel()     # the board sends I, -Q
def search(x, reach=6.9e6, step=8, pmin=0.16, smin=0.2):
    X = np.fft.fft(x - x.mean(), N); best = []
    shifts = np.arange(-int(reach/BIN), int(reach/BIN)+1, step); k = K.astype(int)
    lo, hi = int(144/30.72e6*FM + 2048/30.72e6*FM)+1, int(len(x)*FM/FS) - SYM - 1
    for part in np.array_split(shifts, max(1, len(shifts)//128)):
        B = X[(part[:,None] + k) % N] * PASS
        y = np.fft.ifft(B, axis=1); e = np.cumsum(np.pad(abs(y)**2, ((0,0),(1,0))), 1); e = e[:, lo+SYM:hi+SYM] - e[:, lo:hi]
        for u in range(3):
            c = abs(np.fft.ifft(B*REFF[u], axis=1)[:, lo:hi])**2 / (e + 1e-12)
            at = c.argmax(1); v = c[np.arange(len(part)), at]
            best += [(float(v[j]), int(part[j]), u, int(at[j])+lo) for j in np.nonzero(v > pmin)[0]]
    hits = []
    for v, s, u, at in sorted(best, reverse=True):
        if any(abs(s-h[1])*BIN < 1.2e4 and u == h[2] and abs(at-h[3]) < 8 for h in hits): continue
        hits.append((v, s, u, at))
    out = []
    for v, s, u, at in hits[:40]:
        y = np.fft.ifft(X[(s + k) % N] * (abs(K)*BIN < 0.6e6))
        a = y[at:at+SYM] * np.conj(REF[u]); h = SYM//2
        df = np.angle(a[h:2*h].sum() * np.conj(a[:h].sum())) / (2*np.pi) * FM/h
        y = y * np.exp(-2j*np.pi*df*np.arange(M)/FM)
        F = lambda t0: (y[int(t0):int(t0)+SYM] * np.exp(0j)) @ np.exp(-2j*np.pi*15e3*np.outer(IDX, T + (int(t0)-t0)/FM)).T
        H = F(at) * np.conj(pss_f(u)); H = np.convolve(np.pad(H, 2, 'edge'), np.ones(5)/5, 'valid')
        r = F(at - 2192/30.72e6*FM) * np.conj(H)
        m = (SSS[:,:,u] @ r); score = abs(m)**2 / (62*(abs(r)**2).sum())
        g, half = np.unravel_index(score.argmax(), score.shape)
        if score[g, half] > smin:
            out.append(dict(pci=int(3*g+u), khz=(s*BIN+df)/1e3, pss=round(v,3), sss=round(float(score[g,half]),3), half=int(half), us=round(at/FM*1e6,1), db=round(float(10*np.log10(np.mean(abs(y[at:at+SYM])**2)+1e-9)),1)))
    keep = []                              # a strong cell also shows faintly at wrong offsets: keep its best reading
    for h in sorted(out, key=lambda h: -h['sss']):
        if not any(abs(h['khz']-g['khz']) < 900 and h['pci'] % 3 == g['pci'] % 3 and abs(h['us']-g['us']) < 60 for g in keep): keep.append(h)
    return keep
def main(d):
    j = json.load(open(os.path.join(d, 'index.json'))); t0 = time.time(); files = {}; sv = {}; cells = {}
    for f in ('survey', 'cells'): files[f] = np.memmap(os.path.join(d, f+'.bin'), np.uint8, 'r')
    edge = slice(None); tried = 0
    for c in j['captures']:
        x = unpack(files[c['file']][c['at']:c['at']+j['bytes']].tobytes())
        if c['file'] == 'survey':
            X = np.fft.fft(x - x.mean(), N); f = abs(np.fft.fftfreq(N, 1/FS)); p = (abs(X[(f > 2e5) & (f < 5e6)])**2).sum()/N**2
            clip = float(np.mean((abs(x.real) > 505) | (abs(x.imag) > 505))); sv.setdefault(c['mhz'], []).append((10*np.log10(p+1e-9), clip)); continue
        tried += 1
        for h in search(x):
            mhz = c['mhz'] + h['khz']/1e3; cells.setdefault((h['pci'], round(mhz, 1)), []).append({**h, 'mhz': mhz, 'tuned': c['mhz']})
        if tried % 80 == 0: print(tried, 'cell snapshots searched', round(time.time()-t0), 's', flush=True)
    print('Survey: MHz, median level dB, max level dB, clipped share')
    for m in sorted(sv): print(m, round(float(np.median([a for a,_ in sv[m]])),1), round(max(a for a,_ in sv[m]),1), round(max(b for _,b in sv[m]),3))
    rows = []
    for (pci, mhz), h in cells.items():
        rows.append(dict(pci=pci, mhz=mhz, hits=len(h), tuned=sorted({a['tuned'] for a in h}), best_pss=max(a['pss'] for a in h), best_sss=max(a['sss'] for a in h), off_khz=round(float(np.median([(a['mhz']-mhz)*1e3 for a in h])),1), db=round(float(np.median([a['db'] for a in h])),1)))
    rows.sort(key=lambda r: (-r['hits'], -r['best_sss']))
    print('Cells: same ID on the same frequency in 2 or more snapshots, of', tried)
    for r in rows:
        if r['hits'] > 1: print(r)
    print('Seen once only:', sum(r['hits'] == 1 for r in rows)); print('errors', len(j['errors']), 'info', j['info'])
    json.dump(dict(cells=rows, survey={str(m): sv[m] for m in sv}), open(os.path.join(d, 'result.json'), 'w'))
if __name__ == '__main__': main(sys.argv[1])
