#!/usr/bin/env python3
"""Gate rt45b chunks HUD <=128 rects/cmd<=192KB (base rt45 c74c463).
Janela >=900: barrier>0 snapd=0; LOGFULL presents>=900:
huddefer_win=0 TODA janela, hudpend>0 => hudrefresh_win>0
na MESMA janela, rt45bchunk_win presente com fence_fail=0,
cmd_bytes_max<=192KB (e >0 se chunk_count>0), mat fail=0,
view held>0, sem morte, labels rt45b rejeitando rt45."""
import re,sys
def main():
 if len(sys.argv)<2: print(__doc__); return 2
 t=open(sys.argv[1],errors="replace").read(); fails=[]
 for s in ("GS-PRESENT rt45b","GS-LOGFULL rt45b"):
  if s not in t: fails.append(f"sem {s}")
 if not re.search(r"GS-RT45B barrier_blit_cum=\d+ mode=fragments",t): fails.append("sem GS-RT45B barrier")
 for s in ("GS-PRESENT rt45 ","GS-LOGFULL rt45 ","GS-RT45 "):
  if s in t: fails.append(f"label {s} presente")
 for d in ("worker_stall_dead","producer_stall_dead","stream_dead","present_exception"):
  if d in t: fails.append(d)
 win=logfull=0; refresh=0; viewheld=mat=0; defermax=0
 chunks=cmdmax=waitmax=0; pendwin=0
 for l in t.splitlines():
  if "GS-PRESENT rt45b" in l:
   m=re.search(r"presents=(\d+) direct_win=(\d+) barrier_blit_count=(\d+)",l)
   if not m: continue
   pres,direct,bc=[int(x) for x in m.groups()]
   if pres<900 or not direct: continue
   win+=1
   if not bc: fails.append(f"janela {pres} barrier=0")
   m=re.search(r"rt45bwin=snapc\d+/snapd(\d+)/newc\d+",l)
   if not m: fails.append(f"janela {pres} sem rt45bwin")
   elif int(m.group(1)): fails.append(f"janela {pres} snapd={m.group(1)} parcial")
  if "GS-LOGFULL rt45b" in l:
   m=re.search(r"presents=\d+/(\d+)",l); pres=int(m.group(1)) if m else 0
   if pres<900: continue
   logfull+=1
   m=re.search(r"huddefer_win(\d+)",l); defer=int(m.group(1)) if m else -1
   defermax=max(defermax,defer)
   if defer: fails.append(f"logfull {pres} huddefer_win={defer} refresh nao inteiro")
   m=re.search(r"hudrefresh_win(\d+)",l); refresh_win=int(m.group(1)) if m else 0
   refresh=max(refresh,refresh_win)
   m=re.search(r"hudpend(\d+)",l); pend=int(m.group(1)) if m else 0
   if pend:
    pendwin+=1
    if not refresh_win: fails.append(f"logfull {pres} hudpend={pend} hudrefresh_win=0")
   m=re.search(r"rt45bchunk_win=chunk_count(\d+)/cmd_bytes_max(\d+)/wait_us_max(\d+)/fence_fail(\d+)",l)
   if not m: fails.append(f"logfull {pres} sem rt45bchunk_win")
   else:
    cc,cb,wm,ff=[int(x) for x in m.groups()]
    chunks=max(chunks,cc); cmdmax=max(cmdmax,cb); waitmax=max(waitmax,wm)
    if ff: fails.append(f"logfull {pres} fence_fail={ff}")
    if cb>192*1024: fails.append(f"logfull {pres} cmd_bytes_max={cb}>192KB")
    if cc and not cb: fails.append(f"logfull {pres} chunk_count={cc} cmd_bytes_max=0")
   m=re.search(r"rt45bview=held(\d+)",l); viewheld=max(viewheld,int(m.group(1)) if m else 0)
   m=re.search(r"rt45bmat=(\d+)/fail(\d+)",l)
   if not m: fails.append("sem rt45bmat")
   else:
    mat=max(mat,int(m.group(1)))
    if int(m.group(2)): fails.append(f"mat fail={m.group(2)}")
 if not win: fails.append("sem janela >=900")
 if not logfull: fails.append("sem LOGFULL >=900")
 if not refresh: fails.append("hudrefresh_win=0")
 if not viewheld: fails.append("view held=0")
 if not mat: fails.append("mat=0")
 print(f"janelas={win} logfull={logfull} hudrefresh_max={refresh} huddefer_max={defermax} hudpend_win={pendwin} chunk_max={chunks} cmd_bytes_max={cmdmax} wait_us_max={waitmax} mat={mat} view_held={viewheld}")
 for x in fails: print("-",x)
 print("RT45B LOG GATE:","FALHOU" if fails else "OK")
 return 1 if fails else 0
if __name__=="__main__": sys.exit(main())
