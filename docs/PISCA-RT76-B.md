# rt76 frente B — quit/produtor/áudio (branch rt76b-quit, base rt75 33f8e3a)

João recusou a rt75 sem implementar o melhor dos projetos
abertos (`proactivity/2026-12-28-projetos-abertos/RELATORIO.md`).
Problemas: quit intermitente, produtor parado flagB/ABA=0
sem produtor, GIF congelado, crash pós-Capcom rt74 (log
corta meio linha, causa não provada), áudio pegou na rt73
e preservado — **caminho de áudio intocado** (nenhum
arquivo de áudio, submit/reset/pool idênticos).

**NÃO entregue ao João. Correção NÃO declarada** — só
tela/log/gravação mesma sessão, quit1+quit2, abertura sem
crash e som audível declaram. Sem escrever ABA, sem
fabricar SIGNAL/FINISH/vsync, watchdog não libera por
timeout inventando sinal. Sem Eden, sem GPL/NVDEC (GPL só
ideia reimplementada limpa), sem NRO nesta frente.

## Adoções por projeto/licença

1. **CTTR-NX (MIT, copiar/adaptar com aviso)** — contador
   de comandos SIF sem handler por cid. Reimplementação
   própria da instrumentação (tabela limitada 16 +
   overflow contado, total nunca perde), aviso MIT no
   cabeçalho de `src/gs/produtor_rt76.hpp`, nenhum código
   copiado. Ligação real: `sendSifCommand` retornando
   false (direto e no drain deferido) e RPC sem handler
   (nem emulado nem HLE) contam por cid/sid em
   `iop_subsystem.cpp` (TU IOP sem include ur_novo:
   espelho manual da lógica pura, como na rt75). Retornos
   idênticos, semântica intacta. Token no hang-diag/census:
   `rt76sif(nohandler_total/distinct/overflow/last_cid/
   last_fn/last_mode/last_age_ms/top_cid/top_count)`.
   Instrumentação de quem deveria completar a chamada que
   seta flagB: ledger do último produtor (RPC/SIF notify,
   ABA set amostrado com pc/thread) em
   `rt76quit(expected_producer/last_producer/
   last_producer_age_ms/aba_age_s/aba_sets/aba_clears/
   last_set_pc/last_set_thread/defer_pending/iop_queue/
   nohandler_total)`.
2. **RECVX (MIT)** — wait órfão reportado em vez de
   deadlock silencioso: `classify_wait` puro nomeia o
   produtor esperado (flagB=0 → `gs_handler_10bc38_flagB`;
   flagB setado → `sif_rpc_iop_completion`), o último vivo
   (defer/IOP queue/SIF/RPC/IOP run recentes) e órfão
   (GIF ≥5 s, nenhum produtor vivo, ABA velha). Token
   `rt76wait(orphan/expected/last_alive)` em todo
   hang-diag. Órfão **não libera nada**: só nomeia —
   checklist de produtor por wait, não licença p/ fabricar
   ABA/SIGNAL.
3. **un5-nx/vcs_nx (GPL-3.0, só ideia, reimplementação
   limpa, nenhum código/shader copiado)** —
   - IOP desacoplado do spin do EE: resíduo de ciclos EE
     velho (≥50 ms) posta mesmo com worker ocupado
     (rt73 só postava com worker ocioso; EE girando
     esperando flag sem interagir encalhava a
     completacao) furando o lag p/ join+drain entregar o
     que o IOP já produziu de verdade — sem avançar
     relógio inventando evento. Spin do join cede CPU ao
     worker a cada 1024 voltas (girar puro rouba o
     produtor esperado). Token
     `rt76iop(residue_busy_post/join_yield)`.
   - Ordem de shutdown fechar GS antes de sair: já era
     GS→present; agora breadcrumb por etapa com ordem
     conferida (`rt76shutdown(step/order_ok)`: request_stop
     → iop_join → gs_close → present_close → done), etapa
     fora de ordem nomeada.
   - Crash breadcrumb reforçado: anel de 16 eventos de
     transição (ABA set/clear amostrado, GIF freeze/resume,
     watchdog) + linha imediata `rt76crumb(event=...)` no
     freeze/resume (transição filme/menu/quit) e resumo
     `rt76crumb(last/a/b/age_ms/total)` no hang-diag —
     último ponto nomeado antes do corte pós-Capcom.

