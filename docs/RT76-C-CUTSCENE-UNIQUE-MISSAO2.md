# rt76 frente C — cutscene desacoplada / unique census / missão 2

Base rt75 final `33f8e3a`, worktree `urban-rt76c-wt`, branch
`rt76c-cutscene`. **NÃO entregue ao João, sem NRO final, sem
Eden.** Sem GPL/NVDEC: RECVX (MIT) adaptado como desenho
(anel 8 YUV, relógio de áudio, presenter direto, planos
sobem 1×, CSC GPU — já era o nosso); un5/vcs (GPL-3) só
ideia reimplementada limpa (thread decode + anel + jogo
mantém ritmo/skip/legenda; census unique com clock junto,
pior intervalo); CTTR (MIT) census. Decoder MIT nosso
(GT3 Revisited vendored) 2,74–2,82 ms/frame host não é o
gargalo; gargalo era CSC CPU + upload + present sem ring —
present do ring com CSC shader já existia (rt69–75), o que
faltava era anel/produtor de áudio de verdade.
Atlas/menu/quit (frentes A/B) intocados, exceto relabel.

## O que mudou

1. **Cutscene desacoplada** (`src/present/cutscene_ring.hpp`,
   `ps2_ipu_native.cpp`, `audio_out_pool.hpp`,
   `ps2_runtime.cpp` só leitura):
   - Anel 3 → **8 pictures YUV**, lead de decode 120 →
     **240 ms** (~7 frames): burst enche o anel sem `Full`
     segurando o worker; quem prova o gate (≥5/≥3/≥60%
     rt75) empurra de verdade, `pushed>0` por construção.
   - **Relógio de áudio ligado**: pool conta
     `played_frames` (frames liberados pelo audout = tocados
     de verdade); `ps2_runtime` avisa
     `ps2_movie_direct_note_audio_samples(played, 48000)`
     quando muda (mutex áudio → `g_movie_mu`, sem inversão;
     submit/append/pool intocados — áudio que pegou
     preservado). Primeira nota/troca de taxa reancora sem
     salto (antes mídia voltava ao 1º frame: repeat/drop
     espúrio). Presenter consome por PTS × relógio de áudio;
     sem produtor, mono nomeado (`clock=mono`), stale >500 ms
     cai p/ mono contado. Serr fora do ring, repeat cobre o
     PTS, drop/repeat/starved nomeados nos contadores;
     guest mantém ritmo/skip/legenda (L2, fallback livre).
   - Census ganha `rt76c=1 ring=8 ahead_max= audio_notes=`
     (mantém rt72c–rt75c).
2. **Unique diagnóstico** (`gpu_sink_plan.hpp` meter puro +
   `ps2_switch_present.cpp` log 1×/s): census por janela
   `rt76c(cpu_mhz= win_pres= win_unique= win_repeat=
   maxgap_ms= meangap_ms=)` junto do `unique_fps` — clock
   lido via clkrst só p/ log (nunca muda clock), só quadro
   novo conta, repeat nomeado à parte, sem interpolação.
   Busy/wait por thread já vem no heartbeat
   (ee/gif/vu/idle tick) — não duplicado.
3. **Missão 2** (`Kernel/Stubs/CD.cpp`, só contagem,
   semântica CD intacta): `rt76c(cd_max= cd_files= cd_req=
   missao2=exercised_proxy|not_exercised)` no hang-diag;
   `cd_max` = maior fim de leitura (lbn+sectors),
   `cd_files` = arquivos resolvidos. Proxy de exercício:
   `cd_req>=200` (abertura 4csu parou em cd=64; sessão
   longa conhecida chegou a 459) — proxy nomeado, tela
   manda; não-exercitada reprova entrega completa no gate.
4. **Relabel** `id=rt76-tudo-combinada` nos 5 pontos
   (GS-PRESENT/GS-LOGFULL/GS-RT76 watchdog/barrier/
   presented_fps), sem id rt75 em string de log.
5. **Gate** `tools/check_rt76_c_log.py`: selftest OK;
   rejeita logs reais `urban__31__0_4csu.log` (rt74) e
   `urban__30__1_1qd2.log` (rt73) exit 1; exige serve=1
   why=serving pushed>=pres>0 closes=1 prove_at>=5
   audio_notes>0 ou clock=audio, unique>=3 em ≥3 linhas
   com cpu_mhz>0 e janela fechando, missão2 exercitada,
   áudio ready/coherent/peak em regime.

## Prova host (números no relatório da frente)

Simulação ritmo real 4csu (114 ms/pic, pior ordem) +
relógio de áudio 48 kHz + burst de 7 adiantados no anel 8,
em `test_cutscene_ring`; census unique em
`test_gpu_sink_plan`; `played_frames` em
`test_audio_out_pool`. ASan/UBSan `-j1`, TMPDIR em disco,
golden D1195719.

## Teto honesto

Serve/pres provados **só no host** — present CSC nunca
apresentou frame real no Switch; fluidez, legenda e sync
só com tela/log/gravação da mesma sessão do João. Relógio
de áudio depende do audout liberar buffers durante o filme
(áudio do filme pode vir do guest/ADX; se não liberar,
`audio_notes=0 clock=mono` nomeia e o gate reprova — não
finge). `cd_req>=200` é proxy de exercício da missão 2,
não prova de missão: quem prova é a tela. Unique census é
diagnóstico, não ganho de fps: recuperar unique sem perder
anti-pisca segue dependendo das frentes A/B (autoridade/
produtor). Legenda overlay GS do guest, se existir fora do
frame CSC, não é composta pelo present do ring.

## Integração

Conflitos esperados: relabel nos 5 pontos (A/B também
relabelam — mesmo resultado), `recomp/MANIFEST.sha256`
(regenerar união), census em `ps2_ipu_native.cpp`,
`ps2_runtime.cpp` (trecho áudio — B), `gpu_sink_plan.hpp`
meter (A), `ps2_switch_present.cpp` (A). Gate unificado
rt76 deve incluir `check_rt76_c_log.py` como componente C.
Espelhos `ur_novo`: `src/present/cutscene_ring.hpp`,
`src/platform/audio_out_pool.hpp`, `src/gs/gpu_sink_plan.hpp`,
`src/integration/gs_novo_backend.hpp`,
`src/platform/deko3d_sink.cpp` sincronizam via
`tools/sync_recomp.sh` na árvore de produção (conferir
`--check` na integração; aqui não há árvore recomp local).
