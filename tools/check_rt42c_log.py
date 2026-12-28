#!/usr/bin/env python3
"""Gate rt42c (experimento isolado sobre rt41 d089825; gate
rt41 intacto na branch dele): GPU+direct ON, fonte unica
SnapshotLive. Unica mudanca de logica vs rt41: barrier
pre-blit direct DkBarrier_Full -> DkBarrier_Fragments,
mesmas invalidate flags (docs/AUDITORIA-DEKO3D-VCSNX.md).

Semantica Held alinhada (doc = implementacao = gate): o MODO
Held nunca e selecionado (gpu_rt39_single_source_mode sempre
SnapshotLive); rt42cview=held conta a IMAGEM held exibida via
snapshot aceito (rt36), nao presents em modo Held. Materialize
roda antes de todo direct (SnapshotLive e nao-Held, rt37).

Prova por janela (nao so presenca global no log):
- linha GS-RT42C barrier_blit_cum mode=fragments presente
  (a barrier que executou e a Fragments, nao a Full);
- toda janela GS-PRESENT com presents>=900 e direct_win>0 tem
  barrier_blit_count>0 (barrier pre-blit executou na janela);
- toda linha GS-LOGFULL tem rt42cmat fail=0 (mat_fail=0) e o
  cumulativo final rt42cmat>0 (materialize provado);
- rt42cview held>0 final, labels rt42c, sem morte nomeada;
- rt42cswap: disp>0, swap>0, corr>0 (DISPFB mudou no present
  do drawing->complete ou no anterior), snapc>0, snapd=0,
  new>0, newc>0 (captura nova concluida em fase completa),
  agemax<=12 (teto guard kGpuHeldGuardMaxAge).
  Alternancia Held/Snapshot esperada, nao gateia.
Tela do Joao decide pisca; correcao nao declarada."""
import re, sys

def f(l):
    return dict(re.findall(r"([A-Za-z0-9_]+)=([^\s]+)", l))

def n(d, k):
    try:
        return int(str(d.get(k, 0)).split("/")[0])
    except Exception:
        return 0

def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    t = open(sys.argv[1], errors="replace").read()
    fails = []
    for s in ("GS-PRESENT rt42c", "GS-LOGFULL rt42c",
              "GS-WATCHDOG rt32 heartbeat_armed"):
        if s not in t:
            fails.append(f"sem {s}")
    if not re.search(r"GS-RT42C barrier_blit_cum=\d+ mode=fragments", t):
        fails.append("sem GS-RT42C barrier_blit_cum mode=fragments "
                     "(barrier Fragments nao provada)")
    for s in ("GS-PRESENT rt42b", "GS-LOGFULL rt42b", "GS-RT42B", "GS-PRESENT rt41"):
        if s in t:
            fails.append(f"label {s} presente (build rt41, nao rt42c)")
    for d in ("worker_stall_dead", "producer_stall_dead",
              "stream_dead", "present_exception"):
        if d in t:
            fails.append(d)
    win = direct_win_max = 0
    swap=disp=corr=snapc=snapd=new=newc=agemax=0
    barrier_min = None
    barrier_windows = 0
    viewheld = snaplive = trans = 0
    mat = matfail_max = logfull = 0
    for l in t.splitlines():
        if "GS-PRESENT rt42c" in l:
            d = f(l)
            if n(d, "presents") >= 900:
                win += 1
                direct_win_max = max(direct_win_max, n(d, "direct_win"))
                if n(d, "direct_win") > 0:
                    barrier_windows += 1
                    bc = n(d, "barrier_blit_count")
                    barrier_min = bc if barrier_min is None else min(barrier_min, bc)
                    if bc <= 0:
                        fails.append(
                            f"janela presents={n(d,'presents')} direct_win="
                            f"{n(d,'direct_win')} barrier_blit_count={bc} "
                            "(barrier nao provada na janela)")
            m = re.search(r"rt42cswap=disp(\d+)/swap(\d+)/corr(\d+)/snapc(\d+)/snapd(\d+)/new(\d+)/newc(\d+)/agemax(\d+)", l)
            if m:
                disp,swap,corr,snapc,snapd,new,newc,agemax = [max(a,int(b)) for a,b in zip((disp,swap,corr,snapc,snapd,new,newc,agemax),m.groups())]
            m = re.search(r"rt42ctrans=mode(\d+)/key(\d+)/cand(\d+)", l)
            if m:
                trans = max(trans, int(m.group(1)))
        if "GS-LOGFULL rt42c" in l:
            logfull += 1
            m = re.search(r"rt42cview=held(\d+)/live(\d+)", l)
            if m:
                viewheld = max(viewheld, int(m.group(1)))
            m = re.search(r"rt42csnap_win=held\d+/live(\d+)", l)
            if m:
                snaplive = max(snaplive, int(m.group(1)))
            m = re.search(r"rt42cmat=(\d+)/fail(\d+)", l)
            if not m:
                fails.append("GS-LOGFULL sem rt42cmat (materialize nao provado)")
            else:
                mat = max(mat, int(m.group(1)))
                matfail_max = max(matfail_max, int(m.group(2)))
                if int(m.group(2)) != 0:
                    fails.append(f"rt42cmat fail={m.group(2)} (mat_fail!=0)")
    if not win:
        fails.append("sem janela >=900")
    if not barrier_windows:
        fails.append("nenhuma janela >=900 com direct_win>0")
    if not logfull:
        fails.append("sem GS-LOGFULL rt42c")
    if not mat:
        fails.append("rt42cmat=0 (materialize nao provado)")
    if not disp: fails.append("disp=0 (transicao DISPFB nao provada)")
    if not swap: fails.append("rt42cswap swap=0 (transicao drawing->complete nao provada)")
    if not corr: fails.append("corr=0 (DISPFB nao correlacionado ao drawing->complete)")
    if not snapc: fails.append("snapc=0 (SnapshotLive fase completa nao provado)")
    if snapd: fails.append(f"snapd={snapd} (SnapshotLive em desenho, captura parcial)")
    if not new: fails.append("new=0 (sem capturas novas)")
    if not newc: fails.append("newc=0 (sem captura nova concluida em fase completa)")
    if agemax > 12: fails.append(f"agemax={agemax}>12 (held velho demais, teto guard)")
    if not viewheld:
        fails.append("rt42cview held=0 (imagem held nunca exibida)")
    # rt42c: alternancia Held/Snapshot e snaplive altos sao
    # esperados (captura so fase completa); nao gateiam.
    print(f"janelas={win} direct_win_max={direct_win_max} "
          f"barrier_windows={barrier_windows} barrier_blit_count_min={barrier_min} "
          f"logfull={logfull} rt42cmat={mat}/fail{matfail_max} "
          f"rt42cview_held={viewheld} snaplive_win_max={snaplive} "
          f"rt42ctrans_mode={trans} rt42cswap=disp{disp}/swap{swap}/corr{corr}/snapc{snapc}/snapd{snapd}/new{new}/newc{newc}/agemax{agemax}")
    if fails:
        print("RT42C LOG GATE: FALHOU")
        for x in fails:
            print("-", x)
        return 1
    print("RT42C LOG GATE: OK (barrier>0 por janela direct, mat_fail=0, "
          "fonte unica SnapshotLive exibindo held; tela decide)")
    return 0

if __name__ == "__main__":
    sys.exit(main())
