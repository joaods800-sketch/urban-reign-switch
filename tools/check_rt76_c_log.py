#!/usr/bin/env python3
"""Gate rt76 frente C (cutscene/unique/missao2), base rt75
33f8e3a. RECVX MIT (anel 8 YUV, relogio audio, presenter
direto) + un5/vcs GPL so ideia (decode adiantado, census
unique com clock) + CTTR MIT census. Decoder MIT nosso.
Exige: id=rt76-tudo-combinada (5 pontos, sem id rt75),
census MOVIE-DIRECT rt76c ring=8 serve=1 why=serving
pushed>=pres>0 closes=1 prove_at>=5 audio_notes>0 ou
clock=audio (produtor ligado; mono sem nota reprova),
unique_fps>=3 em >=3 linhas com rt76c(cpu_mhz>0 win_unique
win_repeat maxgap) -- so quadro novo, combate; missao2
rt76c(cd_max cd_files cd_req missao2=exercised_proxy)
cd_req>=200 (abertura 4csu cd=64; proxy nomeado, tela
manda) -- not_exercised reprova entrega completa; audio
ready=1 coherent=1 peak_win regime. Rejeita logs reais
rt74 4csu e rt73 1qd2. Serve/correcao NAO declarados sem
tela/log/gravacao mesma sessao do Joao.
"""
import re
import sys

MOVIE = re.compile(
    r"MOVIE-DIRECT .*serve=(\d) proven=(\d).*occ=(\d+)/8 "
    r"pushed=(\d+) pres=(\d+) rep=(\d+).*clock=(\w+).*"
    r"closes=(\d) .*why=(\S+) .*prove_at=(-?\d+) .*"
    r"frame_age_ms=(-?\d+) rt75c=1 rt76c=1 ring=8 "
    r"ahead_max=(\d+) audio_notes=(\d+)")
UNIQUE = re.compile(
    r"GS-RT76 id=rt76-tudo-combinada presented_fps=(\d+) "
    r"unique_fps=(\d+) presented_total=(\d+) unique_total=(\d+) "
    r"repeat_total=(\d+) window_ms=500 rt76c\(cpu_mhz=(\d+) "
    r"win_pres=(\d+) win_unique=(\d+) win_repeat=(\d+) "
    r"maxgap_ms=(\d+) meangap_ms=(\d+)\)")
CD = re.compile(
    r"rt76c\(cd_max=(\d+) cd_files=(\d+) cd_req=(\d+) "
    r"missao2=(\w+)\)")


def check(t):
    fails = []
    for s in ("GS-PRESENT rt76 id=rt76-tudo-combinada",
              "GS-LOGFULL rt76 id=rt76-tudo-combinada",
              "GS-RT76 id=rt76-tudo-combinada watchdog=",
              "GS-RT76 id=rt76-tudo-combinada barrier_blit_cum="):
        if s not in t:
            fails.append(f"sem {s}")
    if "id=rt75-tudo-combinada" in t or "GS-RT75" in t:
        fails.append("label rt75 presente")
    movies = [MOVIE.search(l) for l in t.splitlines()
              if "MOVIE-DIRECT shadow=" in l]
    movies = [m.groups() for m in movies if m]
    if not movies:
        fails.append("sem census MOVIE-DIRECT rt76c ring=8")
    else:
        (serve, proven, occ, pushed, pres, rep, clock,
         closes, why, prove_at, frame_age, ahead,
         audio_notes) = movies[-1]
        if serve != "1" or why != "serving":
            fails.append(f"serve={serve} why={why} (nao serviu)")
        if proven != "1":
            fails.append("serve sem gate provado")
        if int(pushed) < int(pres) or int(pres) == 0:
            fails.append(f"pushed={pushed} pres={pres}")
        if closes != "1":
            fails.append("closes=0 ring nao fecha")
        if int(prove_at) < 5:
            fails.append(f"prove_at={prove_at}<5")
        if not (0 <= int(frame_age) <= 2000):
            fails.append(f"frame_age_ms={frame_age} servindo")
        if int(audio_notes) == 0 and clock != "audio":
            fails.append("relogio audio sem produtor "
                         "(audio_notes=0 clock!=audio)")
        serving = [(int(m[4]), int(m[3])) for m in movies
                   if m[0] == "1"]
        if len(serving) >= 2 and serving[-1][0] <= serving[0][0]:
            fails.append("pres nao cresceu servindo")
    uniq = [UNIQUE.search(l) for l in t.splitlines()]
    uniq = [m.groups() for m in uniq if m]
    if len(uniq) < 3:
        fails.append(f"unique census rt76c linhas={len(uniq)}<3")
    else:
        good = [u for u in uniq if int(u[1]) >= 3]
        if len(good) < 3:
            fails.append("unique_fps>=3 em <3 linhas (combate)")
        if not any(int(u[5]) > 0 for u in uniq):
            fails.append("cpu_mhz=0 junto do unique (clock cego)")
        for u in uniq:
            if int(u[6]) != int(u[7]) + int(u[8]):
                fails.append("win_pres != win_unique+win_repeat")
                break
    cds = [CD.search(l) for l in t.splitlines()]
    cds = [m.groups() for m in cds if m]
    if not cds:
        fails.append("sem rt76c(cd_max missao2) -- nao exercitada "
                     "nem nomeada")
    else:
        cd_max, cd_files, cd_req, missao2 = cds[-1]
        if missao2 != "exercised_proxy" or int(cd_req) < 200:
            fails.append(f"missao2={missao2} cd_req={cd_req} "
                         "nao-exercitada reprova entrega completa")
        if int(cd_max) == 0 or int(cd_files) == 0:
            fails.append(f"cd_max={cd_max} cd_files={cd_files}")
    hb = [l for l in t.splitlines()
          if "heartbeat" in l and "rt73audio(" in l]
    if not hb:
        fails.append("sem heartbeat rt73audio")
    else:
        if not any(re.search(r"audio ready=1\b", l) for l in hb):
            fails.append("audio ready!=1")
        if not any("coherent=1" in l for l in hb):
            fails.append("audio coherent!=1")
        peaks = [int(m.group(1)) for l in hb for m in
                 [re.search(r"peak_win=(\d+)", l)] if m]
        if not peaks or max(peaks) < 1000:
            fails.append("audio peak_win fora de regime (<1000)")
    return fails


