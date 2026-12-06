# ADR-007: Tutorials in Studio, and the same text as codelabs

**Status:** accepted (v1.5, 2026-11-21)

## Decision

- A tutorial is one Markdown file in `examples/tutorials/` (`signallab.tutorial/1`). Front matter
  gives `id`, `title`, `summary`, `minutes` and optional `requires` (`python`, `qnx`).
- Every `## ` heading starts a step. The lines right after the heading, up to the first
  blank line, are step settings:

  ```markdown
  ## Learn the healthy baseline
  target: button:Learn baseline
  when: learned
  do: learn

  Detectors such as the Mahalanobis block learn what "healthy" looks like…
  ```

  - `target`: what to highlight. One of:
    - `nav:<page>` — a navigation entry
    - `strip:<label>` — a toolstrip button
    - `button:<text>` — a button (for cards: their title)
    - `box:<title>` — a group box
    - `tab:<text>` — a tab
    - `object:<name>` — a widget by object name
    - `page` — the current page

    Alternatives are separated by `|`. A match that is in view wins over one scrolled out of
    view; the panel scrolls the page to the target.
  - `when`: the condition that completes the step, from a fixed list: `page <name>`,
    `example <name>`, `selected <block id>`, `added <block type>`, `learned`, `ran`, `alarm`,
    `recording`, `filter <kind>`, `editor`, `trained`, `live`, `livealarm`, `stopped`,
    `learner`, `used`, or `manual` (the user presses Next). Conditions on events (`example`,
    `added`, `ran`, `alarm`, `trained`, `learner`, `used`) count only what happened after the
    step started, so a step is never skipped because of earlier work.
  - `do`: what **Do it for me** performs, from a fixed list of actions: `page`, `example`,
    `recording`, `select`, `add`, `addpy`, `learn`, `run`, `flow`, `lastrun`, `deploy sim|qnx`,
    `fault <board command>`, `stop`, `filter <kind> <f1> [f2] [fir]`, `filteradd`, `editor`,
    `train`, `learner preset|frames|features|models|run|use …`, `qnx refresh`. Several actions
    are separated by `;`.
- The tutorial panel (a dock) shows the step and its state. An overlay dims the window except
  the target. A step completes when its condition holds; the panel then moves on by itself.
  Progress is saved per tutorial.
- `signallab-studio --export-codelabs DIR` writes the same tutorials as plain Markdown codelabs
  (settings lines removed). `docs/tutorials/` is generated this way.
- The selftest runs every tutorial with **Do it for me** on each step and checks that the
  step's target exists when the step starts and that its condition then holds. A tutorial that
  no longer matches the UI fails the test. Tutorials that need Python or the QNX target
  (`requires`) run when those are available (`--selftest --qnx`).

## Consequences

Tutorials cannot drift from the product: the selftest runs them. Conditions and actions are
fixed code, so a tutorial file cannot do anything Studio does not offer through its pages.
