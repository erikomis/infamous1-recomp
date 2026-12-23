#!/opt/homebrew/bin/python3.14
"""Hot-function order for lld --symbol-ordering-file, from a simpleperf profile.
usage: mkorder.py <vaddr.csv from `simpleperf report --sort vaddr_in_file --csv` of libmain.so> <llvm-nm -n --defined-only libmain.so> <out.txt>
Function-level heat only (cpu-clock samples, no branch records needed)."""
import sys,csv,bisect,collections
vcsv,nmf,out=sys.argv[1:4]
syms=[]
for l in open(nmf):
    p=l.split()
    if len(p)!=3 or p[1] not in 'tTwW': continue
    if p[2].startswith('$'): continue
    syms.append((int(p[0],16),p[2],p[1]))
syms.sort()
addrs=[a for a,_,_ in syms]
heat=collections.Counter(); pages4=collections.Counter(); pages16=collections.Counter()
on=False; tot=0
for x in csv.reader(open(vcsv)):
    if x and x[0]=='Overhead': on=True; continue
    if not on or len(x)<3: continue
    a=int(x[1],16); c=int(x[2])//1000000
    i=bisect.bisect_right(addrs,a)-1
    if i<0: continue
    heat[i]+=c; tot+=c; pages4[a>>12]+=c; pages16[a>>14]+=c
names=collections.Counter(n for _,n,_ in syms)
order=[i for i,_ in heat.most_common()]
def cover(cnt,frac):
    s=0
    for k,(_,v) in enumerate(cnt.most_common()):
        s+=v
        if s>=frac*tot: return k+1
size=lambda i:(addrs[i+1]-addrs[i]) if i+1<len(addrs) else 0
hot_bytes=sum(size(i) for i in order)
print('samples %d in %d functions; hot functions total %.1f MB of text'%(tot,len(order),hot_bytes/1e6))
for f in (0.5,0.9,0.99): print('  %2.0f%% of samples: %d functions, %d 4K pages, %d 16K pages'%(100*f,cover(heat,f),cover(pages4,f),cover(pages16,f)))
span=[addrs[i] for i in order]; print('  hot functions span 0x%x..0x%x (%.0f MB)'%(min(span),max(span),(max(span)-min(span))/1e6))
dup=0
with open(out,'w') as f:
    for i in order:
        n=syms[i][1]
        if names[n]>1: dup+=1; continue   # ambiguous local name: lld would warn / pick all
        f.write(n+'\n')
print('wrote %d symbols to %s (%d ambiguous local names skipped)'%(len(order)-dup,out,dup))
