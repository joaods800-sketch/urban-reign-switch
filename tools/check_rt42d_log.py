#!/usr/bin/env python3
"""Gate rt42d por janela (base rt42c a813dca; so gate/
instrumentacao, sem atlas HUD barrier ABA). Labels rt42d.

Por janela GS-PRESENT presents>=900 direct_win>0:
- barrier_blit_count>0, agemax<=12, snapd janela=0;
- combate (rt23 draw>0): rt42dwin disp/swap/corr/snapc/newc
  todos >0 na janela (newc novo na janela); draw>0 com
  newc=0 reprova nomeado;
- menu (draw=0, key delta=0) e transicao (draw=0, key
  delta>0): contados a parte, sem exigir newc (sem desenho
  nao ha captura nova esperada), mas barrier/agemax/snapd
  valem igual.
Toda GS-LOGFULL rt42dmat fail=0, cumulativo mat>0,
rt42dview held>0, sem morte. Tela do Joao decide pisca."""
import re, sys

def f(l): return dict(re.findall(r"([A-Za-z0-9_]+)=([^\s]+)", l))
def n(d,k):
    try: return int(str(d.get(k,0)).split("/")[0])
    except Exception: return 0

def main():
    if len(sys.argv)<2: print(__doc__); return 2
    t=open(sys.argv[1],errors="replace").read(); fails=[]
    for s in ("GS-PRESENT rt42d","GS-LOGFULL rt42d","GS-WATCHDOG rt32 heartbeat_armed"):
        if s not in t: fails.append(f"sem {s}")
    if not re.search(r"GS-RT42D barrier_blit_cum=\d+ mode=fragments",t):
        fails.append("sem GS-RT42D barrier_blit_cum mode=fragments")
    for s in ("GS-PRESENT rt42c","GS-LOGFULL rt42c","GS-RT42C"):
        if s in t: fails.append(f"label {s} presente (build rt42c, nao rt42d)")
    for d in ("worker_stall_dead","producer_stall_dead","stream_dead","present_exception"):
        if d in t: fails.append(d)
    win=combate=menu=transicao=0; direct_max=0; barrier_min=None
    viewheld=mat=matfail=0; logfull=0; prev_key=None
    for l in t.splitlines():
        if "GS-PRESENT rt42d" in l:
            d=f(l); pres=n(d,"presents")
            m=re.search(r"rt42dtrans=mode(\d+)/key(\d+)/cand(\d+)",l)
            key=int(m.group(2)) if m else 0
            key_delta=0 if prev_key is None else key-prev_key
            prev_key=key
            if pres<900 or n(d,"direct_win")<=0: continue
            win+=1; direct_max=max(direct_max,n(d,"direct_win"))
            bc=n(d,"barrier_blit_count")
            barrier_min=bc if barrier_min is None else min(barrier_min,bc)
            if bc<=0: fails.append(f"janela presents={pres} barrier_blit_count={bc}")
            m=re.search(r"rt23=draw(\d+)/complete(\d+)",l); draw=int(m.group(1)) if m else 0
            m=re.search(r"rt42dswap=disp\d+/swap\d+/corr\d+/snapc\d+/snapd\d+/new\d+/newc\d+/agemax(\d+)",l)
            agemax=int(m.group(1)) if m else 999
            if agemax>12: fails.append(f"janela presents={pres} agemax={agemax}>12")
            m=re.search(r"rt42dwin=disp(\d+)/swap(\d+)/corr(\d+)/snapc(\d+)/snapd(\d+)/newc(\d+)",l)
            if not m:
                fails.append(f"janela presents={pres} sem rt42dwin (delta nao provado)"); continue
            disp,swap,corr,snapc,snapd,newc=[int(x) for x in m.groups()]
            if snapd: fails.append(f"janela presents={pres} snapd={snapd} (captura parcial)")
            if draw>0:
                combate+=1
                for nome,v in (("disp",disp),("swap",swap),("corr",corr),("snapc",snapc)):
                    if not v: fails.append(f"combate presents={pres} draw={draw} {nome}=0 na janela")
                if not newc: fails.append(f"combate presents={pres} draw={draw} newc=0 (sem captura nova na janela)")
            elif key_delta>0: transicao+=1
            else: menu+=1
        if "GS-LOGFULL rt42d" in l:
            logfull+=1
            m=re.search(r"rt42dview=held(\d+)/live(\d+)",l)
            if m: viewheld=max(viewheld,int(m.group(1)))
            m=re.search(r"rt42dmat=(\d+)/fail(\d+)",l)
            if not m: fails.append("GS-LOGFULL sem rt42dmat")
            else:
                mat=max(mat,int(m.group(1))); matfail=max(matfail,int(m.group(2)))
                if int(m.group(2)): fails.append(f"rt42dmat fail={m.group(2)} (mat_fail!=0)")
    if not win: fails.append("sem janela >=900 direct>0")
    if not combate: fails.append("sem janela de combate draw>0 >=900")
    if not logfull: fails.append("sem GS-LOGFULL rt42d")
    if not mat: fails.append("rt42dmat=0")
    if not viewheld: fails.append("rt42dview held=0")
    print(f"janelas={win} combate={combate} menu={menu} transicao={transicao} "
          f"direct_win_max={direct_max} barrier_min={barrier_min} logfull={logfull} "
          f"rt42dmat={mat}/fail{matfail} rt42dview_held={viewheld}")
    if fails:
        print("RT42D LOG GATE: FALHOU")
        for x in fails: print("-",x)
        return 1
    print("RT42D LOG GATE: OK (por janela combate disp/swap/corr/snapc/newc>0 "
          "agemax<=12 snapd=0 barrier>0 mat_fail=0; tela decide)")
    return 0
if __name__=="__main__": sys.exit(main())
