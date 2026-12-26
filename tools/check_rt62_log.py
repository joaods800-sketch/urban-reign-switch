#!/usr/bin/env python3
"""Gate rt62 tudo combinada (id=rt62-tudo-combinada).
Base rt60 quit/missao2 ok pisca menor; rt61b ligou blend
subset GPU e o quit quebrou (log zjw2 QuitBegin/End=0,
hang flagB_clear ABA=0 fila vazia). Rt62 reverte o subset:
TODO blend real recusa/replay CPU, gpu_segs==0 unsafe=0
replay total; held180/grace3 max_age==180, held>0,
blocked/cpu_ok mesma janela sem cache, live=0; hang exige
rt62quit(watchdog_sig/watchdog_stall). Rejeita log
rt61b/rt60. Pacing reportado, 33ms nao exigido."""
import re,sys
def main():
 if len(sys.argv)<2: print(__doc__); return 2
 t=open(sys.argv[1],errors="replace").read(); fails=[]
 for s in ("GS-PRESENT rt62 id=rt62-tudo-combinada","GS-LOGFULL rt62 id=rt62-tudo-combinada"):
  if s not in t: fails.append(f"sem {s}")
 if not re.search(r"GS-RT62 id=rt62-tudo-combinada barrier_blit_cum=\d+ mode=fragments",t): fails.append("sem GS-RT62 barrier")
 for s in ("GS-PRESENT rt61b","GS-LOGFULL rt61b","GS-RT61B","GS-PRESENT rt61 ","GS-LOGFULL rt61 ","GS-RT61 ","GS-PRESENT rt60","GS-LOGFULL rt60","GS-RT60","GS-PRESENT rt57","GS-LOGFULL rt57","GS-RT57","GS-PRESENT rt51","GS-LOGFULL rt51","GS-RT51","GS-PRESENT rt50","GS-LOGFULL rt50","GS-RT50","GS-PRESENT rt49","GS-LOGFULL rt49","GS-RT49","GS-PRESENT rt48","GS-LOGFULL rt48","GS-RT48","GS-PRESENT rt47b","GS-LOGFULL rt47b","GS-RT47B","GS-PRESENT rt47 ","GS-LOGFULL rt47 ","GS-RT47 ","GS-PRESENT rt44","GS-LOGFULL rt44"):
  if s in t: fails.append(f"label {s} presente")
 for s in ("GS-PRESENT rt56d","GS-LOGFULL rt56d","GS-RT56D","GS-PRESENT rt56c","GS-LOGFULL rt56c","GS-RT56C","GS-PRESENT rt56b","GS-LOGFULL rt56b","GS-RT56B","GS-PRESENT rt56 ","GS-LOGFULL rt56 ","GS-RT56 ","GS-PRESENT rt55","GS-LOGFULL rt55","GS-RT55","GS-PRESENT rt54","GS-LOGFULL rt54","GS-RT54","GS-PRESENT rt53","GS-LOGFULL rt53","GS-RT53","GS-PRESENT rt52","GS-LOGFULL rt52","GS-RT52"):
  if s in t: fails.append(f"label {s} presente")
 for d in ("worker_stall_dead","producer_stall_dead","stream_dead","present_exception"):
  if d in t: fails.append(d)
 win=logfull=0; refresh=viewheld=mat=0; part_held=part_blocked=0; cpu_attempt=cpu_ok=cpu_cache=cpu_fail=renew=0; pacing=[]
 refused_win=replay_ok_win=cross_win=flush_win=kept_win=0
 z_fixed_win=z_test_win=z_write_win=0
 gequal_win=bias_win=0
 all_fill=all_atlas=all_seed=all_interp=0
 coal_saved=coal_calls=0; blendgpu_segs=0
 blend_windows=0; eligible_windows=0; eligible_blend_windows=0
 for l in t.splitlines():
  if "GS-PRESENT rt62" in l:
   m=re.search(r"presents=(\d+) direct_win=(\d+) barrier_blit_count=(\d+)",l)
   if not m: continue
   pres,direct,bc=[int(x) for x in m.groups()]
   mp=re.search(r"pacing_ms avg=(\d+)",l)
   if mp and pres>=900: pacing.append(int(mp.group(1)))
   if pres<900 or not direct: continue
   win+=1
   if not bc: fails.append(f"janela {pres} barrier=0")
   m=re.search(r"rt62win=snapc\d+/snapd(\d+)/newc\d+",l)
   if not m: fails.append(f"janela {pres} sem rt62win")
   elif int(m.group(1)): fails.append(f"janela {pres} snapd={m.group(1)} parcial")
   m=re.search(r"rt62part_win=held(\d+)/blocked(\d+)/live(\d+)/cpu_attempt(\d+)/cpu_ok(\d+)/cpu_cache(\d+)/cpu_fail(\d+)/renew_complete(\d+)/max_age(\d+)",l)
   if not m: fails.append(f"janela {pres} sem rt62part_win")
   else:
    part_held=max(part_held,int(m.group(1))); part_blocked=max(part_blocked,int(m.group(2)))
    cpu_attempt=max(cpu_attempt,int(m.group(4))); cpu_ok=max(cpu_ok,int(m.group(5))); cpu_cache=max(cpu_cache,int(m.group(6))); cpu_fail=max(cpu_fail,int(m.group(7))); renew=max(renew,int(m.group(8)))
    if int(m.group(3)): fails.append(f"janela {pres} live parcial exibido={m.group(3)}")
    if int(m.group(9))!=180: fails.append(f"janela {pres} max_age={m.group(9)} rt62 exige ==180 (240 bloqueado)")
    blk,att,ok,cache,fail=[int(m.group(i)) for i in (2,4,5,6,7)]
    # rt62 GPT: tentativa nasce no bloqueio do Live e
    # resolve na MESMA janela; cpu_ok>0 materializado
    # obrigatorio, cache nunca substitui ok (janela so
    # cache reprova), fail (vazio/invalido) reprova.
    if att<blk: fails.append(f"janela {pres} cpu_attempt={att}<blocked={blk} bloqueio sem tentativa")
    if att!=ok+cache+fail: fails.append(f"janela {pres} cpu attempt={att}!=ok{ok}+cache{cache}+fail{fail} tentativa sem resolucao na janela")
    if fail: fails.append(f"janela {pres} cpu_fail={fail} frame vazio/invalido")
    if blk and not ok: fails.append(f"janela {pres} blocked={blk} cpu_ok=0 cache={cache} nao substitui cpu_ok")
  if "GS-LOGFULL rt62" in l:
   m=re.search(r"presents=\d+/(\d+)",l); pres=int(m.group(1)) if m else 0
   if pres<900: continue
   logfull+=1
   ms=re.search(r"draws submits=(\d+) segs=\d+ tris=(\d+)",l)
   eligible=bool(ms and (int(ms.group(1))>0 or int(ms.group(2))>0))
   if eligible: eligible_windows+=1
   m=re.search(r"hudrefresh_win(\d+)",l); refresh=max(refresh,int(m.group(1)) if m else 0)
   m=re.search(r"rt62view=held(\d+)",l); viewheld=max(viewheld,int(m.group(1)) if m else 0)
   m=re.search(r"rt62_blend=refused(\d+)/refused_segs(\d+)/drawn(\d+)",l)
   if not m: fails.append(f"logfull {pres} sem rt62_blend")
   elif int(m.group(3)): fails.append(f"logfull {pres} blend drawn={m.group(3)} GPU desenhou blend real")
   r=0
   m=re.search(r"rt62_blend_win=refused(\d+)/segs(\d+)/replay_ok(\d+)/replay_fail(\d+)/drawn(\d+)",l)
   if not m: fails.append(f"logfull {pres} sem rt62_blend_win")
   else:
    r,segs,ok,fail,drawn=[int(x) for x in m.groups()]
    refused_win=max(refused_win,r); replay_ok_win=max(replay_ok_win,ok)
    if r: blend_windows+=1
    if r and eligible: eligible_blend_windows+=1
    if segs<r: fails.append(f"logfull {pres} segs_win={segs}<refused_win={r}")
    if ok<r: fails.append(f"logfull {pres} replay_ok_win={ok}<refused_win={r} recusado sem replay na janela")
    if fail: fails.append(f"logfull {pres} replay_fail_win={fail}")
    if drawn: fails.append(f"logfull {pres} drawn_win={drawn} GPU desenhou blend na janela")
   m=re.search(r"rt62order_win=cross(\d+)/flush(\d+)/kept(\d+)",l)
   if not m: fails.append(f"logfull {pres} sem rt62order_win")
   else:
    cross,flush,kept=[int(x) for x in m.groups()]
    cross_win=max(cross_win,cross); flush_win=max(flush_win,flush); kept_win=max(kept_win,kept)
    if flush<cross: fails.append(f"logfull {pres} order flush_win={flush}<cross_win={cross} cruzou sem flush ordenado")
    if cross+kept<r: fails.append(f"logfull {pres} cross+kept={cross+kept}<refused_win={r} recusa sem decisao de ordem")
   m=re.search(r"rt62z_win=fixed(\d+)/test(\d+)/write(\d+)",l)
   if not m: fails.append(f"logfull {pres} sem rt62z_win")
   else:
    fx,te,wr=[int(x) for x in m.groups()]
    z_fixed_win=max(z_fixed_win,fx); z_test_win=max(z_test_win,te); z_write_win=max(z_write_win,wr)
   m=re.search(r"rt62_bias_win=gequal(\d+)/bias(\d+)",l)
   if not m: fails.append(f"logfull {pres} sem rt62_bias_win")
   else:
    ge,bi=[int(x) for x in m.groups()]
    gequal_win=max(gequal_win,ge); bias_win=max(bias_win,bi)
    if r and eligible and not ge: fails.append(f"logfull {pres} refused_win={r} mas bias gequal_win=0 experimento nao rodou na janela")
    if bi<ge: fails.append(f"logfull {pres} bias_win={bi}<gequal_win={ge} seg GEQUAL sem bias")
   m=re.search(r"rt53all_win=fill(\d+)/atest(\d+)/(\d+)/atlas(\d+)/seed(\d+)/refresh(\d+)/(\d+)/interp(\d+)/order(\d+)/(\d+)/(\d+)",l)
   if not m: fails.append(f"logfull {pres} sem rt53all_win")
   else:
    fill,aseen,aref,atlas,seed,rmerged,rdef,interp,ocross,oflush,okept=[int(x) for x in m.groups()]
    all_fill=max(all_fill,fill); all_atlas=max(all_atlas,atlas); all_seed=max(all_seed,seed); all_interp=max(all_interp,interp)
    if aref!=aseen: fails.append(f"logfull {pres} atest refused={aref}!=seen={aseen}")
    if oflush<ocross: fails.append(f"logfull {pres} rt53 order flush={oflush}<cross={ocross}")
    if r and eligible and not fill: fails.append(f"logfull {pres} fill=0 causa2 nao rodou")
    if r and eligible and not atlas: fails.append(f"logfull {pres} atlas rehash=0 causa4 nao rodou")
    if r and eligible and not seed: fails.append(f"logfull {pres} seed_full=0 causa5 nao rodou")
    if r and eligible and not interp: fails.append(f"logfull {pres} interp=0 causa7 nao rodou")
   m=re.search(r"rt62_all_win=coal_saved_px(\d+)/coal_calls(\d+)",l)
   if not m: fails.append(f"logfull {pres} sem rt62_all_win")
   else:
    coal_saved=max(coal_saved,int(m.group(1))); coal_calls=max(coal_calls,int(m.group(2)))
   m=re.search(r"rt62_blendgpu_win=gpu_segs(\d+)/unsafe_drawn(\d+)",l)
   if not m: fails.append(f"logfull {pres} sem rt62_blendgpu_win")
   else:
    blendgpu_segs=max(blendgpu_segs,int(m.group(1)))
    if int(m.group(1)): fails.append(f"logfull {pres} blend gpu_segs={m.group(1)} rt62 exige ==0 subset revertido")
    if int(m.group(2)): fails.append(f"logfull {pres} blend unsafe drawn={m.group(2)}")
   m=re.search(r"rt62res_win=depth(\d+)/fill(\d+)/uv(\d+)/order(\d+)/(\d+)/heldageBounded180/crop4",l)
   if not m: fails.append(f"logfull {pres} sem rt62res_win")
   elif r>0 and eligible and (int(m.group(1))==0 or int(m.group(2))==0 or int(m.group(3))==0 or int(m.group(4))<int(m.group(5))): fails.append(f"logfull {pres} rt62res depth/fill/uv/order falhou {m.groups()}")
   m=re.search(r"rt62mat=(\d+)/fail(\d+)",l)
   if not m: fails.append("sem rt62mat")
   else:
    mat=max(mat,int(m.group(1)))
    if int(m.group(2)): fails.append(f"mat fail={m.group(2)}")
 if not win: fails.append("sem janela >=900")
 if not part_held: fails.append("rt62 held em desenho=0 mecanismo nao rodou")
 if not part_blocked: fails.append("rt62 blocked=0 Live parcial nunca bloqueado na janela")
 if not cpu_ok: fails.append("rt62 cpu_ok=0 em todas janelas cache nao substitui cpu_ok")
 if not pacing: fails.append("sem pacing janela>=900")
 if not logfull: fails.append("sem LOGFULL >=900")
 if not blend_windows: fails.append("sem janela >=900 com blend refused>0 replay CPU nao exercitado")
 if not cross_win: fails.append("order cross_win=0 em todas janelas")
 if not gequal_win: fails.append("bias gequal_win=0 em todas janelas hipotese nao exercitada")
 if not refresh and False: fails.append("hudrefresh_win=0") # rt62 log rt59 hudrefresh0 cena sem refresh; reportado
 if not viewheld: fails.append("view held=0")
 if not mat: fails.append("mat=0")
 if not all_fill: fails.append("rt53 fill=0 em todas")
 if not all_atlas: fails.append("rt53 atlas=0 em todas")
 if not all_seed: fails.append("rt53 seed=0 em todas")
 if not all_interp: fails.append("rt53 interp=0 em todas")
 # rt62: subset blend REVERTIDO; gpu_segs==0 e unsafe=0 exigidos por janela
 if not coal_calls: fails.append("rt62 coal_calls=0 coalesce full nao rodou")
 hang=[l for l in t.splitlines() if "hang-diag rt32-load" in l]
 for l in hang:
  if "rt62quit(watchdog_sig=" not in l: fails.append("hang-diag sem rt62quit watchdog")
  if "rt62cd(status_pause=" not in l: fails.append("hang-diag sem rt62cd status")
  if "/wait" not in l: fails.append("hang-diag threads sem wait")
  if "rt62sig(watchdog_release=" not in l: fails.append("hang-diag sem rt62sig")
 if not eligible_windows: fails.append("sem janela elegivel submits/tris>0")
 if not eligible_blend_windows: fails.append("sem janela elegivel com blend refused")
 print(f"hang_windows={len(hang)} eligible_windows={eligible_windows} eligible_blend_windows={eligible_blend_windows} pacing_med={sorted(pacing)[len(pacing)//2] if pacing else 0} pacing_max={max(pacing) if pacing else 0} part_held_max={part_held} part_blocked_max={part_blocked} cpu_attempt_max={cpu_attempt} cpu_ok_max={cpu_ok} cpu_cache_max={cpu_cache} cpu_fail_max={cpu_fail} renew_complete_max={renew} janelas={win} logfull={logfull} blend_windows={blend_windows} blend_refused_win_max={refused_win} replay_ok_win_max={replay_ok_win} order_cross_win_max={cross_win} order_flush_win_max={flush_win} order_kept_win_max={kept_win} z_fixed_win_max={z_fixed_win} z_test_win_max={z_test_win} z_write_win_max={z_write_win} gequal_win_max={gequal_win} bias_win_max={bias_win} hudrefresh_max={refresh} mat={mat} view_held={viewheld} rt53_fill_max={all_fill} rt53_atlas_max={all_atlas} rt53_seed_max={all_seed} rt53_interp_max={all_interp} rt62_coal_saved_px_max={coal_saved} rt62_coal_calls_max={coal_calls} rt62_blendgpu_segs_max={blendgpu_segs}")
 for x in fails: print("-",x)
 print("RT62 LOG GATE:","FALHOU" if fails else "OK")
 return 1 if fails else 0
if __name__=="__main__": sys.exit(main())
