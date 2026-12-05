# ADR-002: Theme tokens, type and icons

**Status:** accepted (v1.2, 2026-11-21)

## Decision

- All colours, the type scale, spacing and corner radii are defined once in `apps/studio/theme.cpp`
  (`Theme`). The application style sheet is generated from these tokens. Pages use the
  tokens (`Theme::…`) or roles (`role="heading"`, `"hint"`, `"caption"`), not literal colours.
- **Surfaces** (darkest to lightest): `window`, `panel`, `raised`, plus `border` and
  `borderStrong`. Group boxes are drawn as cards: their title sits above the card in small
  bold muted text.
- **Accents:** teal `signal` for primary actions and the selection, amber `warn`, red-orange
  `alarm`, green `ok`, blue `target` (QNX side).
- **Type:** Segoe UI Variable / Segoe UI for the interface; Cascadia Mono / Consolas for numbers.
  Both are Windows system fonts, so nothing has to be downloaded or shipped. Scale: caption 8 pt,
  body 9 pt, title 11 pt, heading 14 pt, display 20 pt.
- **Icons:** our own line icons (24×24 SVG, 1.75 px stroke, `currentColor`) in
  `apps/studio/icons/`, drawn for SignalLab and covered by the project licence. `Icons::get()`
  renders them in any token colour at any device pixel ratio.
- **One primary button per view** (`accent="true"`). Danger actions use `danger="true"`.

## Consequences

Changing the look means changing tokens, not pages. Icons need no third-party licence.
