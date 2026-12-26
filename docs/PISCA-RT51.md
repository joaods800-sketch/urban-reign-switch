# Pisca rt51 — formato pixel/alpha do frame, base rt49 392a48b
Joao testou rt49: menu start no combate 99% perfeito,
cenario pisca preto em algumas areas, as vezes HUD.
Rt50 nearest: continua e menu piscou mais (regrediu);
descartada. Base volta rt49: HUD cap128 + blend replay
CPU + flush ordenado + Z efetivo, filtro linear intacto.

## Investigacao formato/alpha (fato de codigo)
- Scanout CPU forca alpha FF em todo pixel apresentado.
- RT GPU e RGBA8_Unorm e guarda o alpha GS: seed do
  direct/held forca FF, mas draw GPU escreve src.a e o
  blend usa fatores alpha One/Zero (alpha = src.a).
- Blit direct RT->swapchain RGBA8 copiava esse alpha p/
  a imagem apresentada. Area semeada opaca alternando
  com area desenhada com alpha GS menor pode escurecer/
  piscar preto no compositor, em cenario e HUD.
- Formato RT nao muda: alpha GS interno e necessario
  p/ materialize/feedback/dst-alpha. So a apresentacao.

## Experimento unico
Swapchain DkImageFormat_RGBX8_Unorm (4o canal X,
ignorado/opaco; formato presente na tabela de formatos
de swapchain do deko3d). RT/atlas/ABA/captura/HUD/blend/
ordem/Z/filtro linear intactos. Labels rt51.
Linhas GS-RT51 swapchain=RGBX8 alpha=opaque (init) e
GS-RT51 barrier ... swapchain=RGBX8 (present direct).

## Gate
tools/check_rt51_log.py: GS-RT51 swapchain RGBX8 +
barrier RGBX8 obrigatorios, janela direct>=900
barrier>0 snapd=0, blend janela completo (replay_ok>=
refused, replay_fail=0, drawn=0), ordem flush>=cross
por janela e cross>0 no conjunto (janela menu
refused>0/cross=0 legitima, log rt49), mat fail=0,
view held>0, hudrefresh>0, sem morte, labels rt51
rejeitando rt50/rt49 e anteriores. z fixed contado,
nao gate (0 no log rt49). Sintetico (log rt49
relabelado + linhas RGBX8) OK; logs rt49 e rt50 reais
rejeitados nomeados.
Leitura: preto menor/sumido sem regredir menu =
alpha do frame participava; igual/pior = formato/
alpha morto. Correcao NAO declarada; tela do Joao
decide. NAO entregue; revisao pai/GPT decide.
Build: sync recomp OK + check OK, rebuild limpo
completo 90 TUs (74 archive + 16 main) so build/switch
-Wformat -Werror=format rc0, archive fresco 74,
relink libdeko3d nao-debug, elf2nro rc0. Host
test_gpu_sink_plan OK, golden D1195719. NRO
entrega-jogo/urban-gpu-rt51.nro sha256
7872839d907e55ae7f9bc73b317b3887b3e7d18f9a3403ded023bef5b19ef4fc,
90955832 B, strings GS-PRESENT/GS-LOGFULL rt51=1/1,
GS-RT51 swapchain RGBX8=1, rt49/rt50 present=0,
blit=nearest=0.