GOOD = (
    "GS-PRESENT rt76 id=rt76-tudo-combinada win presents=930\n"
    "GS-LOGFULL rt76 id=rt76-tudo-combinada win presents=30/930\n"
    "GS-RT76 id=rt76-tudo-combinada watchdog=passive_atomic\n"
    "GS-RT76 id=rt76-tudo-combinada barrier_blit_cum=10 "
    "mode=fragments\n"
    + "GS-RT76 id=rt76-tudo-combinada presented_fps=30 "
      "unique_fps=8 presented_total=930 unique_total=240 "
      "repeat_total=690 window_ms=500 rt76c(cpu_mhz=1020 "
      "win_pres=15 win_unique=4 win_repeat=11 maxgap_ms=180 "
      "meangap_ms=125)\n" * 3
    + "heartbeat tick=2000 cd=459/0 cpu_mhz=1020 audio ready=1 "
      "rt72audio(peak=32765 coherent=1) "
      "rt73audio(peak_win=9000 nonzero_win=30000)\n"
      "hang-diag rt32-load rt76c(cd_max=900000 cd_files=40 "
      "cd_req=459 missao2=exercised_proxy) cdReq(total=459)\n"
      "MOVIE-DIRECT shadow=1 serve_flag=0 auto=1 serve=1 "
      "proven=1 streak=2 gen=2 occ=2/8 pushed=61 pres=61 "
      "rep=666 starved=0 drop_old=0 drop_late=0 drop_gen=0 "
      "push_full=0 push_ahead=0 late_ms=10/20 clock=audio "
      "drift_stale=0 fallback=0 reason=- closes=1 feed=1 "
      "fed_kb=125 pics=101 rec_skip=1 shadow_drop=3 serr_ev=4 "
      "serr_drop=4 win=21/30 feed_dead=0 why=serving idx=91 "
      "rt72c=1 rt73c=1 prewarm=1 seen_tot=91 clean_tot=64 "
      "prove_at=6 prove_ev=1 revoke_ev=0 rt74c=1 "
      "frame_age_ms=120 rt75c=1 rt76c=1 ring=8 ahead_max=7 "
      "audio_notes=500\n")


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    if "--selftest" in sys.argv:
        assert check(GOOD) == [], check(GOOD)
        for old, new in [
                ("serve=1 proven", "serve=0 proven"),
                ("why=serving", "why=gate_window"),
                ("pushed=61", "pushed=0"),
                ("pres=61", "pres=0"),
                ("closes=1", "closes=0"),
                ("unique_fps=8", "unique_fps=2"),
                ("cpu_mhz=1020 win_pres", "cpu_mhz=0 win_pres"),
                ("missao2=exercised_proxy",
                 "missao2=not_exercised"),
                ("cd_req=459", "cd_req=64"),
                ("coherent=1", "coherent=0"),
                ("audio ready=1", "audio ready=0"),
                ("clock=audio", "clock=mono"),
                ("id=rt76-tudo-combinada win presents=930",
                 "id=rt75-tudo-combinada win presents=930"),
                (" rt76c=1 ring=8", "")]:
            # clock=mono so reprova junto com audio_notes=0
            txt = GOOD.replace(old, new)
            if old == "clock=audio":
                txt = txt.replace("audio_notes=500",
                                  "audio_notes=0")
            assert check(txt), (old, new)
        print("check_rt76_c_log selftest OK")
        return 0
    if not args:
        print(__doc__)
        return 2
    t = open(args[0], errors="replace").read()
    fails = check(t)
    for f in fails:
        print("FAIL", f)
    print("rt76 frente C gate:", "OK" if not fails else "REPROVADO")
    return 0 if not fails else 1


if __name__ == "__main__":
    sys.exit(main())
