#!/usr/bin/env python3
# rt73 frente C cutscene: prova antecipada do gate (amostra
# >=10, >=6 e >=60% limpos; janela cheia 30 a ~5,3 pics/s do
# log rt72 6qiw nunca enchia: win=6/10 why=gate_window
# serve=0), histerese >=50% servindo, census cedo (2 s/5 s)
# com why nomeado + rt73c (prewarm/seen_tot/clean_tot/
# prove_at/prove_ev/revoke_ev), pres acompanha a chegada,
# serr dropado do ring, closes=1.
# Rejeita: log rt72 6qiw (gate_window serve=0), log rt71
# (zero census), serve sem prove_at, janela servindo abaixo
# de 50% limpos, pres congelado entre censuses servindo.
import re
import sys

PAT = re.compile(
    r"MOVIE-DIRECT shadow=(\d) serve_flag=(\d) auto=(\d) serve=(\d) "
    r"proven=(\d).*occ=(\d+)/3 pushed=(\d+) pres=(\d+) rep=(\d+).*"
    r"drop_late=(\d+).*closes=(\d) "
    r"feed=(\d) fed_kb=(\d+) pics=(\d+) rec_skip=(\d+) "
    r"shadow_drop=(\d+) serr_ev=(\d+) serr_drop=(\d+) win=(\d+)/(\d+) "
    r"feed_dead=(\d+) why=(\S+) idx=(\d+) rt72c=1 "
    r"rt73c=1 prewarm=(\d) seen_tot=(\d+) clean_tot=(\d+) "
    r"prove_at=(-?\d+) prove_ev=(\d+) revoke_ev=(\d+)")

WHY_OK = {"serving", "killswitch", "serr", "bad_dims",
          "hash_degenerate", "index_jump", "fence_timeout",
          "queue_dead", "guest_left_movie", "gate_not_proven",
          "queue_overflow", "shadow_only", "no_feed", "no_frames",
          "gate_window", "gate_low_clean"}


def check(text):
    lines = [l for l in text.splitlines() if "MOVIE-DIRECT shadow=" in l]
    if not lines:
        return ["sem census MOVIE-DIRECT (agenda 30s pre-rt72?)"]
    fails = []
    parsed = []
    for l in lines:
        m = PAT.search(l)
        if not m:
            fails.append("census sem idx/rt73c (pre-rt73?)")
            continue
        parsed.append(m.groups())
    if not parsed:
        return fails
    for p in parsed:
        if p[21] not in WHY_OK:
            fails.append(f"why={p[21]} nao nomeado")
        if p[3] == "1" and p[21] != "serving":
            fails.append(f"serve=1 mas why={p[21]}")
        if p[3] == "0" and p[21] == "serving":
            fails.append("why=serving mas serve=0")
    (shadow, sflag, auto, serve, proven, occ, pushed, pres, rep,
     drop_late, closes, feed, fed_kb, pics, _rs, _sd, serr_ev,
     serr_drop, win_c, win_s, feed_dead, why, idx, prewarm,
     seen_tot, clean_tot, prove_at, prove_ev,
     revoke_ev) = parsed[-1]
    if serve != "1":
        fails.append(f"serve={serve} why={why} (nao serviu)")
    if proven != "1":
        fails.append("serve sem gate janela provado")
    if why != "serving":
        fails.append(f"why={why} != serving")
    if int(pres) == 0:
        fails.append("pres=0 (ring preso, padrao rt70)")
    if closes != "1":
        fails.append("closes=0 (contadores do ring nao fecham)")
    # Histerese rt73: servindo, a janela nunca esta abaixo de
    # 50% limpos (revoga antes); prova exige prove_at>=10.
    if int(win_s) >= 10 and int(win_c) * 2 < int(win_s):
        fails.append(f"win={win_c}/{win_s} abaixo de 50% servindo")
    if int(prove_at) < 10 or int(prove_ev) < 1:
        fails.append(f"prove_at={prove_at} prove_ev={prove_ev} "
                     "(sem prova antecipada registrada)")
    if int(clean_tot) > int(seen_tot):
        fails.append("clean_tot > seen_tot (contagem quebrada)")
    if int(serr_drop) > int(serr_ev):
        fails.append("serr_drop > serr_ev (contagem quebrada)")
    # pres acompanha o produtor: servindo com idx avancando, pres
    # nao pode ficar em 1 (congelamento drop_late pre-rt72).
    serving = [(int(p[7]), int(p[22])) for p in parsed if p[3] == "1"]
    if len(serving) >= 2:
        if serving[-1][0] <= serving[0][0]:
            fails.append("pres nao cresceu entre censuses servindo "
                         "(congelado em repeat?)")
        if serving[-1][1] - serving[0][1] >= 30 and \
                serving[-1][0] - serving[0][0] < 5:
            fails.append("idx avancou >=30 e pres quase nao "
                         "(drop_late congelando?)")
    return fails


