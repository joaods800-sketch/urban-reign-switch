#!/usr/bin/env python3
"""Gate rt46b refresh integral separado da classificacao HUD/cena.
Base rt46 92e4b65. Cena nao passa pelo gate antigo fresh_px<=1/8
nem <=32 rects; cap128/orcamento frame, adiado retido.
Janela >=900: barrier>0 snapd=0; LOGFULL presents>=900 exige
rt46scene_win>0 E hudrefresh_win>0 na MESMA janela (cena contada
so apos fence), mat fail=0, view held>0, sem morte, labels rt46b
rejeitando rt46."""
import re,sys
def main():
 if len(sys.argv)<2: print(__doc__); return 2
 t=open(sys.argv[1],errors="replace").read(); fails=[]
 for s in ("GS-PRESENT rt46b","GS-LOGFULL rt46b"):
  if s not in t: fails.append(f"sem {s}")
 if not re.search(r"GS-RT46B barrier_blit_cum=\d+ mode=fragments",t): fails.append("sem GS-RT46B barrier")
 for s in ("GS-PRESENT rt46 ","GS-LOGFULL rt46 ","GS-RT46 "):
  if s in t: fails.append(f"label {s.strip()} presente")
 for d in ("worker_stall_dead","producer_stall_dead","stream_dead","present_exception"):
  if d in t: fails.append(d)
 win=logfull=0; refresh=0; scene=0; scenewin=0; same=0; viewheld=mat=0; defermax=0
 for l in t.splitlines():
  if "GS-PRESENT rt46b" in l:
   m=re.search(r"presents=(\d+) direct_win=(\d+) barrier_blit_count=(\d+)",l)
   if not m: continue
   pres,direct,bc=[int(x) for x in m.groups()]
   if pres<900 or not direct: continue
   win+=1
   if not bc: fails.append(f"janela {pres} barrier=0")
   m=re.search(r"rt46bwin=snapc\d+/snapd(\d+)/newc\d+",l)
   if not m: fails.append(f"janela {pres} sem rt46bwin")
   elif int(m.group(1)): fails.append(f"janela {pres} snapd={m.group(1)} parcial")
  if "GS-LOGFULL rt46b" in l:
   m=re.search(r"presents=\d+/(\d+)",l); pres=int(m.group(1)) if m else 0
   if pres<900: continue
   logfull+=1
   m=re.search(r"huddefer_win(\d+)",l); defer=int(m.group(1)) if m else -1
   defermax=max(defermax,defer)
   m=re.search(r"hudrefresh_win(\d+)",l); rwin=int(m.group(1)) if m else 0
   refresh=max(refresh,rwin)
   m=re.search(r"rt46bview=held(\d+)",l); viewheld=max(viewheld,int(m.group(1)) if m else 0)
   m=re.search(r"rt46scene=(\d+)/(\d+)px",l); scene=max(scene,int(m.group(1)) if m else 0)
   m=re.search(r"rt46scene_win=(\d+)/(\d+)px",l); swin=int(m.group(1)) if m else 0
   scenewin=max(scenewin,swin)
   if swin>0 and rwin>0: same+=1
   m=re.search(r"rt46bmat=(\d+)/fail(\d+)",l)
   if not m: fails.append("sem rt46bmat")
   else:
    mat=max(mat,int(m.group(1)))
    if int(m.group(2)): fails.append(f"mat fail={m.group(2)}")
 if not win: fails.append("sem janela >=900")
 if not logfull: fails.append("sem LOGFULL >=900")
 if not refresh: fails.append("hudrefresh_win=0")
 if not scene: fails.append("rt46scene=0 cena nao refrescou")
 if not scenewin: fails.append("rt46scene_win=0 cena nao refrescou na janela")
 if not same: fails.append("rt46scene_win e hudrefresh_win nunca na mesma janela")
 if not viewheld: fails.append("view held=0")
 if not mat: fails.append("mat=0")
 print(f"janelas={win} logfull={logfull} hudrefresh_max={refresh} huddefer_max={defermax} scene_rects={scene} scene_win_max={scenewin} scene_refresh_same_win={same} mat={mat} view_held={viewheld}")
 for x in fails: print("-",x)
 print("RT46B LOG GATE:","FALHOU" if fails else "OK")
 return 1 if fails else 0
if __name__=="__main__": sys.exit(main())
