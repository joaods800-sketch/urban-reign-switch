#!/usr/bin/env python3
"""Gate rt43c por janela (base rt43b 8bc0f0b). Labels rt43c.

Rt43b separou recap_attempt (decisao) de recap_ok (so pos
snap_state27==1 + note_snapshot, held renovado), mas janela
attempt30/ok1 passava: 29 recusadas (preto/invalido/falha
materializacao) mascaradas por 1 ok. Rt43c (GPT): janela
com attempt_win>ok_win reprova nomeada, qualquer draw.

Por janela GS-PRESENT presents>=900 direct_win>0:
- attempt_win<=ok_win (recusada na janela = FAIL);
- barrier_blit_count>0, snapd janela=0;
- combate (draw>0): snapc+recap_ok>0, newc+recap_ok>0,
  liveexp=0 na janela;
- congelada (draw>0, snapc=0): recap_ok>0 e liveexp=0 na
  janela (attempt sem ok = recusada, reprova nomeado);
- agewin>12 sem recap_ok na janela reprova nomeado;
- cumulativo recap_ok<=recap_attempt sempre;
- menu (draw=0) contado a parte.
Toda GS-LOGFULL rt43cmat fail=0, mat>0, rt43cview held>0,
sem morte. Tela do Joao decide pisca."""
import re, sys

def f(l): return dict(re.findall(r"([A-Za-z0-9_]+)=([^\s]+)", l))
def n(d,k):
    try: return int(str(d.get(k,0)).split("/")[0])
    except Exception: return 0

def main():
    if len(sys.argv)<2: print(__doc__); return 2
    t=open(sys.argv[1],errors="replace").read(); fails=[]
    for s in ("GS-PRESENT rt43c","GS-LOGFULL rt43c","GS-WATCHDOG rt32 heartbeat_armed"):
        if s not in t: fails.append(f"sem {s}")
    if not re.search(r"GS-RT43C barrier_blit_cum=\d+ mode=fragments",t):
        fails.append("sem GS-RT43C barrier_blit_cum mode=fragments")
    for s in ("GS-PRESENT rt43 ","GS-LOGFULL rt43 ","GS-RT43 ",
              "GS-PRESENT rt43b","GS-LOGFULL rt43b","GS-RT43B "):
        if s in t: fails.append(f"label {s}presente (build anterior, nao rt43c)")
    for d in ("worker_stall_dead","producer_stall_dead","stream_dead","present_exception"):
        if d in t: fails.append(d)
    win=combate=congelada=menu=0; direct_max=0; barrier_min=None
    viewheld=mat=0; logfull=0; recap_total=attempt_total=0
    for l in t.splitlines():
        if "GS-PRESENT rt43c" in l:
            d=f(l); pres=n(d,"presents")
            if pres<900 or n(d,"direct_win")<=0: continue
            win+=1; direct_max=max(direct_max,n(d,"direct_win"))
            bc=n(d,"barrier_blit_count")
            barrier_min=bc if barrier_min is None else min(barrier_min,bc)
            if bc<=0: fails.append(f"janela presents={pres} barrier_blit_count={bc}")
            m=re.search(r"rt23=draw(\d+)/complete(\d+)",l); draw=int(m.group(1)) if m else 0
            m=re.search(r"rt43cwin=disp(\d+)/swap(\d+)/corr(\d+)/snapc(\d+)/snapd(\d+)/newc(\d+)",l)
            if not m:
                fails.append(f"janela presents={pres} sem rt43cwin"); continue
            disp,swap,corr,snapc,snapd,newc=[int(x) for x in m.groups()]
            m=re.search(r"rt43c=recap_attempt(\d+)/recap_ok(\d+)/liveexp(\d+)/agewin(\d+) rt43cwin2=recap_attempt(\d+)/recap_ok(\d+)/liveexp(\d+)",l)
            if not m:
                fails.append(f"janela presents={pres} sem rt43c recap_attempt/recap_ok/liveexp/agewin"); continue
            att_cum,ok_cum,_,agewin,attempt,recap,liveexp=[int(x) for x in m.groups()]
            recap_total=max(recap_total,ok_cum)
            attempt_total=max(attempt_total,att_cum)
            if ok_cum>att_cum:
                fails.append(f"janela presents={pres} recap_ok_cum={ok_cum}>attempt_cum={att_cum}")
            if attempt>recap:
                fails.append(f"janela presents={pres} attempt_win={attempt}>ok_win={recap} "
                             f"({attempt-recap} recaptura(s) recusada(s) na janela)")
            if snapd: fails.append(f"janela presents={pres} snapd={snapd} (captura parcial)")
            if agewin>12 and not recap:
                fails.append(f"janela presents={pres} agewin={agewin}>12 sem recap_ok")
            if draw>0:
                combate+=1
                if not (snapc+recap):
                    fails.append(f"combate presents={pres} draw={draw} snapc+recap_ok=0 na janela")
                if not (newc+recap):
                    fails.append(f"combate presents={pres} draw={draw} newc+recap_ok=0 na janela")
                if liveexp:
                    fails.append(f"combate presents={pres} liveexp={liveexp} na janela")
                if not snapc:
                    congelada+=1
                    if not recap:
                        fails.append(f"congelada presents={pres} draw={draw} recap_ok=0 attempt={attempt} (recusada/sem recaptura, Live expirado volta)")
            else: menu+=1
        if "GS-LOGFULL rt43c" in l:
            logfull+=1
            m=re.search(r"rt43cview=held(\d+)/live(\d+)",l)
            if m: viewheld=max(viewheld,int(m.group(1)))
            m=re.search(r"rt43cmat=(\d+)/fail(\d+)",l)
            if not m: fails.append("GS-LOGFULL sem rt43cmat")
            else:
                mat=max(mat,int(m.group(1)))
                if int(m.group(2)): fails.append(f"rt43cmat fail={m.group(2)} (mat_fail!=0)")
    if not win: fails.append("sem janela >=900 direct>0")
    if not combate: fails.append("sem janela de combate draw>0 >=900")
    if not logfull: fails.append("sem GS-LOGFULL rt43c")
    if not mat: fails.append("rt43cmat=0")
    if not viewheld: fails.append("rt43cview held=0")
    print(f"janelas={win} combate={combate} congelada={congelada} menu={menu} "
          f"direct_win_max={direct_max} barrier_min={barrier_min} logfull={logfull} "
          f"rt43cmat={mat} rt43cview_held={viewheld} "
          f"recap_attempt_total={attempt_total} recap_ok_total={recap_total}")
    if fails:
        print("RT43C LOG GATE: FALHOU")
        for x in fails: print("-",x)
        return 1
    print("RT43C LOG GATE: OK (por janela attempt_win<=ok_win snapc+recap_ok>0 "
          "congelada recap_ok>0 liveexp=0 snapd=0 barrier>0 mat_fail=0; tela decide)")
    return 0
if __name__=="__main__": sys.exit(main())
