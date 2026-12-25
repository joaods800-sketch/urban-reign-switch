# recomp/ — fontes recomp versionadas (rt24b)

Bloqueio GPT da rt24: o NRO era linkado da árvore recomp com
fontes fora de qualquer commit (present/threaded), então o
build não era reproduzível pelo snapshot.

Aqui ficam, nos mesmos caminhos relativos da árvore
`urban-reign-recomp`, os arquivos recomp alterados pelo
projeto novo:

- `runtime/ps2xRuntime/src/lib/ps2_switch_present.cpp/.h`
  (present deko3d, acquire rt24b, fallback framebuffer)
- `runtime/ps2xRuntime/src/lib/gs/gs_threaded_backend.cpp`
  (watchdog rt24b publish/drain)
- `runtime/ps2xRuntime/include/runtime/gs/gs_threaded_backend.h`
- `src/urban/log.cpp/.h` (rt28: fsync critico + stage.txt)
- `runtime/ps2xRuntime/src/lib/ps2_runtime.cpp` (equipe
  quit/missao2: hang-diag rt32-load nomeando a espera
  flagB/CRI/id1, so observacao)
- `runtime/ps2xRuntime/src/lib/Kernel/Stubs/Audio.cpp`
  (equipe quit/missao2: contadores sceSdCallBack/sceSdRemote,
  so observacao)

Licença: estes arquivos são do recomp (GPL-3.0, ver LICENSE
da árvore recomp); ficam segregados em `recomp/` e não fazem
parte do núcleo `src/` do projeto novo.

Reproduzir:

1. `tools/sync_recomp.sh <dir urban-reign-recomp>` copia
   `src/` → `include/ur_novo/` e `recomp/` → árvore recomp,
   falhando se qualquer cópia divergir (`--check` só confere).
2. Compilar as TUs alteradas em `build/switch` (NUNCA
   `build/switch-gsnull`): threaded `-O3`, sink `-O2`,
   present `-Og`, todos `-Wformat -Werror=format`.
3. Archive fresco de `libps2_runtime.a` (74 objetos),
   relink com `libdeko3d` não-debug, `elf2nro --nacp`.
4. Gate de strings do NRO (v30.1/GS-GPU/labels rt24b,
   `urban v13`=0) + sha256 registrado no `docs/LICOES.md`.
5. `recomp/MANIFEST.sha256` lista o sha256 de cada arquivo
   deste pacote e das fontes `src/` que entram no NRO.
