#!/usr/bin/env python3
"""Gate rt55 resíduo combinado (base rt54, id=rt55-tudo-combinada).
Toda LOGFULL>=900 com blend refused_win>0: rt55order_win
cross>0 e flush>=cross (flush ordenado completo rodou na
janela antes do replay CPU); refused_win=0 isenta (menu).
Blend igual rt47b: segs>=refused, replay_ok>=refused,
replay_fail=0, drawn_win=0, cumulativo drawn=0.
Janela>=900 barrier>0 snapd=0; mat fail=0, view held>0,
hudrefresh>0, sem morte, labels rt55 rejeitando rt53/rt51/rt50/rt49/rt48/rt47b/rt47/rt44.
huddefer contado, nao gate (rt44). rt55bias_win: gequal>0 e
bias>=gequal em toda LOGFULL>=900 com blend (mecanismo rodou);
z fixed contado, nao gate (0 provado no log rt49)."""
import re,sys
def main():
 if len(sys.argv)<2: print(__doc__); return 2
 t=open(sys.argv[1],errors="replace").read(); fails=[]
 for s in ("GS-PRESENT rt55 id=rt55-tudo-combinada","GS-LOGFULL rt55 id=rt55-tudo-combinada"):
  if s not in t: fails.append(f"sem {s}")
 if not re.search(r"GS-RT55 id=rt55-tudo-combinada barrier_blit_cum=\d+ mode=fragments",t): fails.append("sem GS-RT55 barrier")
 for s in ("GS-PRESENT rt51","GS-LOGFULL rt51","GS-RT51","GS-PRESENT rt50","GS-LOGFULL rt50","GS-RT50","GS-PRESENT rt49","GS-LOGFULL rt49","GS-RT49","GS-PRESENT rt48","GS-LOGFULL rt48","GS-RT48","GS-PRESENT rt47b","GS-LOGFULL rt47b","GS-RT47B","GS-PRESENT rt47 ","GS-LOGFULL rt47 ","GS-RT47 ","GS-PRESENT rt44","GS-LOGFULL rt44"):
  if s in t: fails.append(f"label {s} presente")
 for s in ("GS-PRESENT rt54","GS-LOGFULL rt54","GS-RT54","GS-PRESENT rt53","GS-LOGFULL rt53","GS-RT53","GS-PRESENT rt52","GS-LOGFULL rt52","GS-RT52"):
  if s in t: fails.append(f"label {s} presente")
 for d in ("worker_stall_dead","producer_stall_dead","stream_dead","present_exception"):
  if d in t: fails.append(d)
 win=logfull=0; refresh=viewheld=mat=0
 refused_win=replay_ok_win=cross_win=flush_win=kept_win=0
 z_fixed_win=z_test_win=z_write_win=0
 gequal_win=bias_win=0
 all_fill=all_atlas=all_seed=all_interp=0
 blend_windows=0
 rt55_xform=rt55_gap=0
 pacing=[]
 for l in t.splitlines():
  if "GS-PRESENT rt55" in l:
   m=re.search(r"presents=(\d+) direct_win=(\d+) barrier_blit_count=(\d+)",l)
   if not m: continue
   pres,direct,bc=[int(x) for x in m.groups()]
   mp=re.search(r"pacing_ms avg=(\d+)",l)
   if mp and pres>=900: pacing.append(int(mp.group(1)))
   if pres<900 or not direct: continue
   win+=1
   if not bc: fails.append(f"janela {pres} barrier=0")
   m=re.search(r"rt55win=snapc\d+/snapd(\d+)/newc\d+",l)
   if not m: fails.append(f"janela {pres} sem rt55win")
   elif int(m.group(1)): fails.append(f"janela {pres} snapd={m.group(1)} parcial")
  if "GS-LOGFULL rt55" in l:
   m=re.search(r"presents=\d+/(\d+)",l); pres=int(m.group(1)) if m else 0
   if pres<900: continue
   logfull+=1
   m=re.search(r"hudrefresh_win(\d+)",l); refresh=max(refresh,int(m.group(1)) if m else 0)
   m=re.search(r"rt55view=held(\d+)",l); viewheld=max(viewheld,int(m.group(1)) if m else 0)
   m=re.search(r"rt55blend=refused(\d+)/refused_segs(\d+)/drawn(\d+)",l)
   if not m: fails.append(f"logfull {pres} sem rt55blend")
   elif int(m.group(3)): fails.append(f"logfull {pres} blend drawn={m.group(3)} GPU desenhou blend real")
   r=0
   m=re.search(r"rt55blend_win=refused(\d+)/segs(\d+)/replay_ok(\d+)/replay_fail(\d+)/drawn(\d+)",l)
   if not m: fails.append(f"logfull {pres} sem rt55blend_win")
   else:
    r,segs,ok,fail,drawn=[int(x) for x in m.groups()]
    refused_win=max(refused_win,r); replay_ok_win=max(replay_ok_win,ok)
    if r: blend_windows+=1
    if segs<r: fails.append(f"logfull {pres} segs_win={segs}<refused_win={r}")
    if ok<r: fails.append(f"logfull {pres} replay_ok_win={ok}<refused_win={r} recusado sem replay na janela")
    if fail: fails.append(f"logfull {pres} replay_fail_win={fail}")
    if drawn: fails.append(f"logfull {pres} drawn_win={drawn} GPU desenhou blend na janela")
   m=re.search(r"rt55order_win=cross(\d+)/flush(\d+)/kept(\d+)",l)
   if not m: fails.append(f"logfull {pres} sem rt55order_win")
   else:
    cross,flush,kept=[int(x) for x in m.groups()]
    cross_win=max(cross_win,cross); flush_win=max(flush_win,flush); kept_win=max(kept_win,kept)
    if flush<cross: fails.append(f"logfull {pres} order flush_win={flush}<cross_win={cross} cruzou sem flush ordenado")
    if cross+kept<r: fails.append(f"logfull {pres} cross+kept={cross+kept}<refused_win={r} recusa sem decisao de ordem")
   m=re.search(r"rt55z_win=fixed(\d+)/test(\d+)/write(\d+)",l)
   if not m: fails.append(f"logfull {pres} sem rt55z_win")
   else:
    fx,te,wr=[int(x) for x in m.groups()]
    z_fixed_win=max(z_fixed_win,fx); z_test_win=max(z_test_win,te); z_write_win=max(z_write_win,wr)
   m=re.search(r"rt55bias_win=gequal(\d+)/bias(\d+)",l)
   if not m: fails.append(f"logfull {pres} sem rt55bias_win")
   else:
    ge,bi=[int(x) for x in m.groups()]
    gequal_win=max(gequal_win,ge); bias_win=max(bias_win,bi)
    if r and not ge: fails.append(f"logfull {pres} refused_win={r} mas bias gequal_win=0 experimento nao rodou na janela")
    if bi<ge: fails.append(f"logfull {pres} bias_win={bi}<gequal_win={ge} seg GEQUAL sem bias")
   m=re.search(r"rt53all_win=fill(\d+)/atest(\d+)/(\d+)/atlas(\d+)/seed(\d+)/refresh(\d+)/(\d+)/interp(\d+)/order(\d+)/(\d+)/(\d+)",l)
   if not m: fails.append(f"logfull {pres} sem rt53all_win")
   else:
    fill,aseen,aref,atlas,seed,rmerged,rdef,interp,ocross,oflush,okept=[int(x) for x in m.groups()]
    all_fill=max(all_fill,fill); all_atlas=max(all_atlas,atlas); all_seed=max(all_seed,seed); all_interp=max(all_interp,interp)
    if aref!=aseen: fails.append(f"logfull {pres} atest refused={aref}!=seen={aseen}")
    if oflush<ocross: fails.append(f"logfull {pres} rt53 order flush={oflush}<cross={ocross}")
    if r and not fill: fails.append(f"logfull {pres} fill=0 causa2 nao rodou")
    if r and not atlas: fails.append(f"logfull {pres} atlas rehash=0 causa4 nao rodou")
    if r and not seed: fails.append(f"logfull {pres} seed_full=0 causa5 nao rodou")
    if r and not interp: fails.append(f"logfull {pres} interp=0 causa7 nao rodou")
   m=re.search(r"rt55res_win=depth(\d+)/fill(\d+)/uv(\d+)/order(\d+)/(\d+)/heldage12/crop4",l)
   if not m: fails.append(f"logfull {pres} sem rt55res_win")
   elif r>0 and (int(m.group(1))==0 or int(m.group(2))==0 or int(m.group(3))==0 or int(m.group(4))<int(m.group(5))): fails.append(f"logfull {pres} rt55res depth/fill/uv/order falhou {m.groups()}")
   m=re.search(r"rt55all_win=xform(\d+)/uvsnap(\d+)/(\d+)/region(\d+)/date(\d+)/(\d+)/exact(\d+)/gap_px(\d+)",l)
   if not m: fails.append(f"logfull {pres} sem rt55all_win")
   else:
    xf,us,ut,rg,ds,dr,ex,gap=[int(x) for x in m.groups()]
    rt55_xform=max(rt55_xform,xf); rt55_gap=max(rt55_gap,gap)
    if r and not xf: fails.append(f"logfull {pres} xform=0")
    if r and not ut: fails.append(f"logfull {pres} uv_total=0")
    if us>ut: fails.append(f"logfull {pres} uvsnap={us}>total={ut}")
    if dr!=ds: fails.append(f"logfull {pres} date refused={dr}!=seen={ds}")
    if r and not ex: fails.append(f"logfull {pres} exact_subrects=0")
   m=re.search(r"rt55mat=(\d+)/fail(\d+)",l)
   if not m: fails.append("sem rt55mat")
   else:
    mat=max(mat,int(m.group(1)))
    if int(m.group(2)): fails.append(f"mat fail={m.group(2)}")
 if not win: fails.append("sem janela >=900")
 if not logfull: fails.append("sem LOGFULL >=900")
 if not blend_windows: fails.append("sem janela >=900 com blend refused>0")
 if not cross_win: fails.append("order cross_win=0 em todas janelas")
 if not gequal_win: fails.append("bias gequal_win=0 em todas janelas hipotese nao exercitada")
 if not refresh: fails.append("hudrefresh_win=0")
 if not viewheld: fails.append("view held=0")
 if not mat: fails.append("mat=0")
 if not all_fill: fails.append("rt53 fill=0 em todas")
 if not all_atlas: fails.append("rt53 atlas=0 em todas")
 if not all_seed: fails.append("rt53 seed=0 em todas")
 if not all_interp: fails.append("rt53 interp=0 em todas")
 if not rt55_xform: fails.append("rt55 xform=0 em todas")
 if not pacing: fails.append("sem pacing_ms janela>=900")
 print(f"janelas={win} logfull={logfull} blend_windows={blend_windows} blend_refused_win_max={refused_win} replay_ok_win_max={replay_ok_win} order_cross_win_max={cross_win} order_flush_win_max={flush_win} order_kept_win_max={kept_win} z_fixed_win_max={z_fixed_win} z_test_win_max={z_test_win} z_write_win_max={z_write_win} gequal_win_max={gequal_win} bias_win_max={bias_win} hudrefresh_max={refresh} mat={mat} view_held={viewheld} rt53_fill_max={all_fill} rt53_atlas_max={all_atlas} rt53_seed_max={all_seed} rt53_interp_max={all_interp} rt55_xform_max={rt55_xform} rt55_gap_px_max={rt55_gap} pacing_med={sorted(pacing)[len(pacing)//2] if pacing else 0} pacing_max={max(pacing) if pacing else 0}")
 for x in fails: print("-",x)
 print("RT55 LOG GATE:","FALHOU" if fails else "OK")
 return 1 if fails else 0
if __name__=="__main__": sys.exit(main())
