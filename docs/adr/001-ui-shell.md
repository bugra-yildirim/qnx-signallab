# ADR-001: Studio window layout (workbench shell)

**Status:** accepted (v1.2, 2026-11-21)

## Context

Studio started as a list of pages behind a text-only sidebar, with File and Help menus only.
Actions were spread across the pages, nothing showed the project's objects (recordings,
pipelines, blocks, learned models, targets), and there was no place for messages. Comparable
tools (MATLAB apps, Simulink, Edge Impulse, Node-RED, Foxglove) share three elements:

- a toolstrip with grouped actions and context tabs,
- a browser of the project's objects,
- docked, rearrangeable panels around the main view.

## Decision

- `QMainWindow` keeps the existing pages in a `QStackedWidget` as the central area. Pages are
  not rewritten; they move into the shell.
- **Toolstrip** (top tool bar, not movable): tabs HOME, PIPELINE, ANALYZE, LIVE. Each tab
  holds groups of large icon buttons with a caption. The tab follows the shown page and can
  be chosen by hand. Buttons call the pages' public methods only.
- **Navigation** (left tool bar, not movable): icon and label per page, in groups (Design,
  Run, Setup), with the target and run state at the bottom. `Ctrl+1` to `Ctrl+9` open the pages.
- **Docks:**
  - Browser (left): project, pipelines, recordings, blocks, learned models, targets.
  - Console (bottom, hidden at first): messages from every page and dialog.

  Both are listed in View. Their layout is stored per user (`QMainWindow::saveState`) except
  in automated runs (selftest, screenshots, demo), which always start from the default layout.
- Later panels (Python editor, Learner, tutorial) are added as docks or pages of this shell.

## Consequences

- New features plug into one structure instead of each page growing its own buttons.
- Pages stay testable as before. The shell adds checks to the selftest (toolstrip actions,
  shortcuts, browser, console).
- On small screens (1280×720) the Browser starts hidden so the pages keep their width.
