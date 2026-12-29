#!/usr/bin/env python3
"""Gate rt76-telemetria (SO telemetria sobre rt75 33f8e3a).

Rejeita o log dwyc (crash 13,2s carga do filme, sem
combate, clock pedido!=efetivo, atlas free_rep=0/unrep
82,4%, telemetria rt76 ausente). Janela de combate valida
SO com: fase=combat(e) declarada, >=900 presents na fase,
unique principal >0, present/unique p50/p95/p99, clock
efetivo estavel antes/depois/heartbeat (divergencia
solicitado x efetivo reprova salvo --clock-declarado
cpu/mem/gpu igual ao efetivo), atlas soma fechada,
barreiras de coerencia separadas das dk, audio origem/
fase, breadcrumb, gravacao da mesma sessao declarada
(--gravacao-mesma-sessao, declaracao do pai/Joao).
Presented sozinho NUNCA declara sucesso. Host/gate nao
provam Switch: so tela/log/gravacao mesma sessao.
"""
import re
import sys


def _ints(pattern, text):
    return [tuple(int(x) for x in m.groups())
            for m in re.finditer(pattern, text)]


def check(t, recording=False, clock_declared=None):
    fails = []
    # Identidade rt76, sem id rt75.
    for s in ("GS-PRESENT rt76 id=rt76-telemetria",
              "GS-LOGFULL rt76 id=rt76-telemetria",
              "GS-RT76 id=rt76-telemetria presented_fps=",
              "RT76-CLOCK id=rt76-telemetria antes_tentativa",
              "RT76-CLOCK id=rt76-telemetria depois_tentativa",
              "rt76=barrier_calls", "rt76audio(origem=",
              "breadcrumb=present"):
        if s not in t:
            fails.append(f"sem telemetria rt76: {s}")
    if "id=rt75-tudo-combinada" in t:
        fails.append("id rt75 presente (build errada)")
    if "gpu_proxy_pct" in t or " busy_ms=" in t:
        fails.append("gpu_proxy/busy_ms presente (renomear "
                     "gpu_fence_age_est_ms)")
    # Crash/sem progresso: ultima linha truncada ou sessao
    # curta sem combate = reprovado (dwyc).
    lines = [l for l in t.splitlines() if l.strip()]
    if lines and "[SIFDMA] id=" in lines[-1] and \
            not lines[-1].rstrip().endswith(("0", "1", "2", "3",
                                             "4", "5", "6", "7",
                                             "8", "9", ")")):
        fails.append("crash: ultima linha truncada SIFDMA")
    # Clock: antes == depois == heartbeat, conhecido.
    antes = _ints(r"antes_tentativa clock_efetivo_cpu_mhz=(\d+) "
                  r"clock_efetivo_mem_mhz=(\d+) "
                  r"clock_efetivo_gpu_mhz=(\d+)", t)
    depois = _ints(r"depois_tentativa clock_efetivo_cpu_mhz=(\d+) "
                   r"clock_efetivo_mem_mhz=(\d+) "
                   r"clock_efetivo_gpu_mhz=(\d+)", t)
    hb = _ints(r"RT76-CLOCK id=rt76-telemetria "
               r"clock_efetivo_cpu_mhz=(\d+) "
               r"clock_efetivo_mem_mhz=(\d+) "
               r"clock_efetivo_gpu_mhz=(\d+)", t)
    efetivo = None
    if not antes or not depois or not hb:
        fails.append("clock antes/depois/heartbeat ausente")
    else:
        efetivo = antes[0]
        if 0 in efetivo:
            fails.append(f"clock efetivo desconhecido {efetivo}")
        if depois[0] != efetivo or any(h != efetivo for h in hb):
            fails.append(f"clock divergente antes={antes[0]} "
                         f"depois={depois[0]} heartbeat={hb[:3]}")
        # Solicitado (GPU460/CPU1785) x efetivo.
        solicitado = (1785, efetivo[1], 460)
        if efetivo != solicitado:
            if clock_declared is None:
                fails.append(
                    f"clock solicitado {solicitado} != efetivo "
                    f"{efetivo} sem --clock-declarado "
                    "(comparacao reprovada)")
            elif tuple(clock_declared) != efetivo:
                fails.append(
                    f"clock declarado {clock_declared} != "
                    f"efetivo {efetivo}")
    if "dock=" not in t or "applet=" not in t:
        fails.append("sem dock/applet")
    # Fase/combate: presents na fase pelas linhas GS-RT76.
    fps = []
    for m in re.finditer(
            r"GS-RT76 id=rt76-telemetria presented_fps=(\d+) "
            r"unique_fps=(\d+) presented_total=(\d+) "
            r"unique_total=(\d+) repeat_total=(\d+) "
            r"window_ms=500 fase=(\w+) fase_fonte=(\w+) "
            r"fase_estimada=(\w+) present_int_p50_ms=(\d+) "
            r"present_int_p95_ms=(\d+) present_int_p99_ms=(\d+) "
            r"unique_int_p50_ms=(\d+) unique_int_p95_ms=(\d+) "
            r"unique_int_p99_ms=(\d+)", t):
        fps.append(m.groups())
    if len(fps) < 3:
        fails.append(f"linhas GS-RT76 fase/percentis={len(fps)}<3")
    combat = [f for f in fps if f[5] in ("combate", "combat")]
    if not combat:
        fails.append("sem fase=combat (combate nao medido; "
                     "presented nao declara sucesso)")
    else:
        pres = [int(f[2]) for f in combat]
        uniq = [int(f[3]) for f in combat]
        span_pres = max(pres) - min(pres)
        span_uniq = max(uniq) - min(uniq)
        if span_pres < 900:
            fails.append(f"combate presents na fase={span_pres}"
                         "<900")
        if span_uniq <= 0:
            fails.append("combate unique principal=0")
        if not any(int(f[1]) >= 3 for f in combat):
            fails.append("combate unique_fps>=3 ausente")
        for f in combat:
            p = [int(x) for x in f[8:14]]
            if not (p[0] <= p[1] <= p[2] and
                    p[3] <= p[4] <= p[5]):
                fails.append(f"percentis fora de ordem {p}")
                break
    if not recording:
        fails.append("sem gravacao mesma sessao declarada "
                     "(--gravacao-mesma-sessao)")
    # Atlas soma fechada + barreiras separadas (ultima janela).
    win = [l for l in t.splitlines() if "GS-LOGFULL rt76" in l]
    if not win:
        fails.append("sem janela GS-LOGFULL rt76")
    else:
        last = win[-1]
        m = re.search(
            r"atlas_live_px(\d+)/atlas_free_rep_px(\d+)/"
            r"atlas_unrep_px(\d+)/atlas_total_px(\d+)/"
            r"atlas_sum_ok(\d+)", last)
        if not m:
            fails.append("atlas rt76 ausente na janela")
        else:
            live, free, unrep, total, ok = (
                int(x) for x in m.groups())
            if live + free + unrep != total or ok != 1:
                fails.append(
                    f"atlas soma nao fecha live{live}+free_rep"
                    f"{free}+unrep{unrep}!={total} ok={ok}")
        for tok in ("skip_disjoint", "skip_writeonly",
                    "skip_read_disjoint", "mat_partial",
                    "mat_full", "dk_barrier_full_cum",
                    "dk_barrier_fragments_cum", "dk_submit_cum",
                    "rb_encode_us", "rb_submit_us",
                    "rb_fence_wait_us", "rb_copy_us",
                    "merge_total_us", "mat_count",
                    "gpu_fence_age_est_us_cum",
                    "shelf_nao_mat_motivo", "wall_valid"):
            if tok not in last:
                fails.append(f"janela sem {tok}")
        if "wall_valid=0" in last and "wall_ms=0" in last:
            pass  # primeira janela invalida nomeada, ok
    # Audio origem/fase + breadcrumb clock/dma.
    if not re.search(r"rt76audio\(origem=iop_spu2_mix .*"
                     r"first_nonzero_fase=\w+", t):
        fails.append("audio origem/fase ausente")
    if not re.search(r"breadcrumb=dma\d+/gif\d+/cd\d+/\d+/"
                     r"vsync\d+/clock_\d+_\d+_\d+", t):
        fails.append("breadcrumb dma/gif/cd/clock ausente")
    return fails


