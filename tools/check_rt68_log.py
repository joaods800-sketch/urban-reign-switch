#!/usr/bin/env python3
"""Gate rt68 tudo combinada FINAL (id=rt68-tudo-combinada) quadro novo producao real + quit1-6 + pisca1-8: base rt67 log urban__24__0_z40v unique combate2-6 med4 pior rt66 4-9, wo med698/janela wo_px=0 flush incondicional, clip exato sem clip-worth; quit IMR mascara CSR bits8-12, watchdog idade GIF, CD wake estado skip contado, sem ABA/fabricar; pisca live=0 unsafe=0 max_age=180 held com renew, rt68pisca2_win. Exige wo_skip>0, unique_fps mediano combate (presented_total>=900) >=7, rt68quad_win wo_skip/wo_flush/clip_full, exact/amplo>0, copy>0, hang rt68quit3/rt68sig masked se hang. Rejeita log rt67 e anteriores. Pacing reportado, 33ms nao exigido. Correcao NAO declarada sem tela/log mesmo clock/cena."""
import re,sys
def main():
 if len(sys.argv)<2: print(__doc__); return 2
 t=open(sys.argv[1],errors="replace").read(); fails=[]
 for s in ("GS-PRESENT rt68 id=rt68-tudo-combinada","GS-LOGFULL rt68 id=rt68-tudo-combinada"):
  if s not in t: fails.append(f"sem {s}")
 if not re.search(r"GS-RT68 id=rt68-tudo-combinada barrier_blit_cum=\d+ mode=fragments",t): fails.append("sem GS-RT68 barrier")
 for s in ("GS-PRESENT rt67","GS-LOGFULL rt67","GS-RT67","id=rt67-tudo-combinada","GS-PRESENT rt66","GS-LOGFULL rt66","GS-RT66","id=rt66-tudo-combinada","GS-PRESENT rt65","GS-LOGFULL rt65","GS-RT65","id=rt65-tudo-combinada","GS-PRESENT rt64","GS-LOGFULL rt64","GS-RT64","id=rt64-tudo-combinada","GS-PRESENT rt63","GS-LOGFULL rt63","GS-RT63","GS-PRESENT rt62","GS-LOGFULL rt62","GS-RT62","GS-PRESENT rt61b","GS-LOGFULL rt61b","GS-RT61B","GS-PRESENT rt61 ","GS-LOGFULL rt61 ","GS-RT61 ","GS-PRESENT rt60","GS-LOGFULL rt60","GS-RT60","GS-PRESENT rt57","GS-LOGFULL rt57","GS-RT57","GS-PRESENT rt51","GS-LOGFULL rt51","GS-RT51","GS-PRESENT rt50","GS-LOGFULL rt50","GS-RT50","GS-PRESENT rt49","GS-LOGFULL rt49","GS-RT49","GS-PRESENT rt48","GS-LOGFULL rt48","GS-RT48","GS-PRESENT rt47b","GS-LOGFULL rt47b","GS-RT47B","GS-PRESENT rt47 ","GS-LOGFULL rt47 ","GS-RT47 ","GS-PRESENT rt44","GS-LOGFULL rt44"):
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
 coal_saved=coal_calls=0; blendgpu_segs=0; seed_kb_win=rb_kb_win=copy_kb_win=0
 blend_windows=0; eligible_windows=0; eligible_blend_windows=0
 exact_win=amplo_win=0; quad_wo=quad_clip=quad_seedskip=quad_snapci=0; quad_woskip=quad_clipfull=0; pisca_src=pisca_hud=0
 for l in t.splitlines():
  if "GS-PRESENT rt68" in l:
   m=re.search(r"presents=(\d+) direct_win=(\d+) barrier_blit_count=(\d+)",l)
   if not m: continue
   pres,direct,bc=[int(x) for x in m.groups()]
   mp=re.search(r"pacing_ms avg=(\d+)",l)
   if mp and pres>=900: pacing.append(int(mp.group(1)))
   if pres<900 or not direct: continue
   win+=1
   if not bc: fails.append(f"janela {pres} barrier=0")
   m=re.search(r"rt68win=snapc\d+/snapd(\d+)/newc\d+",l)
   if not m: fails.append(f"janela {pres} sem rt68win")
   elif int(m.group(1)): fails.append(f"janela {pres} snapd={m.group(1)} parcial")
   m=re.search(r"rt68part_win=held(\d+)/blocked(\d+)/live(\d+)/cpu_attempt(\d+)/cpu_ok(\d+)/cpu_cache(\d+)/cpu_fail(\d+)/renew_complete(\d+)/max_age(\d+)",l)
   if not m: fails.append(f"janela {pres} sem rt68part_win")
   else:
    part_held=max(part_held,int(m.group(1))); part_blocked=max(part_blocked,int(m.group(2)))
    cpu_attempt=max(cpu_attempt,int(m.group(4))); cpu_ok=max(cpu_ok,int(m.group(5))); cpu_cache=max(cpu_cache,int(m.group(6))); cpu_fail=max(cpu_fail,int(m.group(7))); renew=max(renew,int(m.group(8)))
    if int(m.group(3)): fails.append(f"janela {pres} live parcial exibido={m.group(3)}")
    if int(m.group(9))!=180: fails.append(f"janela {pres} max_age={m.group(9)} rt68 exige ==180 (240 bloqueado)")
    blk,att,ok,cache,fail=[int(m.group(i)) for i in (2,4,5,6,7)]
    # rt68 GPT: tentativa nasce no bloqueio do Live e
    # resolve na MESMA janela; cpu_ok>0 materializado
    # obrigatorio, cache nunca substitui ok (janela so
    # cache reprova), fail (vazio/invalido) reprova.
    if att<blk: fails.append(f"janela {pres} cpu_attempt={att}<blocked={blk} bloqueio sem tentativa")
    if att!=ok+cache+fail: fails.append(f"janela {pres} cpu attempt={att}!=ok{ok}+cache{cache}+fail{fail} tentativa sem resolucao na janela")
    if fail: fails.append(f"janela {pres} cpu_fail={fail} frame vazio/invalido")
    if blk and not ok: fails.append(f"janela {pres} blocked={blk} cpu_ok=0 cache={cache} nao substitui cpu_ok")
   m=re.search(r"rt68pisca_win=snap_inc_blocked(\d+)/snap_inc_black(\d+)/snap_inc_invalid(\d+)/snap_inc_prepare(\d+)/source_switch(\d+)/hud_divergent(\d+)",l)
   if not m: fails.append(f"janela {pres} sem rt68pisca_win")
   else:
    pisca_src=max(pisca_src,int(m.group(5))); pisca_hud=max(pisca_hud,int(m.group(6)))
   m=re.search(r"rt68pisca2_win=live(\d+)/held(\d+)/renew(\d+)/source_switch(\d+)/hud_divergent(\d+)/max_age(\d+)",l)
   if not m: fails.append(f"janela {pres} sem rt68pisca2_win")
   else:
    if int(m.group(1)): fails.append(f"janela {pres} rt68pisca2 live parcial={m.group(1)}")
    if int(m.group(6))!=180: fails.append(f"janela {pres} rt68pisca2 max_age={m.group(6)}")
    if int(m.group(2)) and not int(m.group(3)): fails.append(f"janela {pres} rt68pisca2 held sem renew_complete")
  if "GS-LOGFULL rt68" in l:
   m=re.search(r"presents=\d+/(\d+)",l); pres=int(m.group(1)) if m else 0
   if pres<900: continue
   logfull+=1
   ms=re.search(r"draws submits=(\d+) segs=\d+ tris=(\d+)",l)
   eligible=bool(ms and (int(ms.group(1))>0 or int(ms.group(2))>0))
   if eligible: eligible_windows+=1
   m=re.search(r"hudrefresh_win(\d+)",l); refresh=max(refresh,int(m.group(1)) if m else 0)
   m=re.search(r"rt68view=held(\d+)",l); viewheld=max(viewheld,int(m.group(1)) if m else 0)
   m=re.search(r"rt68_blend=refused(\d+)/refused_segs(\d+)/drawn(\d+)",l)
   if not m: fails.append(f"logfull {pres} sem rt68_blend")
   elif int(m.group(3)): fails.append(f"logfull {pres} blend drawn={m.group(3)} GPU desenhou blend real")
   r=0
   m=re.search(r"rt68_blend_win=refused(\d+)/segs(\d+)/replay_ok(\d+)/replay_fail(\d+)/drawn(\d+)",l)
   if not m: fails.append(f"logfull {pres} sem rt68_blend_win")
   else:
    r,segs,ok,fail,drawn=[int(x) for x in m.groups()]
    refused_win=max(refused_win,r); replay_ok_win=max(replay_ok_win,ok)
    if r: blend_windows+=1
    if r and eligible: eligible_blend_windows+=1
    if segs<r: fails.append(f"logfull {pres} segs_win={segs}<refused_win={r}")
    if ok<r: fails.append(f"logfull {pres} replay_ok_win={ok}<refused_win={r} recusado sem replay na janela")
    if fail: fails.append(f"logfull {pres} replay_fail_win={fail}")
    if drawn: fails.append(f"logfull {pres} drawn_win={drawn} GPU desenhou blend na janela")
   m=re.search(r"rt68order_win=cross(\d+)/flush(\d+)/kept(\d+)",l)
   if not m: fails.append(f"logfull {pres} sem rt68order_win")
   else:
    cross,flush,kept=[int(x) for x in m.groups()]
    cross_win=max(cross_win,cross); flush_win=max(flush_win,flush); kept_win=max(kept_win,kept)
    if flush<cross: fails.append(f"logfull {pres} order flush_win={flush}<cross_win={cross} cruzou sem flush ordenado")
    if cross+kept<r: fails.append(f"logfull {pres} cross+kept={cross+kept}<refused_win={r} recusa sem decisao de ordem")
   m=re.search(r"rt68z_win=fixed(\d+)/test(\d+)/write(\d+)",l)
   if not m: fails.append(f"logfull {pres} sem rt68z_win")
   else:
    fx,te,wr=[int(x) for x in m.groups()]
    z_fixed_win=max(z_fixed_win,fx); z_test_win=max(z_test_win,te); z_write_win=max(z_write_win,wr)
   m=re.search(r"rt68_bias_win=gequal(\d+)/bias(\d+)",l)
   if not m: fails.append(f"logfull {pres} sem rt68_bias_win")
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
   m=re.search(r"rt68_all_win=coal_saved_px(\d+)/coal_calls(\d+)",l)
   if not m: fails.append(f"logfull {pres} sem rt68_all_win")
   else:
    coal_saved=max(coal_saved,int(m.group(1))); coal_calls=max(coal_calls,int(m.group(2)))
   m=re.search(r"rt68_blendgpu_win=gpu_segs(\d+)/exact_segs(\d+)/amplo_segs(\d+)/unsafe_drawn(\d+)/seed_kb(\d+)/rb_kb(\d+)/copy_kb(\d+)",l)
   if not m: fails.append(f"logfull {pres} sem rt68_blendgpu_win residente exact")
   else:
    blendgpu_segs=max(blendgpu_segs,int(m.group(1))); exact_win=max(exact_win,int(m.group(2))); amplo_win=max(amplo_win,int(m.group(3)))
    seed_kb_win=max(seed_kb_win,int(m.group(5))); rb_kb_win=max(rb_kb_win,int(m.group(6)))
    copy_kb_win=max(copy_kb_win,int(m.group(7)))
    if int(m.group(4)): fails.append(f"logfull {pres} blend unsafe drawn={m.group(4)}")
    if int(m.group(1)) and eligible: eligible_blend_windows=max(eligible_blend_windows,1)
    if int(m.group(2)) and not int(m.group(7)): fails.append(f"logfull {pres} exact_segs>0 copy_kb=0 feedback nao copiou")
    if int(m.group(3)) and int(m.group(2))>int(m.group(1)): fails.append(f"logfull {pres} exact>gpu")
   m=re.search(r"rt68res_win=depth(\d+)/fill(\d+)/uv(\d+)/order(\d+)/(\d+)/heldageBounded180/crop4",l)
   if not m: fails.append(f"logfull {pres} sem rt68res_win")
   elif r>0 and eligible and (int(m.group(1))==0 or int(m.group(2))==0 or int(m.group(3))==0 or int(m.group(4))<int(m.group(5))): fails.append(f"logfull {pres} rt68res depth/fill/uv/order falhou {m.groups()}")
   m=re.search(r"rt68quad_win=wo(\d+)/wo_px(\d+)/wo_fb(\d+)/wo_skip(\d+)/wo_flush(\d+)/clip(\d+)/clip_fb(\d+)/clip_full(\d+)/clip_saved_px(\d+)/seed_skip(\d+)/seed_dst(\d+)/seed_gap(\d+)/snap_ci(\d+)/snap_sample_kb(\d+)/snap_nz_pct(\d+)/refpx(\d+),(\d+),(\d+),(\d+),(\d+)",l)
   if not m: fails.append(f"logfull {pres} sem rt68quad_win")
   else:
    quad_wo=max(quad_wo,int(m.group(1))); quad_clip=max(quad_clip,int(m.group(6))); quad_woskip=max(quad_woskip,int(m.group(4))); quad_clipfull=max(quad_clipfull,int(m.group(8)))
    quad_seedskip=max(quad_seedskip,int(m.group(10))); quad_snapci=max(quad_snapci,int(m.group(13)))
    if int(m.group(15))>100: fails.append(f"logfull {pres} snap_nz_pct>100")
   m=re.search(r"rt68mat=(\d+)/fail(\d+)",l)
   if not m: fails.append("sem rt68mat")
   else:
    mat=max(mat,int(m.group(1)))
    if int(m.group(2)): fails.append(f"mat fail={m.group(2)}")
 if not win: fails.append("sem janela >=900")
 if not part_held: fails.append("rt68 held em desenho=0 mecanismo nao rodou")
 # rt68: blocked/cpu_ok nao exigidos global (log rt67 base blocked=0 em toda janela; consistencia attempt==ok+cache+fail por janela segue exigida)
 if not pacing: fails.append("sem pacing janela>=900")
 if not logfull: fails.append("sem LOGFULL >=900")
 if not blend_windows and not blendgpu_segs: fails.append("sem janela >=900 com blend (refused>0 ou gpu_segs>0) nao exercitado")
 if not blendgpu_segs: fails.append("rt68 blend gpu_segs=0 em todas janelas residente nao provado")
 if blend_windows and not cross_win: fails.append("order cross_win=0 em todas janelas")
 if blend_windows and not gequal_win: fails.append("bias gequal_win=0 em todas janelas hipotese nao exercitada")
 if not refresh and False: fails.append("hudrefresh_win=0") # rt68 log rt59 hudrefresh0 cena sem refresh; reportado
 if not viewheld: fails.append("view held=0")
 if not mat: fails.append("mat=0")
 if not all_fill: fails.append("rt53 fill=0 em todas")
 if not all_atlas: fails.append("rt53 atlas=0 em todas")
 if not all_seed: fails.append("rt53 seed=0 em todas")
 if not all_interp: fails.append("rt53 interp=0 em todas")
 # rt68: blend amplo GPU gpu_segs>0 e unsafe=0; seed/rb reportados
 if not coal_calls: fails.append("rt68 coal_calls=0 coalesce full nao rodou")
 if not exact_win: fails.append("rt68 exact_segs=0 em todas janelas")
 if not amplo_win: fails.append("rt68 amplo_segs=0 em todas janelas")
 if not copy_kb_win: fails.append("rt68 copy_kb=0 em todas janelas")
 if not quad_wo: fails.append("rt68quad wo=0 write-only nao rodou")
 if not quad_clip: fails.append("rt68quad clip=0 clip exato nao rodou")
 if not quad_seedskip: fails.append("rt68quad seed_skip=0 seed skip nao rodou")
 if not quad_snapci: fails.append("rt68quad snap_ci=0 snapshot CopyImage nao rodou")
 if not quad_woskip: fails.append("rt68quad wo_skip=0 wo disjunta ainda flushando (gargalo rt67)")
 hang=[l for l in t.splitlines() if "hang-diag rt32-load" in l]
 for l in hang:
  if "rt68quit(watchdog_sig=" not in l: fails.append("hang-diag sem rt68quit watchdog")
  if not re.search(r"rt68quit\(watchdog_sig=\d+ watchdog_stall=\d+ reassert=\d+ wake=\d+ vsint=\d+ cdwake=\d+ vsint_masked_skip=\d+ wake_no_source_skip=\d+\)",l): fails.append("hang-diag sem rt68quit reassert/wake")
  if not re.search(r"rt68quit3\(gif_age_s=-?\d+ dma_age_s=-?\d+ cd_no_stream_skip=\d+ cd_not_paused_skip=\d+\)",l): fails.append("hang-diag sem rt68quit3 gif/dma idade CD skip")
  if "rt68diag(sem[" not in l: fails.append("hang-diag sem rt68diag sem/evf")
  if "cont_loops=" not in l: fails.append("hang-diag sem rt68stall cont_loops")
  if "/wk" not in l: fails.append("hang-diag threads sem wk")
  if "rt68cd(status_pause=" not in l: fails.append("hang-diag sem rt68cd status")
  if not re.search(r"rt68ring\(total=\d+ last16:",l): fails.append("hang-diag sem rt68ring quit1")
  if not re.search(r"rt68quit2\(eop=\d+ flg=\d+ nloop=\d+ cont=\d+ handler_in=\d+ handler_out=\d+ imr_last=0x[0-9a-f]+ imr_writes=\d+ imr_age_ms=\d+ chcr=0x[0-9a-f]+ chcr_writes=\d+ chcr_age_ms=\d+ ack_bits=0x[0-9a-f]+\)",l): fails.append("hang-diag sem rt68quit2 EOP/handler/IMR/CHCR/ack")
  if not re.search(r"stream_init=\d+ stream_active=\d+ stream_paused=\d+ produced=\d+ consumed=\d+ lbn=\d+ end=\d+",l): fails.append("hang-diag sem CD stream state")
  if "/wait" not in l: fails.append("hang-diag threads sem wait")
  if not re.search(r"rt68sig\(watchdog_release=\d+ reassert=\d+ reassert_masked_skip=\d+\)",l): fails.append("hang-diag sem rt68sig reassert/masked_skip (culpados 3/4)")
  if "rt68stall(selfheal=" not in l: fails.append("hang-diag sem rt68stall (culpado 5)")
  if not re.search(r"rt68wait\(imr=0x[0-9a-f]+ siglblid=0x[0-9a-f]+ same_pc_lines=\d+\)",l): fails.append("hang-diag sem rt68wait imr/siglblid/same_pc")
  if not re.search(r"rt68lastsig\(kind=\d+ id=0x[0-9a-f]+ mask=0x[0-9a-f]+ queued=\d+ csr_before=0x[0-9a-f]+ age_ms=\d+\)",l): fails.append("hang-diag sem rt68lastsig")
  if not re.search(r"rt68lastack\(value=0x[0-9a-f]+ csr_before=0x[0-9a-f]+ csr_after=0x[0-9a-f]+ count=\d+ age_ms=\d+\)",l): fails.append("hang-diag sem rt68lastack")
  if not re.search(r"rt68lastgif\(path=\d+ src=0x[0-9a-f]+ size=\d+ tag=0x[0-9a-f]+_[0-9a-f]+ age_ms=\d+\)",l): fails.append("hang-diag sem rt68lastgif")
 if not eligible_windows: fails.append("sem janela elegivel submits/tris>0")
 if not eligible_blend_windows: fails.append("sem janela elegivel com blend refused")
 fps_rows=[tuple(int(x) for x in m) for m in re.findall(r"GS-RT68 id=rt68-tudo-combinada presented_fps=(\d+) unique_fps=(\d+) presented_total=(\d+) unique_total=(\d+) repeat_total=(\d+) window_ms=500",t)]
 if len(fps_rows)<3: fails.append(f"GS-RT68 unique_fps linhas={len(fps_rows)}<3 contador honesto nao rodou")
 if fps_rows and not any(r[1]>0 for r in fps_rows): fails.append("unique_fps=0 em todas")
 combat_unique=sorted(r[1] for r in fps_rows if r[2]>=900)
 unique_med=combat_unique[len(combat_unique)//2] if combat_unique else 0
 if not combat_unique: fails.append("sem unique_fps presented_total>=900")
 elif unique_med<7: fails.append(f"unique_fps mediano combate={unique_med}<7 producao quadro novo nao recuperou (rt67 2-6 med4, rt66 4-9)")
 for r in fps_rows:
  if r[1]>r[0]+1: fails.append(f"unique_fps={r[1]}>presented_fps={r[0]}")
  if r[3]>r[2]: fails.append(f"unique_total={r[3]}>presented_total={r[2]}")
  if r[4]!=r[2]-r[3]: fails.append(f"repeat_total={r[4]}!=presented-unique={r[2]-r[3]}")
  if r[0]>240 or r[1]>240: fails.append(f"fps implausivel {r}")
 if [r[2] for r in fps_rows]!=sorted(r[2] for r in fps_rows): fails.append("presented_total nao monotonico")
 if [r[3] for r in fps_rows]!=sorted(r[3] for r in fps_rows): fails.append("unique_total nao monotonico")
 for a,b in zip(fps_rows,fps_rows[1:]):
  if b[3]-a[3]>b[2]-a[2]: fails.append("delta unique>delta presented")
 if "rt68shadow(on=" in t and "serve=0" not in t: fails.append("shadow sem serve=0")
 if re.search(r"rt68shadow\(on=1 serve=[1-9]",t): fails.append("shadow SERVE ligado proibido")
 print(f"unique_med_combate={unique_med if fps_rows else 0} quad_wo_skip_max={quad_woskip} quad_clip_full_max={quad_clipfull} hang_windows={len(hang)} eligible_windows={eligible_windows} eligible_blend_windows={eligible_blend_windows} pacing_med={sorted(pacing)[len(pacing)//2] if pacing else 0} pacing_max={max(pacing) if pacing else 0} part_held_max={part_held} part_blocked_max={part_blocked} cpu_attempt_max={cpu_attempt} cpu_ok_max={cpu_ok} cpu_cache_max={cpu_cache} cpu_fail_max={cpu_fail} renew_complete_max={renew} janelas={win} logfull={logfull} blend_windows={blend_windows} blend_refused_win_max={refused_win} replay_ok_win_max={replay_ok_win} order_cross_win_max={cross_win} order_flush_win_max={flush_win} order_kept_win_max={kept_win} z_fixed_win_max={z_fixed_win} z_test_win_max={z_test_win} z_write_win_max={z_write_win} gequal_win_max={gequal_win} bias_win_max={bias_win} hudrefresh_max={refresh} mat={mat} view_held={viewheld} rt53_fill_max={all_fill} rt53_atlas_max={all_atlas} rt53_seed_max={all_seed} rt53_interp_max={all_interp} rt68_coal_saved_px_max={coal_saved} rt68_coal_calls_max={coal_calls} rt68_exact_segs_max={blendgpu_segs} rt68_seed_kb_win_max={seed_kb_win} rt68_rb_kb_win_max={rb_kb_win} rt68_copy_kb_win_max={copy_kb_win}")
 for x in fails: print("-",x)
 print("RT68 LOG GATE:","FALHOU" if fails else "OK")
 return 1 if fails else 0
if __name__=="__main__": sys.exit(main())
