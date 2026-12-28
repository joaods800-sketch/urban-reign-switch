#!/usr/bin/env python3
"""Gate objetivo do log rt31 (rt30 + graca de 1 present
nao-direct no held GPU contra pisca stale nosnap; causa
provavel, NAO resolvido sem tela do Joao, 30fps bloqueado).

Uso: check_rt31_log.py LOG [--min-present 900] [--stage stage.txt]
Falha (exit 1) se janela de combate violar: label rt31,
dead/unprot/victimhot/resetdefrag>1/reupload>10/tex_kb>16384/
refusethrash>10/bounds>0, direct_win<24/30,
hudrefresh_win=0 com hudredraw>0, epochmis_win key/inv>0 ou
seq>1 (seq=epoch reciclado benigno, 1x), stale/snapinv>0
(stale_win exp/nosnap/key nomeado), pacing avg>50 ou max>250,
matclip+matfull=0 com matpartial>0 (clip worth nao provado),
stall_dead/stream_dead/present_exception/worker_exception
nomeado, sem heartbeat_armed. Morte instantanea: log para
sem stall/excecao/[crash] e sem presents recentes =
truncado nao nomeado, falha sem --stage com GS-STAGE rt31
(ultimo stage persistido); com stage, reporta onde estava.
Warn de stall/contencao contado, nao falha sozinho.
Nao substitui a tela do Joao (HUD/cenario/flicker/crash).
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
    stage_text = ""
    if "--stage" in sys.argv:
        try:
            stage_text = open(
                sys.argv[sys.argv.index("--stage") + 1],
                errors="replace").read()
        except OSError:
            stage_text = ""
    text = open(path, errors="replace").read()
    fails = []
    if "GS-LOGFULL rt31" not in text:
        fails.append("sem GS-LOGFULL rt31")
    if "GS-PRESENT rt31" not in text:
        fails.append("sem GS-PRESENT rt31")
    for dead in ("worker_stall_dead", "producer_stall_dead",
                 "queue_lock_stall_dead", "stream_dead",
                 "present_exception", "worker_thread_exception",
                 "watchdog_thread_exception"):
        if dead in text:
            fails.append(f"{dead} nomeado no log (stall/morte nomeada)")
    if "worker_exception" in text:
        fails.append("worker_exception nomeada no log")
    if "GS-WATCHDOG rt31 heartbeat_armed" not in text:
        fails.append("sem heartbeat_armed (cobertura nao provada)")
    warns = {k: text.count(k) for k in
             ("worker_stall_warn", "producer_stall_warn",
              "queue_lock_stall_warn", "queue_lock_contention")}
    windows = 0
    last_reset_win = None
    last_present_ts = None
    last_ts = None
    for line in text.splitlines():
        m = re.match(r"\[\s*([0-9.]+)\]", line)
        if m:
            last_ts = float(m.group(1))
        if "GS-LOGFULL rt31" in line:
            d = fields(line)
            total = int(d.get("presents", "0/0").split("/")[-1])
            if total < min_present:
                continue
            windows += 1
            rt = re.search(
                r"rt31=hudgpu(\d+)/(\d+)/(\d+)/skip(\d+)/seen(\d+) "
                r"asm(\d+)/(\d+) hotpin(\d+) victimhot(\d+) "
                r"resetdefrag(\d+) refusethrash(\d+) "
                r"variantevict(\d+) hudredraw(\d+)/(\d+) "
                r"cpuskip(\d+) bounds(\d+) epochmis(\d+) "
                r"hudrefresh_win(\d+) hudskip_ovf(\d+)/px(\d+)/rect(\d+)/scene(\d+) "
                r"snapblack_win(\d+) matclip_savedkb_win(\d+) "
                r"matpartial_win(\d+) huddrop_win(\d+) "
                r"hudslice_win(\d+) huddefer_win(\d+) "
                r"epochmis_win(\d+)/(\d+)/(\d+) "
                r"matclip_win(\d+) matfull_win(\d+) "
                r"snapblack_partial_win(\d+) "
                r"snapcell_min_pct(\d+) "
                r"hudretain_win(\d+) hudfailretain_win(\d+) "
                r"hudrestore_win(\d+) "
                r"huddiscard_epochmis_win(\d+) "
                r"hudsnapconsume_win(\d+) "
                r"hudkilldiscard_win(\d+) hudpend(\d+) "
                r"texdec_win(\d+) decskip_win(\d+) "
                r"hotblocked_win(\d+) hudcoal_win(\d+) "
                r"huddrop0_win(\d+) huddrop1_win(\d+) "
                r"huddrop2_win(\d+)", line)
            if not rt:
                fails.append(f"present {total}: rt31 counters ausentes")
                continue
            v = list(map(int, rt.groups()))
            if num(d, "dead"):
                fails.append(f"present {total}: dead=1")
            if num(d, "unprot"):
                fails.append(f"present {total}: unprot={d['unprot']}")
            if v[8]:
                fails.append(f"present {total}: victimhot={v[8]}")
            if v[9] > 1:
                fails.append(f"present {total}: resetdefrag={v[9]}")
            if v[10] > 10:
                fails.append(f"present {total}: refusethrash={v[10]}")
            if v[15]:
                fails.append(f"present {total}: bounds={v[15]}")
            if v[28] > 1 or v[29] or v[30]:
                fails.append(
                    f"present {total}: epochmis_win seq/key/inv="
                    f"{v[28]}/{v[29]}/{v[30]}")
            # rt31: reset defrag e contencao legitima (veto
            # quente): reupload/tex_kb podem estourar SO na
            # janela do reset e a seguinte tem que voltar ao
            # teto; reset repetido <5 janelas = cooldown
            # quebrado/thrash de reset.
            reset_win = v[9]
            if reset_win and last_reset_win is not None and \
                    windows - last_reset_win < 5:
                fails.append(
                    f"present {total}: resetdefrag repetido "
                    f"({windows - last_reset_win} janelas)")
            if reset_win:
                last_reset_win = windows
            reup = num(d, "reupload")
            if reup > 10 and not reset_win:
                fails.append(f"present {total}: reupload={reup}")
            if num(d, "tex_kb") > 16384 and not reset_win:
                fails.append(f"present {total}: tex_kb={d['tex_kb']}")
            # rt31 decode sob demanda: dg6p tex_dec tardio
            # 1100-1500/janela; teto 300 + decskip provando
            # residente sem decode.
            if v[42] > 300:
                fails.append(
                    f"present {total}: texdec_win={v[42]} "
                    f"decskip_win={v[43]}")
            if v[43] == 0:
                fails.append(
                    f"present {total}: decskip_win=0 "
                    f"(decode sob demanda nao provado)")
            # rt31 HUD: classe0 (vida/especial) nunca despeja;
            # despejo total coalescido bem abaixo dos 11k.
            if v[46]:
                fails.append(
                    f"present {total}: huddrop0_win={v[46]} "
                    f"(vida/especial despejada)")
            if v[25] > 2500:
                fails.append(
                    f"present {total}: huddrop_win={v[25]} "
                    f"hudcoal_win={v[45]}")
            if v[12] > 0 and v[17] == 0:
                fails.append(
                    f"present {total}: hudrefresh_win=0 com "
                    f"hudredraw={v[12]} huddrop_win={v[25]} "
                    f"hudslice_win={v[26]} huddefer_win={v[27]}")
            # rt31: adiado na janela exige retencao/restauracao
            # contada (skip/falha/aplicado); defer sem nenhum =
            # perda silenciosa de volta.
            if v[27] > 0 and v[35] + v[36] + v[37] == 0:
                fails.append(
                    f"present {total}: huddefer_win={v[27]} sem "
                    f"hudretain/failretain/restore (perda "
                    f"silenciosa rt31) hudpend={v[41]}")
            if v[40]:
                fails.append(
                    f"present {total}: hudkilldiscard_win={v[40]} "
                    f"(sink morreu descartando HUD pendente)")
            if v[24] > 0 and v[31] + v[32] == 0:
                fails.append(
                    f"present {total}: matclip+matfull=0 com "
                    f"matpartial_win={v[24]} (clip worth nao provado)")
        if "GS-PRESENT rt31" in line:
            d = fields(line)
            total = num(d, "presents")
            if m:
                last_present_ts = float(m.group(1))
            if total < min_present:
                continue
            if num(d, "direct_win") < 24:
                fails.append(
                    f"present {total}: direct_win={d.get('direct_win')}")
            mm = re.search(r"stale(\d+)/snapinv(\d+)", line)
            sw = re.search(r"stale_win=(\d+)/(\d+)/(\d+)", line)
            if mm and int(mm.group(2)):
                fails.append(
                    f"present {total}: snapinv={mm.group(2)}")
            if sw and (int(sw.group(1)) or int(sw.group(3))):
                fails.append(
                    f"present {total}: stale exp/key="
                    f"{sw.group(1)}/{sw.group(3)}")
            pm = re.search(r"pacing_ms avg=(\d+) max=(\d+)", line)
            if pm and (int(pm.group(1)) > 50 or int(pm.group(2)) > 250):
                fails.append(f"present {total}: pacing={pm.groups()}")
    if windows == 0:
        fails.append(f"nenhuma janela >= present {min_present}")
    # Morte instantanea x stall: stall/excecao/[crash] nomeados
    # ja falharam acima com nome. Log que para sem nome e sem
    # present recente = truncado: exige stage persistido.
    named_death = any(k in text for k in
                      ("_stall_dead", "stream_dead", "[crash]",
                       "worker_exception", "present_exception"))
    truncated = (last_ts is not None and
                 (last_present_ts is None or
                  last_ts - last_present_ts > 5.0))
    if truncated and not named_death:
        if "GS-STAGE rt31" in stage_text:
            print("morte instantanea provavel; ultimo stage:")
            print(stage_text.strip().splitlines()[-1])
            fails.append("log truncado sem stall/excecao "
                         "(morte instantanea, stage acima)")
        else:
            fails.append("log truncado sem stall/excecao e sem "
                         "stage.txt GS-STAGE rt31 (silencio sem "
                         "stage = falha)")

    # --- Flicker rt31 ---
    # Janela pesada (>=900): stale nosnap>2 ou snapblack>2 =
    # pisca nao resolvido (z5ml rt30: nosnap ate 13, snapblack
    # ate 4). Contadores rt31=grace/graceinv tem que existir.
    flicker_bad = []
    grace_seen = False
    for line in text.splitlines():
        if "GS-PRESENT rt31" not in line:
            continue
        d = fields(line)
        if int(d.get("presents", "0")) < 900:
            continue
        if "rt31=grace" in line:
            grace_seen = True
        sw = d.get("stale_win", "0/0/0").split("/")
        nosnap = int(sw[1]) if len(sw) > 1 else 0
        sbm = re.search(r"snapblack_win=(\d+)", line)
        snapblack = int(sbm.group(1)) if sbm else 0
        if nosnap > 2 or snapblack > 2:
            flicker_bad.append(
                f"present {d.get('presents')}: stale nosnap="
                f"{nosnap} snapblack={snapblack} "
                f"(pisca)")
    print(f"flicker: janelas_pesadas_com_pisca={len(flicker_bad)} "
          f"grace_counters={grace_seen}")
    if not grace_seen:
        fails.append("sem contadores rt31=grace/graceinv")
    fails.extend(flicker_bad)
    print("warns:", warns)
    if fails:
        print("RT31 LOG GATE: FALHOU")
        for f in fails:
            print("-", f)
        return 1
    print(f"RT31 LOG GATE: OK ({windows} janelas >= {min_present})")
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
