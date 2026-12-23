# ADR-0005: Windows are described in an HTML subset, logic is written in C

- Status: accepted
- Date: 2026-12-15

## Decision
Forms are described in a small, strict HTML-like markup with Win2000 controls as
elements (`<window>`, `<button>`, `<edit>`, `<listview>`, ...), absolute
positioning (dialog units) plus simple `<hbox>/<vbox>` layout, and event
attributes naming C handler functions (`onclick="OnOk"`). The IDE's form
designer reads and writes this markup. No CSS cascade, no scripting, no full
HTML engine.

## Consequences
- Small, fast, predictable parser and layout; designer round-trips losslessly.
- Not a web browser; rich text/web content would be a separate component later.
