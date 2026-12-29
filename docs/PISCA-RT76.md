# rt76 tudo combinada FINAL (id=rt76-tudo-combinada)

Merge em worktree `urban-rt76-final-wt`, branch
`rt76-tudo-combinada`, base rt75 `33f8e3a` (João recusou
a rt75 sem implementar o melhor dos projetos abertos):
A gráfico `a22ee8a` + B quit `4862c00` +
C cutscene `a693772`. Conflitos só de label
GS-RT75→GS-RT76/manifest; resolução preservou
note_present/quarentena da A e census da C (quote
MOVIE-DIRECT ring8 corrigida na integração).
Relatório base:
`proactivity/2026-12-28-projetos-abertos/RELATORIO.md`.
**NÃO entregue ao João. Correção NÃO declarada** —
só tela/log/gravação mesma sessão, mesmo clock/cena.
Revisão GPT (humano) antes de teste. Sem Eden
(cancelado), sem GPL/NVDEC (GPL só ideia limpa).

## O que entrou junto (projeto/licença)

- **A gráfico** (`a22ee8a`, `docs/PISCA-RT76-A.md`):
  CTTR-NX MIT pools kept×transiente (sprite
  menu/HUD/Capcom kept até 1/4 do atlas, combate/
  feedback nunca expulsa kept, varevict nunca kept,
  defrag preserva kept), proteção batch corrente,
  guarda de serial; GT4 Revisited MIT reuso só após
  fence+3 presents (quarentena, escape contado);
  CTTR snapshot interseção `cover∩frame−valid` +
  word-set fusão cópias gap≤64px. Token `rt76_win`.
  Não entraram buddy/identidade bloco256B/Exact
  palavra-a-palavra na barreira (teto declarado).
- **B quit/produtor** (`4862c00`, `docs/PISCA-RT76-B.md`):
  CTTR MIT contador SIF sem handler por cid +
  ledger último produtor flagB (`rt76sif`/`rt76quit`);
  RECVX MIT wait órfão nomeado (`rt76wait`, não
  libera nada); un5/vcs GPL só ideia — IOP resíduo
  ocupado posta/join cede, shutdown GS antes de
  sair, crash breadcrumb anel16+`rt76crumb`.
  Áudio intocado. Sem escrever ABA/fabricar
  SIGNAL/FINISH/vsync.
- **C cutscene/unique/missão2** (`a693772`,
  `docs/RT76-C-CUTSCENE-UNIQUE-MISSAO2.md`): RECVX
  MIT anel 3→8 pictures, lead 240ms, relógio de
  áudio real (played_frames, só leitura, submit
  intocado), presenter PTS×áudio, serr fora do
  ring; un5/vcs ideia census unique+clock
  (`rt76c(cpu_mhz=...)`, só quadro novo); missão2
  proxy nomeado `rt76c(cd_max/cd_files/cd_req/
  missao2=...)`, semântica CD intacta.

Preservados: sprite dual CPU rt69/rt75, combate
suave sem pisca, HUD vida, held180/grace3, Live
parcial bloqueado, black guard fbw, contador só
quadro novo, save, áudio que pegou, golden
D1195719.

## Gate unificado

`tools/check_rt76_tudo_log.py` = identidade 5 pontos
+ check() A/B/C. Selftest OK; rejeita logs reais
rt74 `4csu` e rt73 `1qd2` exit1. Exige, entre
outros: matpartial0 combate≥900 exact>0,
sprite_exact_refused0, shelf não cega, kept/quar/
isect exercitados, produtor nomeado/defer_flush≤
defer_set, áudio ready/coherent, cutscene serve=1
why=serving pushed≥pres>0 closes prove_at≥5
audio_notes>0, unique≥3 com cpu_mhz>0, missão2
exercitada (proxy).

## Provas host / build / artefato

- Host ASan/UBSan `-j1` TMPDIR em disco
  (`build/host-asan-j1`, RelWithDebInfo, UR_SANITIZE):
  **ctest 30/30** (29 da rt75 + test_produtor_rt76),
  `golden_crc` = **D1195719**. Manifest 61
  `sha256sum -c` OK. Build host retomado após
  SIGTERM/OOM no test_gpu_classifier (cc1plus
  killed), fechou com `-k`.
- Sync produção OK (`sync_recomp.sh` + `--check`).
  Atenção: 1ª build Switch saiu sem tokens B/C
  (árvore produção sobrescrita durante o build,
  strings rt76=3/rt76sif=0); re-sync + rebuild
  conferido por strings. Só `build/switch`
  produção (nunca gsnull), 11 TUs
  `-Wformat -Werror=format`, archive 74+IOP27,
  relink libdeko3d não-debug, elf2nro --nacp rc=0.
- Artefato: `entrega-jogo/urban-gpu-rt76.nro`
  (árvore principal urban-reign-novo)
- sha256 `1e3509775a4c9c83c977cb55eef1d94180b2db9cc11e8d2768e1b3ad3be7f7e9`
- tamanho 91250744 B
- strings: `rt76-tudo-combinada`=5,
  `rt75-tudo-combinada`=0, `rt76_win`/`rt76sif`/
  `rt76quit`/`rt76wait`=1, `rt76c`=5,
  `rt76crumb`=2, `MOVIE-DIRECT`=4.

## Teto honesto

Menu/HUD/Capcom sem embaralhar, abertura sem crash,
matpartial=0, quit repetido, áudio audível,
cutscene serve/pres, unique/pisca e missão2 NÃO
provados no Switch. Kept teto 1/4; quarentena do
último uso; wait órfão é diagnóstico; serve só
host; relógio áudio depende audout no filme;
cd_req≥200 é proxy. Autoridade única GPU segue
teto arquitetural. Rollback rt69 anti-pisca/menu,
rt68 unique 7–8, rt60 visual, rt63 desempenho.
