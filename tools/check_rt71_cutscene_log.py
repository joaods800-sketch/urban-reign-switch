#!/usr/bin/env python3
# rt71 frente C cutscene: gate janela (20/30 limpos), serr de emenda
# dropado do ring sem latchar. Log bom: ultimo MOVIE-DIRECT com
# serve=1 proven=1 why=serving pres>0 closes=1 e tokens rt71
# serr_drop/win. Log rt70 (why=serr pres=0 ring 3/3) reprova.
import re
import sys

PAT = re.compile(
    r"MOVIE-DIRECT shadow=(\d) serve_flag=(\d) auto=(\d) serve=(\d) "
    r"proven=(\d).*occ=(\d+)/3 pushed=(\d+) pres=(\d+).*closes=(\d) "
    r"feed=(\d) fed_kb=(\d+) pics=(\d+) rec_skip=(\d+) "
    r"shadow_drop=(\d+) serr_ev=(\d+) serr_drop=(\d+) win=(\d+)/(\d+) "
    r"feed_dead=(\d+) why=(\S+)")


def check(text):
    lines = [l for l in text.splitlines() if "MOVIE-DIRECT shadow=" in l]
    if not lines:
        return ["sem census MOVIE-DIRECT"]
    fails = []
    parsed = []
    for l in lines:
        m = PAT.search(l)
        if not m:
            fails.append("census sem serr_drop/win (pre-rt71?)")
            continue
        parsed.append(m.groups())
    if not parsed:
        return fails
    (shadow, sflag, auto, serve, proven, occ, pushed, pres, closes,
     feed, fed_kb, pics, _rs, _sd, serr_ev, serr_drop, win_c, win_s,
     feed_dead, why) = parsed[-1]
    if serve != "1":
        fails.append(f"serve={serve} why={why} (nao saiu do serr)")
    if proven != "1":
        fails.append("serve sem gate janela provado")
    if why != "serving":
        fails.append(f"why={why} != serving")
    if int(pres) == 0:
        fails.append("pres=0 (ring preso, padrao rt70)")
    if closes != "1":
        fails.append("closes=0 (contadores do ring nao fecham)")
    if int(win_s) == 30 and int(win_c) < 20:
        fails.append(f"win={win_c}/30 abaixo do minimo servindo")
    if int(serr_drop) > int(serr_ev):
        fails.append("serr_drop > serr_ev (contagem quebrada)")
    # pres tem que crescer entre censuses servindo.
    serving = [int(p[7]) for p in parsed if p[3] == "1"]
    if len(serving) >= 2 and serving[-1] <= serving[0]:
        fails.append("pres nao cresceu entre censuses servindo")
    return fails


GOOD = (
    "MOVIE-DIRECT shadow=1 serve_flag=0 auto=1 serve=1 proven=1 "
    "streak=2 gen=2 occ=2/3 pushed=40 pres=25 rep=50 starved=0 "
    "drop_old=0 drop_late=0 drop_gen=0 push_full=10 push_ahead=0 "
    "late_ms=0/0 clock=mono drift_stale=0 fallback=0 reason=- "
    "closes=1 feed=1 fed_kb=1212 pics=101 rec_skip=44511 "
    "shadow_drop=10 serr_ev=31 serr_drop=31 win=21/30 "
    "feed_dead=0 why=serving\n")
# Linha real do log rt70 (urban__27__1_7u0o.log): tem que reprovar.
BAD_RT70 = (
    "MOVIE-DIRECT shadow=1 serve_flag=0 auto=1 serve=0 proven=0 "
    "streak=0 gen=2 occ=3/3 pushed=3 pres=0 rep=0 starved=0 "
    "drop_old=0 drop_late=0 drop_gen=0 push_full=97 push_ahead=0 "
    "late_ms=0/0 clock=mono drift_stale=0 fallback=1 reason=serr "
    "closes=1 feed=1 fed_kb=1212 pics=101 rec_skip=44511 "
    "shadow_drop=97 serr_ev=31 feed_dead=0 why=serr\n")


def selftest():
    assert not check(GOOD), check(GOOD)
    assert check(BAD_RT70)
    assert check(GOOD.replace("pres=25", "pres=0"))
    assert check(GOOD.replace("why=serving", "why=serr"))
    assert check(GOOD + GOOD)  # pres parado entre censuses
    assert not check(GOOD + GOOD.replace("pres=25", "pres=55"))
    print("check_rt71_cutscene selftest OK")


if __name__ == "__main__":
    if len(sys.argv) > 1 and sys.argv[1] == "--selftest":
        selftest()
        sys.exit(0)
    text = open(sys.argv[1], errors="replace").read()
    fails = check(text)
    for f in fails:
        print("FAIL:", f)
    print("check_rt71_cutscene:", "FAIL" if fails else "OK")
    sys.exit(1 if fails else 0)
