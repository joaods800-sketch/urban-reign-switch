# rt40c — gate GPT (base rt40b a7c261a)

Correção NÃO declarada; nada entregue a João; revisão do pai.
Sem mudança de lógica de apresentação: só instrumentação,
labels e gate.

## Held alinhado (documentação = implementação = gate)

- Implementação: `gpu_rt39_single_source_mode` sempre retorna
  SnapshotLive; o MODO Held nunca é selecionado no direct.
- A imagem exibida é a cópia held quando o snapshot é aceito
  (rt36) ou no snapblack (rt32); `rt40cview=held` conta essa
  imagem exibida, não presents em modo Held.
- Materialize (rt37) roda antes de todo direct, pois
  SnapshotLive é não-Held; falha conta em `rt40cmat=N/failM`.

## Gate por janela (tools/check_rt40c_log.py)

- `barrier_blit_count` novo na linha GS-PRESENT rt40c: delta,
  na janela de 30 presents, do contador cumulativo de barrier
  pré-blit do present (callback só-leitura
  `set_barrier_count_cb` <- `artifactStats().barrierPresents`).
  Gate exige `barrier_blit_count>0` em TODA janela com
  presents>=900 e direct_win>0 (não só presença global).
- Gate exige `mat_fail=0` em toda linha GS-LOGFULL rt40c e
  cumulativo final `rt40cmat>0`.
- Mantém: labels rt40c, janela>=900, trans mode=0 (fonte
  única), view held>0, snaplive_win<=2, sem morte nomeada.
- Sintéticos: saudável OK; barrier=0 numa janela FAIL nomeado;
  mat fail=1 FAIL nomeado; log rt38 do João FAIL nomeado.

## Provas e artefato

- Host test_gpu_sink_plan OK, golden D1195719.
- Sync recomp OK/check OK. 3 TUs `-Wformat -Werror=format` rc0
  (buffer line 256->384 fecha format-truncation pré-existente
  em gs_threaded_backend), archive 74 objetos, relink manual
  libdeko3d não-debug só build/switch, elf2nro --nacp rc0.
  Ninja completo não rodado (sync tocou mtimes; padrão TU +
  archive + relink das rt anteriores).
- Strings: GS-PRESENT/GS-LOGFULL rt40c=1/1,
  barrier_blit_count=1, GS-PRESENT rt40b=0.
- Artefato entrega-jogo/urban-gpu-rt40c.nro 90.734.648 B
  sha256 aab87f8a8c3a1b3c7b7bba9b0c21c6d212deab5deb5dcd0dc1ba6ad1c1f16a1e
  NÃO entregue; revisão GPT do pai.
