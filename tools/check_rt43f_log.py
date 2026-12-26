#!/usr/bin/env python3
"""Gate rt43f por janela (base rt43e 182c615). Labels rt43f.

GPT: removido drawing_phase && externo; chamador completo
gpu_rt43f_caller_decide cobre dois estados. false_ok=
snapshot normal aceito (cb_ok+snap_state27==1, contador
explicito), true_ok=recaptura aceita idem. Protecoes em
drawing=true: held mesma chave, sem GIF novo, vsync
avancou, DISPFB estavel, Held idade>=4 ou Live; falha =
sem captura, parcial nunca (snapd=0).
disp/swap/corr FORA do contrato do gate: DISPFB nunca
transiciona no combate (log rt42d disp0), exigir seria
contrato impossivel; ficam telemetria cumulativa apenas.

Por janela GS-PRESENT presents>=900 direct_win>0:
- attempt_win<=ok_win e menu_attempt_win<=menu_ok_win;
- barrier_blit_count>0, snapd janela=0, liveexp=0 combate;
- combate snapc+recap_ok>0, newc+recap_ok>0;
- menu congelado (draw>0, snapc=0): menu_recap_attempt>0,
  menu_recap_ok>0, attempt==ok na janela, liveexp=0;
- agewin>12 sem menu_recap_ok reprova; exige >=1 janela
  menu congelado (prova do gatilho, nao so combate);
- cumulativo ok<=attempt, menu_ok<=menu_attempt.
Toda GS-LOGFULL rt43fmat fail=0, mat>0, view held>0,
sem morte. Tela do Joao decide pisca."""
import re, sys

def f(l): return dict(re.findall(r"([A-Za-z0-9_]+)=([^\s]+)", l))
def n(d,k):
    try: return int(str(d.get(k,0)).split("/")[0])
    except Exception: return 0