def _good():
    fps = ""
    for i, pres in enumerate((1000, 1500, 1950)):
        fps += (f"GS-RT76 id=rt76-telemetria presented_fps=30 "
                f"unique_fps=25 presented_total={pres} "
                f"unique_total={800 + i * 400} "
                f"repeat_total={200 + i * 50} window_ms=500 "
                "fase=combate fase_fonte=arquivo "
                "fase_estimada=unknown present_int_p50_ms=33 "
                "present_int_p95_ms=50 present_int_p99_ms=66 "
                "unique_int_p50_ms=40 unique_int_p95_ms=66 "
                "unique_int_p99_ms=100 present_n_retido=900 "
                "unique_n_retido=800 "
                "dk_barrier_present_full_cum=10 "
                "dk_barrier_present_fragments_cum=900 "
                f"breadcrumb=present{pres}/unique800/repeat200/"
                "fase_combate\n")
    return (
        "RT76-CLOCK id=rt76-telemetria antes_tentativa "
        "clock_efetivo_cpu_mhz=1785 clock_efetivo_mem_mhz=1600 "
        "clock_efetivo_gpu_mhz=768 fonte=clkrstGetClockRate "
        "applet=0 operation_mode=1 dock=console\n"
        "RT76-CLOCK id=rt76-telemetria depois_tentativa "
        "clock_efetivo_cpu_mhz=1785 clock_efetivo_mem_mhz=1600 "
        "clock_efetivo_gpu_mhz=768 fonte=clkrstGetClockRate "
        "solicitado_cpu_mhz=1785 solicitado_gpu_mhz=460 "
        "applet=0 operation_mode=1 dock=console\n"
        "RT76-CLOCK id=rt76-telemetria clock_efetivo_cpu_mhz=1785 "
        "clock_efetivo_mem_mhz=1600 clock_efetivo_gpu_mhz=768 "
        "fonte=clkrstGetClockRate applet=0 operation_mode=1 "
        "dock=console breadcrumb=dma100/gif200/cd10/0/"
        "vsync3000/clock_1785_1600_768\n"
        + fps +
        "GS-PRESENT rt76 id=rt76-telemetria win presents=1950\n"
        "GS-LOGFULL rt76 id=rt76-telemetria win presents=30/1950 "
        "wall_ms=1000 wall_valid=1 gpu_fence_age_est_ms=10 "
        "rt76=barrier_calls100/touch90/no_touch5/not_real5/"
        "skip_disjoint80/skip_writeonly5/skip_read_disjoint0/"
        "mat_partial5/mat_full5/mat_partial_pages50/"
        "mat_full_reason1,1,3,0/dk_barrier_full_cum500/"
        "dk_barrier_fragments_cum0/dk_submit_cum600/"
        "mat_count10/mat_total_us1000/merge_total_us800/"
        "rb_encode_us10/rb_submit_us10/rb_fence_wait_us100/"
        "rb_copy_us50/gpu_fence_age_est_us_cum5000/"
        "atlas_live_px100/atlas_free_rep_px200/"
        "atlas_unrep_px700/atlas_total_px1000/atlas_sum_ok1/"
        "shelf_nao_mat_motivoshelf_nao_lotou_altura\n"
        "heartbeat rt76audio(origem=iop_spu2_mix adx=unknown "
        "vozes_ativas=unknown pre_peak=1000 first_nonzero_fase="
        "combate submitted=1000 silent=100 nonzero=900 "
        "coherent=1)\n")


