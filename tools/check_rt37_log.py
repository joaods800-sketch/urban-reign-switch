#!/usr/bin/env python3
"""Gate rt37: GPU+direct ON, materialize antes do direct
nao-Held (desenho/materialize sob suspeita; rt36 held-view
pisca voltou, rt35 direct off melhorou menor).
Prova: labels rt37, janela>=900, direct_win>0 alguma,
rt37mat>0 fail=0, rt37view held>0, snaplive<=2, sem morte.
Tela do Joao decide pisca; correcao nao declarada."""
import re,sys
def f(l): return dict(re.findall(r"([A-Za-z0-9_]+)=([^\s]+)",l))
def n(d,k):
 try: return int(str(d.get(k,0)).split('/')[0])
 except: return 0
def main():
 if len(sys.argv)<2: print(__doc__); return 2
 t=open(sys.argv[1],errors='replace').read(); fails=[]
 for s in ("GS-PRESENT rt37","GS-LOGFULL rt37","GS-WATCHDOG rt32 heartbeat_armed"):
  if s not in t: fails.append(f"sem {s}")
 for d in ("worker_stall_dead","producer_stall_dead","stream_dead","present_exception"):
  if d in t: fails.append(d)
 win=direct=viewheld=snaplive=mat=matfail=0
 for l in t.splitlines():
  if "GS-PRESENT rt37" in l:
   d=f(l)
   if n(d,"presents")>=900:
    win+=1; direct=max(direct,n(d,"direct_win"))
  m=re.search(r"rt37view=held(\d+)/live(\d+)",l)
  if m: viewheld=max(viewheld,int(m.group(1)))
  m=re.search(r"rt37snap(?:_win)?=held\d+/live(\d+)",l)
  if m: snaplive=max(snaplive,int(m.group(1)))
  m=re.search(r"rt37mat=(\d+)/fail(\d+)",l)
  if m: mat=max(mat,int(m.group(1))); matfail=max(matfail,int(m.group(2)))
 if not win: fails.append("sem janela >=900")
 if not direct: fails.append("direct_win=0 (direct nao voltou)")
 if not mat: fails.append("rt37mat=0 (materialize nao provado)")
 if matfail: fails.append(f"rt37mat fail={matfail}")
 if not viewheld: fails.append("rt37view held=0 (held nao exibido)")
 if snaplive>2: fails.append(f"snaplive={snaplive}>2")
 print(f"janelas={win} direct_win_max={direct} rt37mat={mat}/fail{matfail} rt37view_held={viewheld} snaplive_max={snaplive}")
 if fails:
  print("RT37 LOG GATE: FALHOU"); [print("-",x) for x in fails]; return 1
 print("RT37 LOG GATE: OK (GPU+direct, materialize antes do direct; tela decide)"); return 0
if __name__=="__main__": sys.exit(main())
