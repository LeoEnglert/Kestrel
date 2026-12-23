#!/usr/bin/env python3
"""Render board/board.json into board/index.html (a self-contained page).

The page is styled like a Windows 2000 application window, matching the
product. Data is embedded as JSON and rendered client-side with escaping.
"""
import json
import pathlib

ROOT = pathlib.Path(__file__).resolve().parents[2]
TEMPLATE = pathlib.Path(__file__).with_name("template.html")


def main() -> None:
    data = json.loads((ROOT / "board" / "board.json").read_text())
    blob = json.dumps(data, ensure_ascii=False).replace("</", "<\\/")
    html = TEMPLATE.read_text().replace("/*BOARD_DATA*/null", blob)
    out = ROOT / "board" / "index.html"
    out.write_text(html)
    print(f"wrote {out.relative_to(ROOT)} ({len(data['items'])} items)")


if __name__ == "__main__":
    main()
