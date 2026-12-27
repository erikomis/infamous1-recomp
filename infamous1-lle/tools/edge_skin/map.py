#!/usr/bin/env python3
"""map.py <module A .bin> <module B .bin> [min class run] [ranges of A: lo-hi,...]
Word-level comparison of two SPU job modules (loaded at LS 0x4000): exact words, and instruction classes (the opcode
only, operands dropped, so the same routine with other registers or addresses still matches). No bytes are printed,
only addresses and lengths."""
import sys, struct
RRR={8,0xB,0xC,0xD,0xE,0xF}
RI10={0x04,0x05,0x06,0x0c,0x0d,0x0e,0x14,0x15,0x16,0x1c,0x1d,0x24,0x34,0x44,0x45,0x46,0x4c,0x4d,0x4e,0x4f,0x5c,0x5d,0x5e,0x5f,0x74,0x75,0x7c,0x7d,0x7e,0x7f}
RI16={0x040,0x042,0x044,0x046,0x060,0x062,0x064,0x066,0x081,0x082,0x083,0x0c1,0x061,0x067,0x041,0x047,0x065}
def cls(w):
    if w>>28 in RRR: return ('r',w>>28)
    if w>>25 in (0x21,0x08,0x09): return ('7',w>>25)
    if w>>24 in RI10: return ('8',w>>24)
    if w>>23 in RI16: return ('9',w>>23)
    if w>>22 in (0x1d8,0x1d9,0x1da,0x1db): return ('a',w>>22)
    return ('b',w>>21)
def load(p):
    d=open(p,'rb').read(); return list(struct.unpack('>%dI'%(len(d)//4),d[:len(d)//4*4]))
A=load(sys.argv[1]); B=load(sys.argv[2]); base=0x4000
def lcs_runs(a,b,minlen):
    # all maximal common runs >= minlen via k-gram seeds
    k=minlen; idx={}
    for i in range(len(b)-k+1): idx.setdefault(tuple(b[i:i+k]),[]).append(i)
    runs=[]; seen=set()
    for i in range(len(a)-k+1):
        for j in idx.get(tuple(a[i:i+k]),()):
            if (i-1,j-1) in seen: seen.add((i,j)); continue
            seen.add((i,j)); n=k
            while i+n<len(a) and j+n<len(b) and a[i+n]==b[j+n]: n+=1
            runs.append((n,i,j))
    return sorted(runs,reverse=True)
ca=[cls(w) for w in A]; cb=[cls(w) for w in B]
# drop all-zero / data: only report runs with >=6 distinct classes
for label,a,b,k in (("exact words",A,B,16),("opcode classes",ca,cb,int(sys.argv[3]) if len(sys.argv)>3 else 40)):
    r=[x for x in lcs_runs(a,b,k) if len(set(a[x[1]:x[1]+x[0]]))>=6]
    cov=set()
    for n,i,j in r: cov.update(range(i,i+n))
    print(f"{label}: {len(r)} common runs >= {k} insns; covers {len(cov)} of {len(a)} words of A")
    for n,i,j in r[:25]: print(f"   len {n:4d}  A 0x{base+4*i:05X}  B 0x{base+4*j:05X}")
if len(sys.argv)>4:
    # per range of A (lo-hi,...): the longest run of instruction classes it shares with B, and how much of it lies
    # in a class k-gram that B has too (short k-grams are any code's idiom: stqd runs, fma runs)
    def best(lo,hi):
        m=(0,0,0)
        for i in range(lo,hi):
            for j in range(len(cb)):
                if ca[i]==cb[j] and (i==lo or j==0 or ca[i-1]!=cb[j-1]):
                    n=0
                    while i+n<hi and j+n<len(cb) and ca[i+n]==cb[j+n]: n+=1
                    if n>m[0]: m=(n,i,j)
        return m
    for rg in sys.argv[4].split(','):
        lo,hi=[(int(x,16)-base)//4 for x in rg.split('-')]
        n,i,j=best(lo,hi)
        cov=[]
        for k in (8,12,16):
            grams={tuple(cb[x:x+k]) for x in range(len(cb)-k+1)}
            hit=set()
            for x in range(lo,hi-k+1):
                if tuple(ca[x:x+k]) in grams: hit.update(range(x,x+k))
            cov.append("%d-grams %d/%d"%(k,len(hit),hi-lo))
        print(f"   A {rg}: longest common class run {n} insns (A 0x{base+4*i:05X}, B 0x{base+4*j:05X}); in common "+", ".join(cov))
