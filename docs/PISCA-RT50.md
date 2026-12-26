# Pisca rt50 — blit nearest, base rt49 392a48b
Joao testou rt49: menu start no combate 99% perfeito,
cenario ainda pisca preto em algumas areas. Log rt49:
z fixed=0 (Z nao exercitado), gate rt49 falhou por
cross=0 em janelas de menu e fixed=0. Base mantida:
HUD cap128 (rt44) + blend replay (rt47) + flush
ordenado (rt48) + Z efetivo (rt49).

## Investigacao formato/escala/recorte (fato de codigo)
- Blit direct RT->swapchain (presentImageView) e staging
  escalavam com FilterLinear por padrao; nearest so via
  flag opt-in gs_present_nearest, nunca ligada nos testes.
- Linear amostra texels vizinhos na escala: onde o RT tem
  preto ao lado da cena, a mistura puxa preto p/ dentro da
  area desenhada = pisca preto em areas do cenario.
- Formato RT/swap RGBA8_Unorm dos dois lados; recorte
  srcRect = frame inteiro, dst aspect-fit estavel
  (dst_rect_changes nao disparou como suspeito).

## Experimento unico
FilterNearest forcado no blit principal (direct +
staging), sem flag (gpu_rt50_blit_nearest). HUD/blend/
ordem/Z/atlas/ABA/captura intactos. Labels rt50.
Linha GS-RT50 barrier ... blit=nearest.

## Gate
tools/check_rt50_log.py: blit=nearest obrigatorio, janela
direct>=900 barrier_blit_count>0, blend janela completo,
ordem flush>=cross por janela e cross>0 no conjunto
(rt49 log provou janela de menu refused>0 cross=0
legitima), snapd=0, mat fail=0, view held>0,
hudrefresh>0, sem morte, labels rt50 rejeitando rt49 e
anteriores. z fixed contado, nao gate (0 no log rt49).
Sintetico (log rt49 relabelado + blit=nearest) OK; log
rt49 real rejeitado nomeado.
Leitura: preto menor/sumido = escala/filtro participava;
igual/pior = blit morto, foco formato de pixel do RT/
alpha do frame. Correcao NAO declarada; tela do Joao
decide. NAO entregue; revisao pai/GPT decide.
Build: sync recomp OK + check OK, rebuild limpo completo
90 TUs -Wformat -Werror=format rc0, archive 74, relink
libdeko3d nao-debug, elf2nro rc0. Host test_gpu_sink_plan
OK, golden D1195719. NRO entrega-jogo/urban-gpu-rt50.nro
sha256 03fdaf750b66b52c8296b2856a56e010988eb6cda91ed34e0afc56c159d29035,
90955832 B, strings rt50/blit=nearest presentes, rt49 ausente.