GOOD = _good()
# Padrao dwyc: crash abertura, sem combate/telemetria rt76.
BAD_DWYC = (
    "[0.0349][BOOT] gpu clock: pcvSetClockRate(GPU, 460.8 MHz) "
    "result 0x4b59\n"
    "GS-RT75 id=rt75-tudo-combinada presented_fps=20 "
    "unique_fps=18 presented_total=263 unique_total=222 "
    "repeat_total=41 window_ms=500\n"
    "heartbeat cpu_mhz=1785 mem_mhz=1600 gpu_mhz=768 applet=0\n"
    "GS-LOGFULL rt75 id=rt75-tudo-combinada win presents=30/240 "
    "wall_ms=0 gpu_proxy_pct=100 busy_ms=2311 "
    "barrier_skip=43858 live_px=1474560 free_px=0 "
    "largest_free=0 shelf_mat_calls=0 unrep_px=6914048\n"
    "[13.2027][IOP] [SIFDMA] id=585")


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    recording = "--gravacao-mesma-sessao" in sys.argv
    clock_declared = None
    for a in sys.argv[1:]:
        if a.startswith("--clock-declarado="):
            clock_declared = tuple(
                int(x) for x in a.split("=", 1)[1].split("/"))
    if "--selftest" in sys.argv:
        assert check(GOOD, recording=True,
                      clock_declared=(1785, 1600, 768)) == [], \
            check(GOOD, True, (1785, 1600, 768))
        assert check(BAD_DWYC), "dwyc nao rejeitado"
        assert check(GOOD, recording=False,
                      clock_declared=(1785, 1600, 768)), \
            "sem gravacao passou"
        assert check(GOOD, recording=True), \
            "divergencia clock sem declaracao passou"
        assert check(GOOD.replace("fase=combate",
                                  "fase=unknown"),
                     True, (1785, 1600, 768))
        assert check(GOOD.replace("presented_total=1950",
                                  "presented_total=1500"),
                     True, (1785, 1600, 768)), "span<900 passou"
        assert check(GOOD.replace("atlas_unrep_px700",
                                  "atlas_unrep_px699"),
                     True, (1785, 1600, 768))
        assert check(GOOD.replace("skip_disjoint80", "skip80"),
                     True, (1785, 1600, 768))
        assert check(GOOD.replace("origem=iop_spu2_mix",
                                  "origem=x"),
                     True, (1785, 1600, 768))
        assert check(GOOD.replace("breadcrumb=dma", "x=dma"),
                     True, (1785, 1600, 768))
        assert check(GOOD.replace("gpu_fence_age_est_ms=10",
                                  "gpu_proxy_pct=100 busy_ms=10"),
                     True, (1785, 1600, 768))
        print("check_rt76_telemetria_log selftest OK")
        return 0
    if not args:
        print(__doc__)
        return 2
    t = open(args[0], errors="replace").read()
    fails = check(t, recording=recording,
                  clock_declared=clock_declared)
    for f in fails:
        print("FAIL", f)
    print("rt76-telemetria gate:",
          "OK" if not fails else "REPROVADO")
    return 0 if not fails else 1


if __name__ == "__main__":
    sys.exit(main())
