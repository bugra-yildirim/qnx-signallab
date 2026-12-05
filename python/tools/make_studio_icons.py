"""Writes SignalLab Studio's line icons (apps/studio/icons/*.svg) and the icon list in studio.qrc.

The icons are drawn for SignalLab (24x24, 1.75 px round stroke, currentColor) and are covered
by the project licence. Studio recolours them at run time (apps/studio/icons.cpp).

    python python/tools/make_studio_icons.py
"""

from pathlib import Path

ICONS = {
    # navigation
    "home": '<path d="M3 11l9-7 9 7"/><path d="M5 10v10h5v-6h4v6h5V10"/>',
    "wave": '<path d="M2 12h3l2-6 3 12 3-9 2 5 2-2h5"/>',
    "pipeline": '<rect x="3" y="4" width="6" height="5" rx="1.5"/><rect x="15" y="4" width="6" height="5" rx="1.5"/>'
                '<rect x="9" y="15" width="6" height="5" rx="1.5"/><path d="M9 6.5h6M6 9v3h6v3M18 9v3h-6"/>',
    "filter": '<path d="M3 17c3 0 4-10 9-10s6 10 9 10"/><path d="M3 21h18"/>',
    "chip": '<rect x="6" y="6" width="12" height="12" rx="2"/><path d="M9 2v4M12 2v4M15 2v4M9 18v4M12 18v4M15 18v4'
            'M2 9h4M2 12h4M2 15h4M18 9h4M18 12h4M18 15h4"/>',
    "live": '<circle cx="12" cy="12" r="2"/><path d="M7.8 7.8a6 6 0 0 0 0 8.4M16.2 7.8a6 6 0 0 1 0 8.4'
            'M4.9 4.9a10 10 0 0 0 0 14.2M19.1 4.9a10 10 0 0 1 0 14.2"/>',
    "compare": '<rect x="3" y="4" width="7" height="16" rx="1.5"/><rect x="14" y="4" width="7" height="16" rx="1.5"/>'
               '<path d="M10.5 10h3M10.5 14h3"/>',
    "server": '<rect x="4" y="3" width="16" height="7" rx="1.5"/><rect x="4" y="14" width="16" height="7" rx="1.5"/>'
              '<path d="M8 6.5h.01M8 17.5h.01M12 10v4"/>',
    "link": '<path d="M9 15l6-6"/><path d="M11 6l1-1a4 4 0 0 1 6 6l-1 1M13 18l-1 1a4 4 0 0 1-6-6l1-1"/>',
    # files
    "file-new": '<path d="M14 3H7a2 2 0 0 0-2 2v14a2 2 0 0 0 2 2h10a2 2 0 0 0 2-2V8z"/><path d="M14 3v5h5M12 11v6M9 14h6"/>',
    "folder": '<path d="M3 7a2 2 0 0 1 2-2h4l2 2h8a2 2 0 0 1 2 2v8a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2z"/>',
    "save": '<path d="M5 3h11l5 5v11a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2V5a2 2 0 0 1 2-2z"/><path d="M7 3v5h8V3M7 21v-7h10v7"/>',
    "recording": '<path d="M14 3H7a2 2 0 0 0-2 2v14a2 2 0 0 0 2 2h10a2 2 0 0 0 2-2V8z"/><path d="M14 3v5h5"/>'
                 '<path d="M8 15l2-3 2 4 2-5 2 4"/>',
    "clock": '<circle cx="12" cy="12" r="9"/><path d="M12 7v5l3 2"/>',
    # run
    "play": '<path d="M7 4l13 8-13 8z"/>',
    "deploy": '<path d="M12 14V3M7.5 7.5L12 3l4.5 4.5"/><rect x="3" y="14" width="18" height="7" rx="1.5"/><path d="M7 17.5h.01"/>',
    "stop": '<rect x="6" y="6" width="12" height="12" rx="1.5"/>',
    "learn": '<path d="M11 3l1.8 4.7L17.5 9.5l-4.7 1.8L11 16l-1.8-4.7L4.5 9.5l4.7-1.8z"/>'
             '<path d="M18.5 14l.8 2.2 2.2.8-2.2.8-.8 2.2-.8-2.2-2.2-.8 2.2-.8z"/>',
    "check": '<circle cx="12" cy="12" r="9"/><path d="M8 12.5l2.5 2.5L16 9.5"/>',
    "plus": '<rect x="3" y="3" width="18" height="18" rx="3"/><path d="M12 8v8M8 12h8"/>',
    "flow": '<circle cx="5" cy="12" r="2"/><circle cx="19" cy="6" r="2"/><circle cx="19" cy="18" r="2"/>'
            '<path d="M7 12h3.5l3-6H17M10.5 12l3 6H17"/>',
    "spectrogram": '<rect x="3" y="4" width="18" height="16" rx="2"/><path d="M7 16v-3M10 16V8M13 16v-6M16 16v-4"/>',
    "record": '<circle cx="12" cy="12" r="8"/><circle cx="12" cy="12" r="3.5" fill="currentColor" stroke="none"/>',
    "bell": '<path d="M6 16v-5a6 6 0 0 1 12 0v5l2 2H4z"/><path d="M10 20a2 2 0 0 0 4 0"/>',
    "zap": '<path d="M13 2L4 14h7l-1 8 9-12h-7z"/>',
    "wrench": '<path d="M14.7 6.3a4 4 0 0 0-5.4 5.1L3 17.7 6.3 21l6.3-6.3a4 4 0 0 0 5.1-5.4l-2.6 2.6-2.6-.6-.6-2.6z"/>',
    "power": '<path d="M12 3v8"/><path d="M6.3 6.3a8 8 0 1 0 11.4 0"/>',
    "shield": '<path d="M12 3l8 3v6c0 4.5-3.4 8-8 9-4.6-1-8-4.5-8-9V6z"/><path d="M9 12l2 2 4-4"/>',
    # view, help
    "demo": '<rect x="3" y="4" width="18" height="12" rx="2"/><path d="M10 7.5l4 2.5-4 2.5z"/><path d="M12 16v4M8 20h8"/>',
    "console": '<rect x="3" y="4" width="18" height="16" rx="2"/><path d="M7 9l3 3-3 3M13 15h4"/>',
    "panel-left": '<rect x="3" y="4" width="18" height="16" rx="2"/><path d="M9 4v16"/>',
    "help": '<circle cx="12" cy="12" r="9"/><path d="M9.5 9.5a2.5 2.5 0 1 1 3.5 2.3c-.6.3-1 .8-1 1.5v.7M12 17h.01"/>',
    "book": '<path d="M4 5a2 2 0 0 1 2-2h13v16H6a2 2 0 0 0-2 2z"/><path d="M4 19V5M8 7h7"/>',
    "block": '<path d="M12 3l8 4.5v9L12 21l-8-4.5v-9z"/><path d="M4 7.5l8 4.5 8-4.5M12 12v9"/>',
    "monitor": '<rect x="3" y="4" width="18" height="12" rx="2"/><path d="M8 20h8M12 16v4"/>',
    "arrow-right": '<path d="M5 12h14M13 6l6 6-6 6"/>',
    "gauge": '<path d="M4 18a8 8 0 1 1 16 0"/><path d="M12 18l4-5"/>',
}

HEAD = ('<svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" fill="none" '
        'stroke="currentColor" stroke-width="1.75" stroke-linecap="round" stroke-linejoin="round">')


def main() -> None:
    root = Path(__file__).resolve().parents[2] / "apps" / "studio"
    out = root / "icons"
    out.mkdir(exist_ok=True)
    for name, body in ICONS.items():
        (out / f"{name}.svg").write_text(HEAD + body + "</svg>\n", encoding="utf-8")
    files = "\n".join(f'    <file alias="icons/{n}.svg">icons/{n}.svg</file>' for n in sorted(ICONS))
    qrc = ('<!DOCTYPE RCC>\n<RCC version="1.0">\n  <qresource prefix="/">\n'
           '    <file alias="signallab.png">resources/signallab.png</file>\n'
           f'{files}\n  </qresource>\n</RCC>\n')
    (root / "studio.qrc").write_text(qrc, encoding="utf-8", newline="\n")
    print(f"{len(ICONS)} icons written to {out}")


if __name__ == "__main__":
    main()
