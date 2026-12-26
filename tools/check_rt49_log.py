#!/usr/bin/env python3
"""Gate rt49 profundidade Z (base rt48, HUD+blend+ordem).
Toda LOGFULL>=900 com blend refused_win>0: rt49order_win
cross>0 e flush>=cross (flush ordenado completo rodou na
janela antes do replay CPU); refused_win=0 isenta (menu).
Blend igual rt47b: segs>=refused, replay_ok>=refused,
replay_fail=0, drawn_win=0, cumulativo drawn=0.
Janela>=900 barrier>0 snapd=0; mat fail=0, view held>0,
hudrefresh>0, sem morte, labels rt49 rejeitando rt48/rt47b/rt47/rt44.
huddefer contado, nao gate (rt44)."""
import re,sys
def main():
 if len(sys.argv)<2: print(__doc__); return 2
 t=open(sys.argv[1],errors="replace").read(); fails=[]
 for s in ("GS-PRESENT rt49","GS-LOGFULL rt49"):
  if s not in t: fails.append(f"sem {s}")
 if not re.search(r"GS-RT49 barrier_blit_cum=\d+ mode=fragments",t): fails.append("sem GS-RT49 barrier")
 for s in ("GS-PRESENT rt48","GS-LOGFULL rt48","GS-RT48","GS-PRESENT rt47b","GS-LOGFULL rt47b","GS-RT47B","GS-PRESENT rt47 ","GS-LOGFULL rt47 ","GS-RT47 ","GS-PRESENT rt44","GS-LOGFULL rt44"):
  if s in t: fails.append(f"label {s} presente")
 for d in ("worker_stall_dead","producer_stall_dead","stream_dead","present_exception"):
  if d in t: fails.append(d)
 win=logfull=0; refresh=viewheld=mat=0
 refused_win=replay_ok_win=cross_win=flush_win=kept_win=0
 z_fixed_win=z_test_win=z_write_win=0
 blend_windows=0
 for l in t.splitlines():
  if "GS-PRESENT rt49" in l:
   m=re.search(r"presents=(\d+) direct_win=(\d+) barrier_blit_count=(\d+)",l)
   if not m: continue
   pres,direct,bc=[int(x) for x in m.groups()]
   if pres<900 or not direct: continue
   win+=1
   if not bc: fails.append(f"janela {pres} barrier=0")
   m=re.search(r"rt49win=snapc\d+/snapd(\d+)/newc\d+",l)
   if not m: fails.append(f"janela {pres} sem rt49win")
   elif int(m.group(1)): fails.append(f"janela {pres} snapd={m.group(1)} parcial")
  if "GS-LOGFULL rt49" in l:
   m=re.search(r"presents=\d+/(\d+)",l); pres=int(m.group(1)) if m else 0
   if pres<900: continue
   logfull+=1
   m=re.search(r"hudrefresh_win(\d+)",l); refresh=max(refresh,int(m.group(1)) if m else 0)
   m=re.search(r"rt49view=held(\d+)",l); viewheld=max(viewheld,int(m.group(1)) if m else 0)
   m=re.search(r"rt49blend=refused(\d+)/refused_segs(\d+)/drawn(\d+)",l)
   if not m: fails.append(f"logfull {pres} sem rt49blend")
   elif int(m.group(3)): fails.append(f"logfull {pres} blend drawn={m.group(3)} GPU desenhou blend real")
   r=0
   m=re.search(r"rt49blend_win=refused(\d+)/segs(\d+)/replay_ok(\d+)/replay_fail(\d+)/drawn(\d+)",l)
   if not m: fails.append(f"logfull {pres} sem rt49blend_win")
   else:
    r,segs,ok,fail,drawn=[int(x) for x in m.groups()]
    refused_win=max(refused_win,r); replay_ok_win=max(replay_ok_win,ok)
    if r: blend_windows+=1
    if segs<r: fails.append(f"logfull {pres} segs_win={segs}<refused_win={r}")
    if ok<r: fails.append(f"logfull {pres} replay_ok_win={ok}<refused_win={r} recusado sem replay na janela")
    if fail: fails.append(f"logfull {pres} replay_fail_win={fail}")
    if drawn: fails.append(f"logfull {pres} drawn_win={drawn} GPU desenhou blend na janela")
   m=re.search(r"rt49order_win=cross(\d+)/flush(\d+)/kept(\d+)",l)
   if not m: fails.append(f"logfull {pres} sem rt49order_win")
   else:
    cross,flush,kept=[int(x) for x in m.groups()]
    cross_win=max(cross_win,cross); flush_win=max(flush_win,flush); kept_win=max(kept_win,kept)
    if r and not cross: fails.append(f"logfull {pres} refused_win={r} mas order cross_win=0 experimento nao rodou na janela")
    if flush<cross: fails.append(f"logfull {pres} order flush_win={flush}<cross_win={cross} cruzou sem flush ordenado")
    if cross+kept<r: fails.append(f"logfull {pres} cross+kept={cross+kept}<refused_win={r} recusa sem decisao de ordem")
   m=re.search(r"rt49z_win=fixed(\d+)/test(\d+)/write(\d+)",l)
   if not m: fails.append(f"logfull {pres} sem rt49z_win")
   else:
    fx,te,wr=[int(x) for x in m.groups()]
    z_fixed_win=max(z_fixed_win,fx); z_test_win=max(z_test_win,te); z_write_win=max(z_write_win,wr)
   m=re.search(r"rt49mat=(\d+)/fail(\d+)",l)
   if not m: fails.append("sem rt49mat")
   else:
    mat=max(mat,int(m.group(1)))
    if int(m.group(2)): fails.append(f"mat fail={m.group(2)}")
 if not win: fails.append("sem janela >=900")
 if not logfull: fails.append("sem LOGFULL >=900")
 if not blend_windows: fails.append("sem janela >=900 com blend refused>0")
 if not cross_win: fails.append("order cross_win=0 em todas janelas")
 if not z_fixed_win: fails.append("z fixed_win=0 em todas janelas hipotese Z nao exercitada")
 if not refresh: fails.append("hudrefresh_win=0")
 if not viewheld: fails.append("view held=0")
 if not mat: fails.append("mat=0")
 print(f"janelas={win} logfull={logfull} blend_windows={blend_windows} blend_refused_win_max={refused_win} replay_ok_win_max={replay_ok_win} order_cross_win_max={cross_win} order_flush_win_max={flush_win} order_kept_win_max={kept_win} z_fixed_win_max={z_fixed_win} z_test_win_max={z_test_win} z_write_win_max={z_write_win} hudrefresh_max={refresh} mat={mat} view_held={viewheld}")
 for x in fails: print("-",x)
 print("RT49 LOG GATE:","FALHOU" if fails else "OK")
 return 1 if fails else 0
if __name__=="__main__": sys.exit(main())