GOOD = (
    "MOVIE-DIRECT shadow=1 serve_flag=0 auto=1 serve=1 proven=1 "
    "streak=2 gen=2 occ=1/3 pushed=57 pres=57 rep=958 starved=0 "
    "drop_old=0 drop_late=0 drop_gen=0 push_full=0 push_ahead=0 "
    "late_ms=4200/4800 clock=mono drift_stale=0 fallback=0 reason=- "
    "closes=1 feed=1 fed_kb=125 pics=101 rec_skip=5360 "
    "shadow_drop=7 serr_ev=37 serr_drop=37 win=19/30 "
    "feed_dead=0 why=serving idx=101 rt72c=1 "
    "rt73c=1 prewarm=1 seen_tot=101 clean_tot=64 prove_at=11 "
    "prove_ev=1 revoke_ev=0\n")
# Boot quebrado tipo rt71: census presente nomeando no_feed --
# check() reprova serve, mas o why esta nomeado (nao e zero census).
BOOT_NO_FEED = (
    "MOVIE-DIRECT shadow=1 serve_flag=0 auto=1 serve=0 proven=0 "
    "streak=0 gen=1 occ=0/3 pushed=0 pres=0 rep=0 starved=0 "
    "drop_old=0 drop_late=0 drop_gen=0 push_full=0 push_ahead=0 "
    "late_ms=0/0 clock=mono drift_stale=0 fallback=0 reason=- "
    "closes=1 feed=1 fed_kb=0 pics=0 rec_skip=0 "
    "shadow_drop=0 serr_ev=0 serr_drop=0 win=0/0 "
    "feed_dead=0 why=no_feed idx=0 rt72c=1 "
    "rt73c=1 prewarm=1 seen_tot=0 clean_tot=0 prove_at=-1 "
    "prove_ev=0 revoke_ev=0\n")
BAD_RT72 = (
    "MOVIE-DIRECT shadow=1 serve_flag=0 auto=1 serve=0 proven=0 "
    "streak=1 gen=2 occ=0/3 pushed=0 pres=0 rep=0 starved=0 "
    "drop_old=0 drop_late=0 drop_gen=0 push_full=0 push_ahead=0 "
    "late_ms=0/0 clock=mono drift_stale=0 fallback=0 reason=- "
    "closes=1 feed=1 fed_kb=125 pics=11 rec_skip=5360 "
    "shadow_drop=6 serr_ev=4 serr_drop=4 win=6/10 "
    "feed_dead=0 why=gate_window idx=10 rt72c=1\n")
BAD_RT70 = (
    "MOVIE-DIRECT shadow=1 serve_flag=0 auto=1 serve=0 proven=0 "
    "streak=0 gen=2 occ=3/3 pushed=3 pres=0 rep=0 starved=0 "
    "drop_old=0 drop_late=0 drop_gen=0 push_full=97 push_ahead=0 "
    "late_ms=0/0 clock=mono drift_stale=0 fallback=1 reason=serr "
    "closes=1 feed=1 fed_kb=1212 pics=101 rec_skip=44511 "
    "shadow_drop=97 serr_ev=31 feed_dead=0 why=serr\n")


def selftest():
    assert not check(GOOD), check(GOOD)
    assert check("")  # rt71: zero census
    assert check(BAD_RT70)
    assert check(BAD_RT72)  # log rt72 real: nao serviu
    assert check(GOOD.replace("pres=57", "pres=0"))
    assert check(GOOD.replace("prove_at=11", "prove_at=-1"))
    assert check(GOOD.replace("win=19/30", "win=14/30"))
    assert check(GOOD.replace("why=serving", "why=serr"))
    assert check(GOOD + GOOD)  # pres parado servindo = congelado
    assert not check(GOOD + GOOD.replace("pres=57", "pres=87")
                     .replace("idx=101", "idx=140"))
    f = check(BOOT_NO_FEED)
    assert f and not any("sem census" in x for x in f), f
    assert any("why=no_feed" in x for x in f), f
    print("check_rt73_cutscene selftest OK")


if __name__ == "__main__":
    if len(sys.argv) > 1 and sys.argv[1] == "--selftest":
        selftest()
        sys.exit(0)
    text = open(sys.argv[1], errors="replace").read()
    fails = check(text)
    for f in fails:
        print("FAIL:", f)
    print("check_rt73_cutscene:", "FAIL" if fails else "OK")
    sys.exit(1 if fails else 0)
