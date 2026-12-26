#!/usr/bin/env python3
"""Gate rt43b por janela (base rt43 d7d355d). Labels rt43b.

Log rt42d Joao: DISPFB nunca transiciona (disp0), menu do
combate draw30/complete0 snapc/newc=0 agemax625 Live 30/30.
Rt43b (GPT): recap_attempt (decisao) separado de recap_ok
(so pos snap_state27==1 + note_snapshot, held renovado).
Tentativa recusada (preto/invalido/falha materializacao)
nao conta. Gate usa recap_ok, nunca attempt.

Por janela GS-PRESENT presents>=900 direct_win>0:
- barrier_blit_count>0, snapd janela=0;
- combate (draw>0): snapc+recap_ok>0 e newc+recap_ok>0;
- congelada (draw>0, snapc=0): recap_ok>0 e liveexp=0 na
  janela (attempt sem ok = recusada, reprova nomeado);
- agewin>12 sem recap_ok na janela reprova nomeado;
- cumulativo recap_ok<=recap_attempt sempre;
- menu (draw=0) contado a parte.
Toda GS-LOGFULL rt43bmat fail=0, mat>0, rt43bview held>0,
sem morte. Tela do Joao decide pisca."""
import re, sys

def f(l): return dict(re.findall(r"([A-Za-z0-9_]+)=([^\s]+)", l))
def n(d,k):
    try: return int(str(d.get(k,0)).split("/")[0])
    except Exception: return 0

def main():
    if len(sys.argv)<2: print(__doc__); return 2
    t=open(sys.argv[1],errors="replace").read(); fails=[]
    for s in ("GS-PRESENT rt43b","GS-LOGFULL rt43b","GS-WATCHDOG rt32 heartbeat_armed"):
        if s not in t: fails.append(f"sem {s}")
    if not re.search(r"GS-RT43B barrier_blit_cum=\d+ mode=fragments",t):
        fails.append("sem GS-RT43B barrier_blit_cum mode=fragments")
    for s in ("GS-PRESENT rt43 ","GS-LOGFULL rt43 ","GS-RT43 "):
        if s in t: fails.append(f"label {s}presente (build rt43, nao rt43b)")
    for d in ("worker_stall_dead","producer_stall_dead","stream_dead","present_exception"):
        if d in t: fails.append(d)
    win=combate=congelada=menu=0; direct_max=0; barrier_min=None
    viewheld=mat=0; logfull=0; recap_total=attempt_total=0
    for l in t.splitlines():
        if "GS-PRESENT rt43b" in l:
            d=f(l); pres=n(d,"presents")
            if pres<900 or n(d,"direct_win")<=0: continue
            win+=1; direct_max=max(direct_max,n(d,"direct_win"))
            bc=n(d,"barrier_blit_count")
            barrier_min=bc if barrier_min is None else min(barrier_min,bc)
            if bc<=0: fails.append(f"janela presents={pres} barrier_blit_count={bc}")
            m=re.search(r"rt23=draw(\d+)/complete(\d+)",l); draw=int(m.group(1)) if m else 0
            m=re.search(r"rt43bwin=disp(\d+)/swap(\d+)/corr(\d+)/snapc(\d+)/snapd(\d+)/newc(\d+)",l)
            if not m:
                fails.append(f"janela presents={pres} sem rt43bwin"); continue
            disp,swap,corr,snapc,snapd,newc=[int(x) for x in m.groups()]
            m=re.search(r"rt43b=recap_attempt(\d+)/recap_ok(\d+)/liveexp(\d+)/agewin(\d+) rt43bwin2=recap_attempt(\d+)/recap_ok(\d+)/liveexp(\d+)",l)
            if not m:
                fails.append(f"janela presents={pres} sem rt43b recap_attempt/recap_ok/liveexp/agewin"); continue
            att_cum,ok_cum,_,agewin,attempt,recap,liveexp=[int(x) for x in m.groups()]
            recap_total=max(recap_total,ok_cum)
            attempt_total=max(attempt_total,att_cum)
            if ok_cum>att_cum:
                fails.append(f"janela presents={pres} recap_ok_cum={ok_cum}>attempt_cum={att_cum}")
            if snapd: fails.append(f"janela presents={pres} snapd={snapd} (captura parcial)")
            if agewin>12 and not recap:
                fails.append(f"janela presents={pres} agewin={agewin}>12 sem recap_ok")
            if draw>0:
                combate+=1
                if not (snapc+recap):
                    fails.append(f"combate presents={pres} draw={draw} snapc+recap_ok=0 na janela")
                if not (newc+recap):
                    fails.append(f"combate presents={pres} draw={draw} newc+recap_ok=0 na janela")
                if not snapc:
                    congelada+=1
                    if not recap:
                        fails.append(f"congelada presents={pres} draw={draw} recap_ok=0 attempt={attempt} (recusada/sem recaptura, Live expirado volta)")
                    if liveexp:
                        fails.append(f"congelada presents={pres} liveexp={liveexp} na janela")
            else: menu+=1
        if "GS-LOGFULL rt43b" in l:
            logfull+=1
            m=re.search(r"rt43bview=held(\d+)/live(\d+)",l)
            if m: viewheld=max(viewheld,int(m.group(1)))
            m=re.search(r"rt43bmat=(\d+)/fail(\d+)",l)
            if not m: fails.append("GS-LOGFULL sem rt43bmat")
            else:
                mat=max(mat,int(m.group(1)))
                if int(m.group(2)): fails.append(f"rt43bmat fail={m.group(2)} (mat_fail!=0)")
    if not win: fails.append("sem janela >=900 direct>0")
    if not combate: fails.append("sem janela de combate draw>0 >=900")
    if not logfull: fails.append("sem GS-LOGFULL rt43b")
    if not mat: fails.append("rt43bmat=0")
    if not viewheld: fails.append("rt43bview held=0")
    print(f"janelas={win} combate={combate} congelada={congelada} menu={menu} "
          f"direct_win_max={direct_max} barrier_min={barrier_min} logfull={logfull} "
          f"rt43bmat={mat} rt43bview_held={viewheld} "
          f"recap_attempt_total={attempt_total} recap_ok_total={recap_total}")
    if fails:
        print("RT43B LOG GATE: FALHOU")
        for x in fails: print("-",x)
        return 1
    print("RT43B LOG GATE: OK (por janela snapc+recap_ok>0 congelada recap_ok>0 "
          "liveexp=0 snapd=0 barrier>0 mat_fail=0; tela decide)")
    return 0
if __name__=="__main__": sys.exit(main())
