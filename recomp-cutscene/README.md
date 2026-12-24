# Cutscene / IPU (snapshot rt12 para revisão)

Snapshot dos arquivos de filme que vivem na árvore recomp e entram no
NRO rt12, commitados aqui para revisão externa (GPT bloqueou a rt11
porque a cutscene estava sem commit revisável).
rt12: worker core3+prioridade, TEMP-DIAG opt-in, scan byte-wise,
census honesto shown_frames/drop, MOVIE-END 1x/geração, CSC
byte-aligned, FNV opt-in, PIX tol com ndiff<=128.

- `ipu/ps2_ipu.c` + `ps2_ipu_dct.inc`: emulação IPU, origem Ace Combat 5
  static recompilation, Apache-2.0 (texto em `docs/licenses/`).
  rt11 fatia0: instrumentação `PS2X_IPU_STATS` ligada por padrão
  (`=0` desliga), estágios dec_ee/csc/up_drain só em comando commitado,
  resumo `MOVIE-END`, mp1/mp2, shown/drop_est.
- `ipu/ps2_ipu_native.*` + `ipu/native_mpeg2/`: worker nativo MPEG-2
  (decoder GT3 Revisited, MIT, licença junto). rt11 PIX: diff de pixel
  <= `PS2_IPU_NATIVE_PIX_TOL_MAX` (1) é tolerado como arredondamento
  de IDCT — MB usa saída emulada, nativo não morre nem ganha crédito,
  contador `pix_tol` no census; acima da tolerância o caminho antigo
  (budget de 8, fallback emulado) segue intacto.
- `ipu/ps2_ipu_compat.h` / `ps2_ipu_glue.c`: cola com o runtime.
- Fora daqui (árvore recomp, sem snapshot): buffer do census em
  `ps2_runtime.cpp` (ipuLine 2048 / line 2560) e o cronômetro por
  comando em `ps2_memory.cpp` (`PS2X_IPU_STATS=1`).

Sem ISO, sem NRO, sem assets. Revisão precisa responder: tolerância
PIX não mascara divergência real? Instrumentação não muda semântica
nem trava o EE? Fallback emulado intacto?