Relabel `id=rt76-tudo-combinada` nos 5 pontos
(GS-PRESENT/GS-LOGFULL/GS-RT75 watchdog/barrier/
presented_fps; prefixos rt75 ficam, tokens históricos
rt75quit/rt75iop/rt73audio/rt72audio ficam).

## Teto honesto

- Contador sem handler cobre SIF cmd + RPC nesta TU;
  SIF.cpp/EeScheduler da árvore de produção (não
  versionados) seguem fora — comando perdido lá dentro
  não é contado aqui.
- Wait órfão é diagnóstico nomeado, não conserto: se o
  produtor morreu acima do GS, o hang continua, agora com
  nome. Correção do quit segue não provada.
- Resíduo ocupado força join: EE pode bloquear até o fim
  do batch em voo (limitado, é o caminho de interação
  existente); custo em combate não medido no Switch.
- Breadcrumb ABA só entra no anel (linha imediata só
  freeze/resume); flush no Switch depende de
  `urban::log::write` gravar por chamada — se houver
  buffer, o corte pode comer a última linha.
- Gate exige tokens rt76 exercitados: sessão limpa sem
  freeze/hang reprova por falta de prova do produtor,
  não por falha observada.
- Áudio: preservação por não-tocar + gate ready/coherent/
  regime; audível só a tela dele declara.

## Provas host

- `test_produtor_rt76` novo (nohandler tabela/overflow,
  wait órfão/esperado, resíduo/spin, shutdown/crumb),
  ASan/UBSan `-j1` TMPDIR em disco
  (`build/host-rt76b`, Make p/ não disputar ninja):
  alvo produtor rt69/rt70/rt73/rt74/rt75/rt76 + audio +
  cutscene **ctest 8/8**, `golden_crc` = **D1195719**.
- Gate `tools/check_rt76_b_log.py`: selftest OK; rejeita
  logs reais `urban__31__0_4csu.log` e
  `urban__30__1_1qd2.log` exit 1. Exige id rt76 sem id
  rt75, progresso além da abertura, áudio ready=1/
  coherent/regime, tokens rt76 quit exercitados com
  produtor nomeado, hang com ring frozen/rt70wait/
  defer_flush≤defer_set e nenhum hang sem produtor
  esperado nomeado.
- TUs Switch compiladas isoladas (devkitA64, flags reais
  de `build/switch` da produção, `-Wformat
  -Werror=format`): `iop_subsystem.cpp`, `ps2_memory.cpp`,
  `ps2_runtime.cpp` rc=0 (shim de include só p/
  `produtor_rt76.hpp` novo; espelhos ur_novo da produção
  conferidos em sync antes, **não sincronizados** nesta
  frente — integração sincroniza). Sem NRO/Eden.

## Merge (integração)

Branch `rt76b-quit` sobre `33f8e3a`. Arquivos:
`src/gs/produtor_rt76.hpp` (novo), `tests/test_produtor_rt76.cpp`,
`CMakeLists.txt`, `tools/check_rt76_b_log.py`, este doc,
`iop_subsystem.cpp`, `ps2_runtime.cpp`, `ps2_memory.cpp`
(só acessor defer), relabel 5 pontos, `recomp/MANIFEST.sha256`.
Conflitos prováveis: relabel id e manifest com frentes A/C
(mudança idêntica de id), `ps2_runtime.cpp` se C tocar
census/hang-diag, CMake se A/C somarem teste na mesma
linha. Leitura do teste: abertura completa sem crash,
quit1+quit2 mesma sessão voltando ao título, hang (se
houver) com rt76quit/rt76wait/rt76sif/rt76iop/rt76crumb +
ring frozen e defer_flush≤defer_set, áudio audível +
ready/coherent/regime. Qualquer item falho = correção
NÃO declarada, hipótese morta declarada.
