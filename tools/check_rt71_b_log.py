#!/usr/bin/env python3
"""Gate rt71 frente B (quit+audio), base rt70 25a4e76.
Log rt70 mesma sessao: quit1 ok ~106s, quit2 travou ~159s
unique0, ABA0 AC9=0 AB9=127 handler 33736/33736 sigQueue0
reassert0, ultimo SIGNAL id1 SIGLBLID 2->3 EE 3->0, CD/SIF
vivos, RPC congelado sid0x80000903; ring transicao inundado
k17 (trans618596 evicted618404, trans48 so k17); audio
ready0 sub==dropped=3453440 play_calls0, rt70audio zerado.
Gate exige, no log novo:
- audio host vivo: heartbeat audio ready=1 e rt71audio
  out_ready=1 play_calls>0 (append audout real, nao stub);
  dropped_overflow pode existir mas submitted>0.
- hang (se houver): rt70wait nomeado produtor SIF vivo/RPC
  stale (ou outro nomeado), rt71ring(frozen=1 aggregated>0),
  trans48 com evento core (k2/k3/k8/k9/k5/k6) alem de k17
  agregado com rep>1 -- transicao preservada, nao so k17.
- sem hang: quit repetido nao e provado pelo gate sozinho;
  tela/gravacao mesma sessao decidem (teto honesto).
Correcao do produtor NAO declarada sem quit2+ na tela.
"""
import re, sys

def check(t):
    fails = []
    hb = [l for l in t.splitlines() if "heartbeat" in l and "audio ready=" in l]
    if not hb:
        fails.append("sem heartbeat com audio")
    else:
        if not any("audio ready=1" in l for l in hb):
            fails.append("audio ready=0 em todo heartbeat (stub rt70)")
        m = [re.search(r"rt71audio\(out_ready=(\d+).*?play_calls=(\d+).*?submitted=(\d+)", l)
             for l in hb]
        m = [x for x in m if x]
        if not m:
            fails.append("sem rt71audio no heartbeat")
        elif not any(x.group(1) == "1" and int(x.group(2)) > 0
                     and int(x.group(3)) > 0 for x in m):
            fails.append("rt71audio out_ready/play_calls/submitted nao vivos")
    hangs = [l for l in t.splitlines() if "hang-diag rt32-load" in l
             and re.search(r"gif_age_s=(\d+)", l)
             and int(re.search(r"gif_age_s=(\d+)", l).group(1)) >= 5]
    if hangs:
        last = hangs[-1]
        if "rt71ring(frozen=1" not in last:
            fails.append("hang sem rt71ring frozen=1 (snapshot freeze)")
        agg = re.search(r"aggregated=(\d+)", last)
        if not agg or int(agg.group(1)) == 0:
            fails.append("hang sem aggregated>0 (k17 nao agregado)")
        kinds = re.findall(r":k(\d+)/[^ ]*?/rep(\d+)", last)
        if not kinds:
            fails.append("hang trans48 sem rep (formato rt70)")
        else:
            core = [k for k, _ in kinds if k in ("2", "3", "5", "6", "8", "9")]
            if not core:
                fails.append("hang trans48 so repetitivo, sem core "
                             "SIGNAL/handler/ABA (transicao expulsa)")
            if not any(k == "17" and int(r) > 1 for k, r in kinds) \
               and any(k == "17" for k, _ in kinds):
                fails.append("k17 presente sem rep>1 (nao agregado)")
        wait = re.search(r"rt70wait=([A-Za-z0-9_]+)", last)
        if not wait or wait.group(1) in ("", "none", "unknown"):
            fails.append("hang rt70wait nao nomeado")
    return fails

GOOD = (
    "heartbeat audio ready=1 sub_frames=1000 dropped_nostream=0 "
    "play_calls=3 rt71audio(out_ready=1 init_rc=0x0 start_rc=0x0 "
    "append_rc=0x0 append_fail=0 play_calls=3 released=2 "
    "submitted=12288 dropped_overflow=0 playing=1)\n"
    "hang-diag rt32-load gif_age_s=9 "
    "rt70wait=flagB_clear_producer_stopped_sif_alive_rpc_stale_gif_frozen "
    "rt71ring(frozen=1 aggregated=618595) trans48["
    "10@-9000ms:k2/a0x1/b0x1/c0xffffffff/d0x20003/rep1 "
    "11@-9000ms:k9/a0x0/b0x6100/c0x7c00/d0x0/rep1 "
    "12@-9000ms:k6/a0x0/b0x10bc38/c0x0/d0x0/rep1 "
    "13@-100ms:k17/a0x0/b0x0/c0x0/d0x0/rep618596 ]\n")

def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    if "--selftest" in sys.argv:
        assert check(GOOD) == [], check(GOOD)
        assert check(GOOD.replace("audio ready=1", "audio ready=0"))
        assert check(GOOD.replace("play_calls=3 released", "play_calls=0 released"))
        assert check(GOOD.replace("frozen=1", "frozen=0"))
        assert check(GOOD.replace("aggregated=618595", "aggregated=0"))
        # trans48 so k17 (log rt70) reprova
        only_k17 = GOOD.split("trans48[")[0] + \
            "trans48[13@-100ms:k17/a0x0/b0x0/c0x0/d0x0/rep618596 ]\n"
        assert check(only_k17), check(only_k17)
        print("check_rt71_b_log selftest OK")
        return 0
    if not args:
        print(__doc__); return 2
    t = open(args[0], errors="replace").read()
    fails = check(t)
    for f in fails:
        print("FAIL", f)
    print("rt71 frente B gate:", "OK" if not fails else "REPROVADO")
    return 0 if not fails else 1

if __name__ == "__main__":
    sys.exit(main())
