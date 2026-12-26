#!/usr/bin/env python3
"""Gate objetivo do log rt35 (pisca: GPU LIGADA desenhando,
direct present DESLIGADO forcado, apresentacao scanout CPU
via materialize; Joao rt33 sink OFF pisca sumiu, rt34 GPU
on shelf pisca VOLTOU -- guillotine morto. Separa desenho
GPU de apresentacao direct; atlas shelf/held/HUD/grace
intocados, correcao NAO declarada sem tela do Joao).

Uso: check_rt35_log.py LOG [--min-present 900]
Prova do experimento (falha nomeada se nao):
- labels GS-PRESENT rt35 + GS-LOGFULL rt35 + heartbeat
  armado (label real GS-WATCHDOG rt32 heartbeat_armed);
- janela >= min-present existe;
- direct_win=0 e cum direct=0 e attempt=0 em toda janela
  >= min-present, rt35 directoff>0 (direct foi pulado);
- GPU desenhando: LOGFULL submits>0, tris>0, rb_kb>0
  (materialize/readback p/ scanout), ready=1 dead=0,
  cum direct=0;
- snaplive<=2 (snapblack exibido live = pisca nomeado).
Pacing so reportado: materialize todo present custa
seed/rb/merge, diagnostico nao e build de fps.
Nao substitui a tela do Joao.
"""
import re
import sys


def fields(line):
    return dict(re.findall(r"([A-Za-z0-9_]+)=([^\s]+)", line))


def num(d, k, default=0):
    try:
        return int(str(d.get(k, default)).split("/")[0])
    except ValueError:
        return default


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    path = sys.argv[1]
    min_present = 900
    if "--min-present" in sys.argv:
        min_present = int(sys.argv[sys.argv.index("--min-present") + 1])
    text = open(path, errors="replace").read()
    fails = []
    if "GS-LOGFULL rt35" not in text:
        fails.append("sem GS-LOGFULL rt35")
    if "GS-PRESENT rt35" not in text:
        fails.append("sem GS-PRESENT rt35")
    if "GS-WATCHDOG rt32 heartbeat_armed" not in text:
        fails.append("sem heartbeat_armed (cobertura nao provada)")
    for dead in ("worker_stall_dead", "producer_stall_dead",
                 "queue_lock_stall_dead", "stream_dead",
                 "present_exception", "worker_thread_exception",
                 "watchdog_thread_exception", "worker_exception"):
        if dead in text:
            fails.append(f"{dead} nomeado no log (stall/morte nomeada)")

    windows = 0
    gpu_windows = 0
    pacing = []
    snaplive_total = 0
    directoff_max = 0
    for line in text.splitlines():
        if "GS-PRESENT rt35" in line:
            d = fields(line)
            total = num(d, "presents")
            if total < min_present:
                continue
            windows += 1
            if num(d, "direct_win"):
                fails.append(
                    f"present {total}: direct_win={d.get('direct_win')} "
                    "(direct nao desligado)")
            if num(d, "direct"):  # cum direct=N
                fails.append(
                    f"present {total}: cum direct={d.get('direct')}")
            if num(d, "attempt"):
                fails.append(
                    f"present {total}: attempt={d.get('attempt')} "
                    "(direct tentado)")
            m = re.search(r"rt35=grace\d+/graceinv\d+/directoff(\d+)",
                          line)
            if not m:
                fails.append(
                    f"present {total}: sem contador rt35 directoff")
            else:
                directoff_max = max(directoff_max, int(m.group(1)))
                if int(m.group(1)) == 0:
                    fails.append(
                        f"present {total}: directoff=0 "
                        "(skip nao contado)")
            pm = re.search(r"pacing_ms avg=(\d+) max=(\d+)", line)
            if pm:
                pacing.append((int(pm.group(1)), int(pm.group(2))))
        if "GS-LOGFULL rt35" in line:
            d = fields(line)
            total = int(d.get("presents", "0/0").split("/")[-1])
            if total < min_present:
                continue
            gpu_windows += 1
            if num(d, "submits") == 0 or num(d, "tris") == 0:
                fails.append(
                    f"present {total}: GPU sem desenho "
                    f"submits={d.get('submits')} tris={d.get('tris')}")
            if num(d, "rb_kb") == 0:
                fails.append(
                    f"present {total}: rb_kb=0 (materialize/"
                    "readback p/ scanout nao provado)")
            if num(d, "cum"):
                fails.append(
                    f"present {total}: LOGFULL cum direct="
                    f"{d.get('cum')}")
            if "ready=1" not in line or "dead=0" not in line:
                fails.append(
                    f"present {total}: sink nao ready/vivo")
            sm = re.search(r"rt35snap_win=held(\d+)/live(\d+)", line)
            if not sm:
                fails.append(
                    f"present {total}: sem rt35snap_win")
            else:
                snaplive_total += int(sm.group(2))
                if int(sm.group(2)) > 2:
                    fails.append(
                        f"present {total}: snaplive={sm.group(2)} "
                        "(snapblack live = pisca)")
    if windows == 0:
        fails.append(f"nenhuma janela GS-PRESENT >= {min_present}")
    if gpu_windows == 0:
        fails.append(f"nenhuma janela GS-LOGFULL >= {min_present}")
    print(f"janelas>={min_present}: present={windows} "
          f"logfull={gpu_windows} directoff_max={directoff_max} "
          f"snaplive_total={snaplive_total} "
          f"pacing_avg_max={max(pacing) if pacing else None}")
    if fails:
        print("RT35 LOG GATE: FALHOU")
        for f in fails:
            print("-", f)
        return 1
    print(f"RT35 LOG GATE: OK (GPU desenhando, direct 0, "
          f"{windows} janelas >= {min_present}; tela do Joao decide)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
