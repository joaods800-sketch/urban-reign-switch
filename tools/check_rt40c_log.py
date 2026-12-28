#!/usr/bin/env python3
"""Gate rt40c (correcoes GPT sobre rt40b, sem logica nova de
apresentacao): GPU+direct ON, fonte unica SnapshotLive.

Semantica Held alinhada (doc = implementacao = gate): o MODO
Held nunca e selecionado (gpu_rt39_single_source_mode sempre
SnapshotLive); rt40cview=held conta a IMAGEM held exibida via
snapshot aceito (rt36), nao presents em modo Held. Materialize
roda antes de todo direct (SnapshotLive e nao-Held, rt37).

Prova por janela (nao so presenca global no log):
- toda janela GS-PRESENT com presents>=900 e direct_win>0 tem
  barrier_blit_count>0 (barrier pre-blit executou na janela);
- toda linha GS-LOGFULL tem rt40cmat fail=0 (mat_fail=0) e o
  cumulativo final rt40cmat>0 (materialize provado);
- rt40ctrans mode=0 (fonte unica), rt40cview held>0 final,
  snaplive_win<=2, labels rt40c, sem morte nomeada.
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
    for s in ("GS-PRESENT rt40c", "GS-LOGFULL rt40c",
              "GS-WATCHDOG rt32 heartbeat_armed"):
        if s not in t:
            fails.append(f"sem {s}")
    for d in ("worker_stall_dead", "producer_stall_dead",
              "stream_dead", "present_exception"):
        if d in t:
            fails.append(d)
    win = direct_win_max = 0
    barrier_min = None
    barrier_windows = 0
    viewheld = snaplive = trans = 0
    mat = matfail_max = logfull = 0
    for l in t.splitlines():
        if "GS-PRESENT rt40c" in l:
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
            m = re.search(r"rt40ctrans=mode(\d+)/key(\d+)/cand(\d+)", l)
            if m:
                trans = max(trans, int(m.group(1)))
        if "GS-LOGFULL rt40c" in l:
            logfull += 1
            m = re.search(r"rt40cview=held(\d+)/live(\d+)", l)
            if m:
                viewheld = max(viewheld, int(m.group(1)))
            m = re.search(r"rt40csnap_win=held\d+/live(\d+)", l)
            if m:
                snaplive = max(snaplive, int(m.group(1)))
            m = re.search(r"rt40cmat=(\d+)/fail(\d+)", l)
            if not m:
                fails.append("GS-LOGFULL sem rt40cmat (materialize nao provado)")
            else:
                mat = max(mat, int(m.group(1)))
                matfail_max = max(matfail_max, int(m.group(2)))
                if int(m.group(2)) != 0:
                    fails.append(f"rt40cmat fail={m.group(2)} (mat_fail!=0)")
    if not win:
        fails.append("sem janela >=900")
    if not barrier_windows:
        fails.append("nenhuma janela >=900 com direct_win>0")
    if not logfull:
        fails.append("sem GS-LOGFULL rt40c")
    if not mat:
        fails.append("rt40cmat=0 (materialize nao provado)")
    if not viewheld:
        fails.append("rt40cview held=0 (imagem held nunca exibida)")
    if trans:
        fails.append(f"rt40ctrans mode={trans} (fonte nao unica)")
    if snaplive > 2:
        fails.append(f"snaplive_win={snaplive}>2")
    print(f"janelas={win} direct_win_max={direct_win_max} "
          f"barrier_windows={barrier_windows} barrier_blit_count_min={barrier_min} "
          f"logfull={logfull} rt40cmat={mat}/fail{matfail_max} "
          f"rt40cview_held={viewheld} snaplive_win_max={snaplive} "
          f"rt40ctrans_mode={trans}")
    if fails:
        print("RT40C LOG GATE: FALHOU")
        for x in fails:
            print("-", x)
        return 1
    print("RT40C LOG GATE: OK (barrier>0 por janela direct, mat_fail=0, "
          "fonte unica SnapshotLive exibindo held; tela decide)")
    return 0

if __name__ == "__main__":
    sys.exit(main())
