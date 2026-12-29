#!/usr/bin/env python3
"""Gate rt76 TUDO COMBINADA (id=rt76-tudo-combinada):
A grafico a22ee8a (CTTR MIT pools kept x transiente +
protecao batch + guarda serial, GT4 MIT fence+3 presents,
CTTR snapshot intersecao/word-set) + B quit 4862c00
(CTTR contador SIF sem handler, RECVX wait orfao nomeado,
un5/vcs ideia IOP desacoplado/shutdown/breadcrumb) +
C cutscene a693772 (RECVX anel8/relógio audio/presenter,
un5/vcs ideia census unique+clock, missao2 proxy nomeado),
base rt75 33f8e3a. Sem Eden/GPL/NVDEC.
Combina check() dos gates A/B/C + identidade 5 pontos.
Correcao NAO declarada sem tela/log/gravacao mesma
sessao, mesmo clock/cena. Rejeita logs reais rt74 4csu
e rt73 1qd2."""
import importlib.util, pathlib, re, sys

def _load(name):
    p = pathlib.Path(__file__).with_name(name)
    spec = importlib.util.spec_from_file_location(name[:-3], p)
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m

A = _load("check_rt76_a_log.py")
B = _load("check_rt76_b_log.py")
C = _load("check_rt76_c_log.py")

def check(t):
    fails = []
    for s in ("GS-PRESENT rt76 id=rt76-tudo-combinada",
              "GS-LOGFULL rt76 id=rt76-tudo-combinada",
              "rt76_win=", "rt76sif(", "rt76quit(",
              "rt76wait(", "rt76c=1", "MOVIE-DIRECT "):
        if s not in t:
            fails.append(f"sem {s}")
    if not re.search(r"GS-RT76 id=rt76-tudo-combinada "
                     r"barrier_blit_cum=\d+ mode=fragments", t):
        fails.append("sem GS-RT76 barrier")
    if not re.search(r"GS-RT76 id=rt76-tudo-combinada "
                     r"watchdog=passive_atomic", t):
        fails.append("sem GS-RT76 watchdog")
    if "id=rt75-tudo-combinada" in t:
        fails.append("id rt75 presente (build errada)")
    fails += [f"A: {f}" for f in A.check(t)]
    fails += [f"B: {f}" for f in B.check(t)]
    fails += [f"C: {f}" for f in C.check(t)]
    return fails

GOOD = "\n".join([
    A.SYNTH.replace("GS-LOGFULL rt75", "GS-LOGFULL rt76")
           .replace("GS-RT75", "GS-RT76"),
    B.GOOD.replace("GS-RT75", "GS-RT76"), C.GOOD,
    "[ 3.0][GS] GS-PRESENT rt76 id=rt76-tudo-combinada "
    "win presents=960 direct_win=30",
    "[ 3.1][GS] GS-RT76 id=rt76-tudo-combinada "
    "barrier_blit_cum=1 mode=fragments",
    "[ 3.2][GS] GS-RT76 id=rt76-tudo-combinada "
    "watchdog=passive_atomic stage=off queue_trylock=off",
    "[ 3.3][GS] MOVIE-DIRECT present ready: ring8",
])

def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    if "--selftest" in sys.argv:
        f = check(GOOD)
        assert not f, f
        assert check(GOOD.replace("id=rt76-tudo-combinada",
                                  "id=rt75-tudo-combinada"))
        assert check("")
        print("check_rt76_tudo_log selftest OK")
        return 0
    if not args:
        print(__doc__); return 2
    t = open(args[0], errors="replace").read()
    fails = check(t)
    for f in fails:
        print("FAIL", f)
    print("check_rt76_tudo:", "OK" if not fails else "REPROVADO")
    return 0 if not fails else 1

if __name__ == "__main__":
    sys.exit(main())
