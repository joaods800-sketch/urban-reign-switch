#!/usr/bin/env python3
"""Gate rt72 frente B (quit ring + audio coerente), base rt71 9ce30d5.
Log rt71 (urban__28__0_xrym): boot quebrou, quit nao exercitado;
rt71audio out_ready1 play101 released100 submitted413696 MAS
legado dropped_nostream=submitted e play_calls=0 (duplo-count:
submitAudio ia p/ audout E backend legado) e sem peak/nonzero
(play de silencio indistinguivel). Log rt70 quit2: ring trans
inundado; rt71 agregava so o ultimo slot -- intercalacao
k16 fromSPR/toSPR + k17 (chains n229757/74664, notify36442)
nao fundia e expulsava o core.
Gate exige no log novo:
- heartbeat audio coerente: ready=1, sub_frames>0,
  dropped_nostream < sub_frames (nunca == sub com play>0),
  play_calls>0 e igual ao rt71audio play_calls;
- rt72audio peak>0 nonzero>0 coherent=1 release_unknown=0
  (amostra nao-silencio entregue; audivel = ouvido do Joao);
- hang (se houver): rt72ring(keyagg=1 core48=1), rt71ring
  frozen=1 aggregated>0, trans48 com core alem de repetitivo,
  rt70wait nomeado. Sem hang, quit repetido nao e provado
  pelo gate: tela/gravacao mesma sessao decidem.
Correcao do produtor guest NAO declarada sem quit2+ na tela.
"""
import re, sys

def check(t):
    fails = []
    hb = [l for l in t.splitlines()
          if "heartbeat" in l and "audio ready=" in l]
    if not hb:
        fails.append("sem heartbeat com audio")
    else:
        ok = False
        for l in hb:
            m = re.search(r"audio ready=(\d+) sub_frames=(\d+) "
                          r"dropped_nostream=(\d+) play_calls=(\d+)", l)
            a = re.search(r"rt71audio\(out_ready=(\d+).*?"
                          r"play_calls=(\d+).*?submitted=(\d+)", l)
            b = re.search(r"rt72audio\(peak=(\d+) nonzero=(\d+) "
                          r"silent=(\d+).*?release_unknown=(\d+) "
                          r"play_order_overflow=(\d+) coherent=1\)", l)
            if not (m and a and b):
                continue
            ready, sub, drop, play = map(int, m.groups())
            oready, aplay, asub = map(int, a.groups())
            peak, nonzero, silent, runk, pover = map(int, b.groups())
            if (ready == 1 and oready == 1 and sub > 0
                    and drop < sub and play > 0 and play == aplay
                    and sub == asub and peak > 0 and nonzero > 0
                    and nonzero + silent == sub
                    and runk == 0 and pover == 0):
                ok = True
        if not ok:
            fails.append("audio incoerente/silencio/sem rt72audio "
                         "(duplo-count rt71 ou peak=0)")
    hangs = [l for l in t.splitlines()
             if "hang-diag rt32-load" in l
             and re.search(r"gif_age_s=(\d+)", l)
             and int(re.search(r"gif_age_s=(\d+)", l).group(1)) >= 5]
    if hangs:
        last = hangs[-1]
        if "rt72ring(keyagg=1 core48=1)" not in last:
            fails.append("hang sem rt72ring keyagg/core48")
        if "rt71ring(frozen=1" not in last:
            fails.append("hang sem rt71ring frozen=1")
        agg = re.search(r"aggregated=(\d+)", last)
        if not agg or int(agg.group(1)) == 0:
            fails.append("hang sem aggregated>0")
        kinds = re.findall(r":k(\d+)/[^ ]*?/rep(\d+)", last)
        core = [k for k, _ in kinds
                if k in ("2", "3", "5", "6", "8", "9", "15")]
        if not core:
            fails.append("hang trans48 sem core (transicao expulsa)")
        wait = re.search(r"rt70wait=([A-Za-z0-9_]+)", last)
        if not wait or wait.group(1) in ("", "none", "unknown"):
            fails.append("hang rt70wait nao nomeado")
    return fails

GOOD = (
    "heartbeat audio ready=1 sub_frames=413696 dropped_nostream=0 "
    "play_calls=101 rt71audio(out_ready=1 init_rc=0x0 start_rc=0x0 "
    "append_rc=0x0 append_fail=0 play_calls=101 released=100 "
    "submitted=413696 dropped_overflow=0 playing=1) "
    "rt72audio(peak=12000 nonzero=400000 silent=13696 "
    "dropped_notready=0 discarded=0 release_unknown=0 "
    "play_order_overflow=0 coherent=1)\n"
    "hang-diag rt32-load gif_age_s=9 "
    "rt70wait=flagB_clear_producer_stopped_sif_alive_rpc_stale_gif_frozen "
    "rt71ring(frozen=1 aggregated=799996) "
    "rt72ring(keyagg=1 core48=1) trans48["
    "10@-9000ms:k2/a0x1/b0x1/c0xffffffff/d0x20003/rep1 "
    "11@-9000ms:k15/a0x3/b0x0/c0x1/d0x0/rep1 "
    "12@-9000ms:k6/a0x0/b0x10bc38/c0x0/d0x0/rep1 "
    "13@-100ms:k17/a0x90b4/b0x0/c0x0/d0x0/rep200000 "
    "14@-100ms:k16/a0x1000d000/b0x100/c0x0/d0x0/rep200000 ]\n")

def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    if "--selftest" in sys.argv:
        assert check(GOOD) == [], check(GOOD)
        # Log rt71 real: duplo-count + sem rt72audio reprova.
        assert check(GOOD.replace("dropped_nostream=0",
                                  "dropped_nostream=413696")
                         .replace("play_calls=101 rt71audio",
                                  "play_calls=0 rt71audio"))
        assert check(GOOD.replace("peak=12000", "peak=0"))
        assert check(GOOD.replace("nonzero=400000", "nonzero=0")
                         .replace("silent=13696", "silent=413696"))
        assert check(GOOD.replace("rt72ring(keyagg=1 core48=1) ", ""))
        only_rep = GOOD.split("trans48[")[0] + \
            "trans48[13@-100ms:k17/a0x0/b0x0/c0x0/d0x0/rep9 ]\n"
        assert check(only_rep), check(only_rep)
        print("check_rt72_b_log selftest OK")
        return 0
    if not args:
        print(__doc__); return 2
    t = open(args[0], errors="replace").read()
    fails = check(t)
    for f in fails:
        print("FAIL", f)
    print("rt72 frente B gate:", "OK" if not fails else "REPROVADO")
    return 0 if not fails else 1

if __name__ == "__main__":
    sys.exit(main())