def main():
    if len(sys.argv)<2: print(__doc__); return 2
    t=open(sys.argv[1],errors="replace").read(); fails=[]
    for s in ("GS-PRESENT rt43f","GS-LOGFULL rt43f","GS-WATCHDOG rt32 heartbeat_armed"):
        if s not in t: fails.append(f"sem {s}")
    if not re.search(r"GS-RT43F barrier_blit_cum=\d+ mode=fragments",t):
        fails.append("sem GS-RT43F barrier_blit_cum mode=fragments")
    for s in ("GS-PRESENT rt43e","GS-LOGFULL rt43e","GS-RT43E ",
              "GS-PRESENT rt43d","GS-LOGFULL rt43d","GS-RT43D ",
              "GS-PRESENT rt43 ","GS-LOGFULL rt43 ","GS-RT43 ",
              "GS-PRESENT rt43b","GS-LOGFULL rt43b","GS-RT43B ",
              "GS-PRESENT rt43c","GS-LOGFULL rt43c","GS-RT43C "):
        if s in t: fails.append(f"label {s}presente (build anterior, nao rt43f)")
    for d in ("worker_stall_dead","producer_stall_dead","stream_dead","present_exception"):
        if d in t: fails.append(d)
    win=combate=congelada=menu=0; direct_max=0; barrier_min=None
    viewheld=mat=0; logfull=0; recap_total=attempt_total=0
    for l in t.splitlines():
        if "GS-PRESENT rt43f" in l:
            d=f(l); pres=n(d,"presents")
            if pres<900 or n(d,"direct_win")<=0: continue
            win+=1; direct_max=max(direct_max,n(d,"direct_win"))
            bc=n(d,"barrier_blit_count")
            barrier_min=bc if barrier_min is None else min(barrier_min,bc)
            if bc<=0: fails.append(f"janela presents={pres} barrier_blit_count={bc}")
            m=re.search(r"rt23=draw(\d+)/complete(\d+)",l); draw=int(m.group(1)) if m else 0
            m=re.search(r"rt43fwin=snapc(\d+)/snapd(\d+)/newc(\d+)",l)
            if not m:
                fails.append(f"janela presents={pres} sem rt43fwin"); continue
            snapc,snapd,newc=[int(x) for x in m.groups()]
            m=re.search(r"rt43f=recap_attempt(\d+)/recap_ok(\d+)/menu_recap_attempt(\d+)/menu_recap_ok(\d+)/liveexp(\d+)/agewin(\d+) rt43fwin2=recap_attempt(\d+)/recap_ok(\d+)/menu_recap_attempt(\d+)/menu_recap_ok(\d+)/liveexp(\d+)",l)
            if not m:
                fails.append(f"janela presents={pres} sem rt43f recap_attempt/recap_ok/liveexp/agewin"); continue
            att_cum,ok_cum,matt_cum,mok_cum,_,agewin,attempt,recap,matt,mok,liveexp=[int(x) for x in m.groups()]
            recap_total=max(recap_total,ok_cum)
            attempt_total=max(attempt_total,att_cum)
            if ok_cum>att_cum:
                fails.append(f"janela presents={pres} recap_ok_cum={ok_cum}>attempt_cum={att_cum}")
            if mok_cum>matt_cum:
                fails.append(f"janela presents={pres} menu_recap_ok_cum={mok_cum}>menu_attempt_cum={matt_cum}")
            if matt>mok:
                fails.append(f"janela presents={pres} menu_attempt_win={matt}>menu_ok_win={mok} ({matt-mok} recaptura(s) de menu recusada(s))")
            if attempt>recap:
                fails.append(f"janela presents={pres} attempt_win={attempt}>ok_win={recap} "
                             f"({attempt-recap} recaptura(s) recusada(s) na janela)")
            ms=re.search(r"rt43fstate=false_ok(\d+)/true_ok(\d+)",l)
            if not ms: fails.append(f"janela presents={pres} sem rt43fstate false_ok/true_ok"); continue
            false_ok,true_ok=[int(x) for x in ms.groups()]
            if true_ok!=mok: fails.append(f"janela presents={pres} true_ok={true_ok}!=menu_ok={mok}")
            if false_ok!=newc: fails.append(f"janela presents={pres} false_ok={false_ok}!=newc={newc}")
            if snapd: fails.append(f"janela presents={pres} snapd={snapd} (captura parcial)")
            if agewin>12 and not mok:
                fails.append(f"janela presents={pres} agewin={agewin}>12 sem menu_recap_ok")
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
                    if not true_ok: fails.append(f"menu congelado presents={pres} true_ok=0 (estado drawing=true sem captura protegida)")
                    if not matt:
                        fails.append(f"menu congelado presents={pres} draw={draw} menu_recap_attempt=0 (gatilho menu sem desenho nao disparou)")
                    if not mok:
                        fails.append(f"menu congelado presents={pres} draw={draw} menu_recap_ok=0 menu_attempt={matt} (captura nao aceita/held nao renovado)")
            else: menu+=1
        if "GS-LOGFULL rt43f" in l:
            logfull+=1
            m=re.search(r"rt43fview=held(\d+)/live(\d+)",l)
            if m: viewheld=max(viewheld,int(m.group(1)))
            m=re.search(r"rt43fmat=(\d+)/fail(\d+)",l)
            if not m: fails.append("GS-LOGFULL sem rt43fmat")
            else:
                mat=max(mat,int(m.group(1)))
                if int(m.group(2)): fails.append(f"rt43fmat fail={m.group(2)} (mat_fail!=0)")
    if not win: fails.append("sem janela >=900 direct>0")
    if not combate: fails.append("sem janela de combate draw>0 >=900")
    if not congelada: fails.append("sem janela menu congelado draw>0 snapc=0 >=900 (gatilho menu nao provado)")
    if not logfull: fails.append("sem GS-LOGFULL rt43f")
    if not mat: fails.append("rt43fmat=0")
    if not viewheld: fails.append("rt43fview held=0")
    print(f"janelas={win} combate={combate} congelada={congelada} menu={menu} "
          f"direct_win_max={direct_max} barrier_min={barrier_min} logfull={logfull} "
          f"rt43fmat={mat} rt43fview_held={viewheld} "
          f"recap_attempt_total={attempt_total} recap_ok_total={recap_total}")
    if fails:
        print("RT43F LOG GATE: FALHOU")
        for x in fails: print("-",x)
        return 1
    print("RT43F LOG GATE: OK (menu congelado menu_recap_attempt=menu_recap_ok>0 "
          "attempt<=ok liveexp=0 snapd=0 barrier>0 mat_fail=0 disp/swap/corr fora do contrato; tela decide)")
    return 0
if __name__=="__main__": sys.exit(main())
