#!/usr/bin/env python3
"""Gate rt36: GPU+direct ON, snapshot aceito exibe held.
Prova: labels rt36, janela>=900, direct_win>0 alguma,
rt36view held>0, snaplive<=2, sem morte nomeada.
Tela do Joao decide pisca; correcao nao declarada."""
import re,sys
def f(l): return dict(re.findall(r"([A-Za-z0-9_]+)=([^\s]+)",l))
def n(d,k):
 try: return int(str(d.get(k,0)).split('/')[0])
 except: return 0
def main():
 if len(sys.argv)<2: print(__doc__); return 2
 t=open(sys.argv[1],errors='replace').read(); fails=[]
 for s in ("GS-PRESENT rt36","GS-LOGFULL rt36","GS-WATCHDOG rt32 heartbeat_armed"):
  if s not in t: fails.append(f"sem {s}")
 for d in ("worker_stall_dead","producer_stall_dead","stream_dead","present_exception"):
  if d in t: fails.append(d)
 win=direct=viewheld=snaplive=0
 for l in t.splitlines():
  if "GS-PRESENT rt36" in l:
   d=f(l)
   if n(d,"presents")>=900:
    win+=1; direct=max(direct,n(d,"direct_win"))
  m=re.search(r"rt36view=held(\d+)/live(\d+)",l)
  if m: viewheld=max(viewheld,int(m.group(1)))
  m=re.search(r"rt36snap(?:_win)?=held\d+/live(\d+)",l)
  if m: snaplive=max(snaplive,int(m.group(1)))
 if not win: fails.append("sem janela >=900")
 if not direct: fails.append("direct_win=0 (direct nao voltou)")
 if not viewheld: fails.append("rt36view held=0 (held nao exibido)")
 if snaplive>2: fails.append(f"snaplive={snaplive}>2")
 print(f"janelas={win} direct_win_max={direct} rt36view_held={viewheld} snaplive_max={snaplive}")
 if fails:
  print("RT36 LOG GATE: FALHOU"); [print("-",x) for x in fails]; return 1
 print("RT36 LOG GATE: OK (GPU+direct, snapshot exibe held; tela decide)"); return 0
if __name__=="__main__": sys.exit(main())
