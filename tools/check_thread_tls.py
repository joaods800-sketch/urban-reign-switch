#!/usr/bin/env python3
"""Invariante rt24c: toda thread worker do projeto inicializa o
TLS do Switch (TPIDR_EL0 nasce 0 no libnx; primeiro acesso
thread_local/errno = data abort silencioso, sem log). Worker GS
e acquire ja inicializam; este check falha se alguma entrada de
thread conhecida nao inicializar na primeira linha util.
BandPool e excecao documentada (sem thread_local por desenho,
src/gs/band_pool.hpp) e nao entra aqui.
Uso: python3 tools/check_thread_tls.py [raiz]  (rc 0 = ok)"""
import pathlib
import re
import sys

ROOT = pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else ".")
ENTRIES = [
    ("recomp/runtime/ps2xRuntime/src/lib/gs/gs_threaded_backend.cpp",
     "WorkerLoop"),
    ("recomp/runtime/ps2xRuntime/src/lib/gs/gs_threaded_backend.cpp",
     "WatchdogLoop"),
    ("recomp/runtime/ps2xRuntime/src/lib/ps2_switch_present.cpp",
     "acquireWorkerMain"),
]


def body_of(text, name):
    m = re.search(r"\b" + re.escape(name) + r"\s*\([^)]*\)\s*\{", text)
    if not m:
        return None
    depth, i = 1, m.end()
    while i < len(text) and depth:
        depth += {"{": 1, "}": -1}.get(text[i], 0)
        i += 1
    return text[m.end():i]


def main():
    bad = 0
    for rel, name in ENTRIES:
        text = (ROOT / rel).read_text(errors="ignore")
        body = body_of(text, name)
        if body is None:
            print(f"FAIL {name}: entrada nao encontrada em {rel}")
            bad += 1
            continue
        # primeira chamada initWorkerThreadTls tem que vir antes de
        # qualquer sleep/log/alloc conhecido no corpo
        init = body.find("initWorkerThreadTls")
        hazards = [body.find(h) for h in
                   ("sleep_for", "log::write", "fprintf", "snprintf",
                    "steady_clock::now", "lock_guard", "unique_lock")]
        hazards = [h for h in hazards if h >= 0]
        first_hazard = min(hazards) if hazards else len(body)
        if init < 0 or init > first_hazard:
            print(f"FAIL {name}: sem initWorkerThreadTls antes do "
                  f"primeiro uso de libc/libstdc++ ({rel})")
            bad += 1
        else:
            print(f"ok {name}: TLS init antes do primeiro hazard")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
