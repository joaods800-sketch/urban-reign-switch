# rt66 tudo combinada — contador honesto + quit instrumentado

Base rt65 (`f25f231`), log `urban__22__0_t0zs.log`: gate OK,
pacing mediano 23 ms/máximo 111 ms, mas contador presented
45–47 no menu e João viu 10–15 no combate — presented contava
held repetido. Correção NÃO declarada; tela/log/gravação da
mesma sessão decidem. Identificador `id=rt66-tudo-combinada`.

## Numerado

1. **Contador só quadro novo:** overlay verde L3+R3 mostra
   FPS único = primeiro present bem-sucedido de composição
   completa com conteúdo ainda não contado. Direct: snapshot
   normal aceito em fase completa, conteúdo mudado, commit só
   após callback ok. Software: scanout fresco completo (não
   held guard/cache/suspeito), conteúdo mudado, ponte latch
   frontend→runtime consumida uma vez. Held, recaptura,
   snapshot preto/inválido, Live parcial, cache e HUD refresh
   sobre held nunca contam. Log 1×/s mantém presented +
   unique + repeat para provar o fator de repetição no mesmo
   log da tela. Quadro completo pulado/coalescido sem exibir
   não conta: é FPS único exibido, não produção do guest.
2. **Quit instrumentação:** linha de 5 s ganha IMR, SIGLBLID,
   IO (GIF/VIF/IPU/DMA) e `same_pc_lines` (spin vs progresso).
   Latches só-leitura: último SIGNAL/FINISH entregue ou
   enfileirado (kind/id/mask/queued/CSR antes/idade), último
   ack CSR do EE (valor/CSR antes-depois/contagem/idade) e
   último GIF submetido (path/src/tamanho/GIFtag/idade).
   Sem escrever ABA, sem fabricar SIGNAL/FINISH/evento.
   Watchdog/reassert/cdwake dos culpados 1–7 mantidos.
3. **Pisca/HUD:** held180/grace3, Live parcial bloqueado,
   black guard só fbw, amplo dual sem cópia, exact só
   não-amplo, barra de vida intocada — tudo como rt65.
4. **Missão 2:** watchdog passivo/CD Pause/callback mantidos.
5. **Decoder:** shadow full-frame só medição, SERVE proibido,
   opt-in, kill-switch, cap 4 MiB, native IPU OFF padrão.
   Sem NVDEC/GPL.

## Provas

- Host `test_gpu_sink_plan` OK: presented32/unique8 com novo
  a cada 4º, janela só repetidos unique0, truth table do
  candidato, exact2016, amplo197; golden CRC `D1195719`.
- Gate `tools/check_rt66_log.py` rejeita log real rt65
  `t0zs` (labels rt65, sem unique, sem rt66wait/last*) e
  passa sintético transformado do mesmo log. Gate FPS
  idem. Sintético prova o gate, não a correção.
- Build só `build/switch`, TUs mudadas `-Wformat
  -Werror=format`, archive fresco 74, relink libdeko3d
  não-debug, elf2nro `--nacp`, strings rt66 sem rt65.

## Leitura no teste

Mesma sessão gravação+log, mesmo clock/cena: combate unique
perto dos 10–15 que João viu com presented acima e repeat
dominando; menu unique sobe; HUD/pisca iguais ou melhores
que rt65; missão 2 carrega; quit repetido — se travar, log
nomeia último SIGNAL/FINISH, ack, GIF, IMR/SIGLBLID e PC.
