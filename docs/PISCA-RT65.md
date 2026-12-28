# rt65 tudo combinada (base rt64 c302afc) — FPS real + HUD/pacing + quit/title + shadow
Ordem João 26/12/2026. NÃO entregue; correção NÃO declarada;
revisão pai/GPT; tela+log mesma sessão/clock/cena decidem.
id=rt65-tudo-combinada em todo log/overlay/gate.

## Log rt64 lido (urban__21__2_l8ad.log, 7357 linhas) + foto
HUD Brad retrato/barra/nome ok, ícone pequeno do corpo verde
sólido, overlay V16. Quit voltou à tela título Urban Reign,
faixa preta no centro, V46, travado ali. Gate rt64 FAILED:
stream_dead, blocked0/cpu_ok0 nas janelas, pacing med117/
max160 (rt63 med25 fluidez, quit travou), exact_segs445
copy_kb10035/janela, seed/rb ~86k KB/janela, hang13,
QuitBegin/End0, ABA0 gs6a0, gif congelado 65s, vsync45.9,
wake64 vsint64 sem efeito, CD191 avançando.

## Causas numeradas e o que entrou
1. FPS real (branch preparada c392845, cherry-pick): overlay
   verde canto superior esquerdo L3+R3, texto `<fps> FPS`
   (sem V/N), FPS = presents bem-sucedidos/s direct+software
   janela 500ms inteiro, log GS-RT65 presented_fps/total.
   Held repetido conta (foi apresentado); falha/vsync guest
   não contam. Não é quadros novos de conteúdo.
2. Pacing med117 + ícone HUD verde: feedback exato p/ TODO
   blend (rt64) = cópia GPU+barreira por seg (445 segs,
   10MB copy/janela) e ícone pequeno quebrou. Amplo dual
   provado rt63 (fluidez med25, HUD ok) volta ao dual
   fixed-function SEM cópia; exact feedback só onde dual
   não é exato (0x44 C>128/premul/Ad/PABE/COLCLAMP).
   Barra de vida intocada (mesmo caminho amplo rt63).
   Contadores rt65_blendgpu_win gpu/exact/amplo/unsafe/
   seed/rb/copy por janela; host amplo_dual197
   exact_needed307 sem interseção (nunca copia no amplo).
3. Quit/title faixa preta: título alcançado mas guest parou
   de submeter (gif 65s, ABA0, wake/vsint 64 sem efeito,
   CD avançando, CRI alternando). Culpados 1-6 mantidos
   (wake/reassert/release fila/stall/CD Pause/vsint nível,
   sem escrever ABA, sem fabricar SIGNAL/FINISH/vsync) +
   culpado 7 novo: stream CD pausado na transição
   quit->título prendendo CRI; watchdog gif>=1s despausa
   stream contado rt65quit cdwake= / rt65cd cdwake=.
   stream_dead é consequência (producer+present congelados
   5s), não causa; gate reprova stream_dead.
4. Pisca: held180/grace3 mantidos, max_age==180, Live
   parcial bloqueado (live=0), black guard só fbw,
   blocked/cpu_ok mesma janela sem cache (gate).
5. Missão2: watchdog passivo/CD Pause/callback mantidos,
   CD wake (causa 3) também cobre loading; native IPU
   segue OFF padrão (suspeito quit/missão2 desde rt54).
6. Decoder shadow (auditoria, fatia segura): medição
   full-frame só (pictures/blocks/push_us/diff amostrado
   1/64), present intocado, SERVE proibido sempre
   (peek nullptr shadow-only, mode COMPARE), opt-in
   moviedecoder.shadow/URBAN_DECODER_SHADOW=1, kill-switch
   moviedecoder.off/=0/movienative.off vence opt-in, cap
   fila 4MiB (estouro desliga shadow contado, nunca
   bloqueia guest), census rt65shadow(on/serve=0/...).
   Sem NVDEC, sem código GPL novo.
7. Identificador: rt64->rt65 em fontes/log/gate; strings
   do NRO com id rt65 e sem rt64 (conferido no build).

## O que não coube (motivo)
- Direct Live parcial: proibido por pisca (rt56).
- Escrever ABA/fabricar produtor quit: proibido; se cdwake
  subir e gif seguir congelado, culpado é estado guest
  CRI/main e rt65diag nomeia a espera.
- SERVE do decoder: proibido nesta fatia (shadow só mede);
  native OFF padrão mantido.
- Seed/rb zero: epoch novo/CPU write exige seed (rt64 doc).

## Riscos
- Ícone verde: hipótese amplo-exact; se ícone for equação
  não-ampla, segue exact e pode seguir verde — foto decide,
  contador amplo/exact na janela do HUD nomeia.
- CD wake despausar stream que o guest pausou de propósito
  (só com gif congelado >=1s, contado; reversível pelo log).
- Shadow opt-in: worker decode compete CPU; cap/kill
  limitam; padrão desligado = zero custo.
- FPS apresentado inclui held repetido: número alto com
  conteúdo parado é possível; pacing/log junto decidem.

## Gate/provas
tools/check_rt65_log.py rejeita log rt64 real l8ad
(labels rt64/stream_dead/blocked0/cpu_ok0/sem FPS),
passa sintético rt65 (janela real transformada + FPS +
shadow serve=0). Host test_gpu_sink_plan OK
(exact2016, amplo197, FPS meter, shadow/quit pure),
golden CRC D1195719. Build só build/switch da árvore
recomp (devkitPro restaurado do backup), TUs mudadas
-Wformat -Werror=format, archive74 ordem build.ninja,
relink libdeko3d não-debug, elf2nro --nacp, strings
rt65 sem rt64, NRO entrega-jogo/urban-gpu-rt65.nro
(sha256/tamanho no commit/LICOES). Snapshot público
limpo sem ISO/NRO/assets se workflow existir.
