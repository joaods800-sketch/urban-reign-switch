# Pisca rt49 — profundidade Z, base rt48 ecea317
Joao testou rt48: alguma melhora, ainda pisca em preto.
Gate rt48 OK no log dele. Base mantida: HUD cap128 (rt44)
+ blend replay CPU (rt47) + flush ordenado (rt48).

## Investigacao Z (fato de codigo)
- CPU (pixel_pipe): ztest off nunca rejeita pixel; zwrite
  so escreve. Teste so com ZTE ligado e ZTST != ALWAYS.
- GPU (deko3d_sink): seg.use_z = zwrite || (ztest &&
  zfunc != ALWAYS) liga depthTestEnable tambem p/ escrita
  sem teste, e seg.zfunc herdava o ZTST cru. Com ZTE off,
  zwrite on e ZTST residual GEQUAL/GREATER, a GPU rejeitava
  pixel que a CPU aceita = buraco preto onde a cena redesenha
  sobre depth maior. Assinatura compativel com pisca preto.

## Experimento unico
Func efetiva = ztest ? ZTST : ALWAYS
(gpu_rt49_z_effective_func). Teste real inalterado.
HUD/blend/ordem/atlas/ABA/captura intactos.
Contadores rt49z_win=fixed/test/write (deltas janela):
fixed = segs corrigidos, test = teste real, write = zwrite.

## Gate
tools/check_rt49_log.py: protecoes rt48 (blend janela,
ordem cross/flush, barrier, snapd=0, mat_fail=0, view
held>0, hudrefresh>0) + z_fixed_win_max>0 (mecanismo
exercitado; fixed=0 em tudo = hipotese nao exercitada,
gate falha nomeado). Labels rt49 rejeitando rt48 e
anteriores. Sintetico (log rt48 relabelado + z injetado)
OK; log rt48 real rejeitado.
Leitura: preto menor/sumido com fixed>0 = Z residual
participava; igual/pior = Z morto, foco formato/escala.
Correcao NAO declarada; tela do Joao decide. NAO entregue;
revisao pai/GPT decide.
Build: sync recomp OK + check OK, rebuild limpo completo
90 TUs -Wformat -Werror=format rc0, archive 74, relink
libdeko3d nao-debug, elf2nro rc0. Host test_gpu_sink_plan
OK, golden D1195719. NRO entrega-jogo/urban-gpu-rt49.nro
sha256 e6cdbf695c0d7d1b60e428cb8a58aa8eb2d98caa464ba6c85eea52e0ce7bc010,
90955832 B, strings rt49/rt49z_win presentes, rt48 ausente.
