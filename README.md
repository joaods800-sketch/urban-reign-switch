# Urban Reign — projeto novo (do zero)

Recomp/port de Urban Reign (PS2, SLUS-21209) para Nintendo Switch,
reiniciado do zero por decisão do Victor em 19/12/2026. O projeto
anterior foi cancelado e arquivado em `~/workspace/urban-reign-arquivo-20261219/`
(última build rodável v30.1 preservada lá; código antigo é só referência,
nunca base).

## Regras do Victor
1. **Código só quem mexe é o Claude** (maestro do projeto).
2. **GPT só quando o Claude acabar o limite** — e, se for pra código,
   usar o modo code dele. GPT decide/builda na emergência, Claude revisa depois.
3. **Blocos primeiro, fps depois.** Zero artefato em blocos é o portão nº 1.
4. **Uma autoridade só de imagem** — lição dos ports PS2 com IA: nenhum
   port que funciona otimiza cópia entre duas VRAMs. Nada de duas cópias.
5. Metas: **30 fps estáveis** no Switch (20 é marco), **1080p é a maior
   meta**, acima até dos 30. Tela e sensação do Victor mandam sobre contador.
6. Build grande de maior ganho; correção de ~1% acumula, não vira build.
7. Nenhuma sonda/diagnóstico automático ligado por padrão que possa travar.
8. Comandos no padrão PlayStation (posição física dos botões).
9. Tudo commitado em git, passo a passo, pra ajudar a revisão.
10. GPL do PCSX2 não entra no NRO sem decisão expressa do Victor.

## Estrutura
- `docs/` — decisão, lições, briefing do Claude, arquitetura, extensões.
- `src/` — código do projeto novo (só o Claude escreve aqui).
- `tools/` — scripts de build/pacote (só o Claude escreve aqui).
- `tests/` — testes host (só o Claude escreve aqui).

## Começo
Leia `docs/BRIEFING-CLAUDE.md` (briefing completo pro maestro) e
`docs/LICOES.md` (o que o projeto cancelado provou e o que falhou).
