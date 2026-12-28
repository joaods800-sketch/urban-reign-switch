# rt40b — correções GPT (base rt40 merge d0660d0/1f8a8d6)

Correção NÃO declarada; nada entregue a João; revisão do pai.

- `guestU32`/`guestU16` (2 sítios guestU32): bounds
  `addr <= PS2_RAM_SIZE - sizeof(v)` antes do memcpy; fora da
  RDRAM retorna 0. Compila nas 3 TUs alteradas.
- Contadores submit/handler no hang-diag, só leitura, nenhum
  valor escrito em ABA: `rt40b(... submit_gif submit_dma
  handler_sig handler_fin aba_sets aba_clears ...)`.
  submit = GIF/DMA submetidos; handler = seriais SIGNAL/FINISH
  entregues ao handler GS (`ps2xGsSignalSerial/FinishSerial`).
- Gate quit `tools/check_quit_rt40b_log.py` separa
  INSTRUMENTATION (exit code) de HYPOTHESIS
  SUPPORTED/WEAKENED/INCONCLUSIVE (relato). Sintético parado =
  SUPPORTED, sintético avançando = WEAKENED, log rt38 = FAIL
  instrumentação. Gate pisca `tools/check_rt40b_log.py`.
- Labels GS-PRESENT/GS-LOGFULL/GS-RT40B barrier_blit rt40b.
- Build limpo: 3 TUs `-Wformat -Werror=format` rc0 (buffer
  overlay 24→32 fecha format-truncation pré-existente),
  archive 74 objetos, relink manual libdeko3d, elf2nro rc0.
  Ninja completo interrompido (recompilava generated inteiro);
  padrão rt anteriores TU+archive+relink.
- Host test_gpu_sink_plan OK, golden D1195719.
- Artefato entrega-jogo/urban-gpu-rt40b.nro 90.767.416 B
  sha256 fd6ebca2464cc53c95af0ec4e5d65468f568a386d6c7520c0e22baba5bb3ceee
