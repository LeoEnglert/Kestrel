#!/usr/bin/env python3
"""Performance dashboard and regression alert (KST-66).

    python3 tools/bench/dashboard.py [--check] [results.csv] [out.html]

Reads the rows make bench appends to bench/results.csv (date, commit, name,
value, unit; every unit there is a time: lower is better) and writes
bench/dashboard.html: one chart per benchmark over all runs, the latest
value against its baseline, the regressions on top. The baseline of a
benchmark is the median of its previous five runs (one noisy run does not
move it).

--check: exit 1 when a Kestrel benchmark of the latest run is more than 5%
slower than its baseline -- make bench fails then, and so does the review.
The linux_* rows are the machine's own reference (Linux on the same
laptop): shown, never an alert -- when they are slower too, the machine
was busy and the run should be repeated."""
import csv
import html
import os
import statistics
import sys

LIMIT = 1.05
WINDOW = 5
MIN_RUNS = 3              # earlier runs before a baseline is trusted
FLOOR = {'ms': 0.1}       # smaller differences are the measurement's resolution (desktop latency)


def load(path):
    runs = []  # [(date, commit, {name: (value, unit)})], in file order
    with open(path, newline='') as f:
        for row in csv.DictReader(f):
            key = (row['date'], row['commit'])
            if not runs or runs[-1][:2] != key:
                runs.append((row['date'], row['commit'], {}))
            runs[-1][2][row['name']] = (float(row['value']), row['unit'])
    return runs


def analyse(runs):
    """per benchmark of the latest run: (name, value, unit, baseline, ratio, history)"""
    if not runs:
        return []
    out = []
    latest = runs[-1][2]
    for name, (v, unit) in sorted(latest.items()):
        hist = [(r[0], r[1], r[2][name][0]) for r in runs if name in r[2]]
        prev = [x[2] for x in hist[:-1]][-WINDOW:]
        base = statistics.median(prev) if prev else None
        out.append((name, v, unit, base, v / base if base else None, hist, len(prev)))
    return out


def is_alert(row):
    name, v, unit, base, ratio, _, n = row
    return (ratio is not None and ratio > LIMIT and not name.startswith('linux_') and n >= MIN_RUNS
            and v - base > FLOOR.get(unit, 0))


def chart(hist, base, w=360, h=90):
    vals = [x[2] for x in hist]
    lo, hi = min(vals + ([base] if base else [])), max(vals + ([base] if base else []))
    if hi == lo:
        hi, lo = hi * 1.05 + 1e-9, lo * 0.95
    pad = 6

    def xy(i, v):
        x = pad + (w - 2 * pad) * (i / max(1, len(vals) - 1))
        y = h - pad - (h - 2 * pad) * (v - lo) / (hi - lo)
        return x, y
    pts = ' '.join(f'{x:.1f},{y:.1f}' for x, y in (xy(i, v) for i, v in enumerate(vals)))
    s = [f'<svg width="{w}" height="{h}" viewBox="0 0 {w} {h}" role="img">']
    if base:
        _, by = xy(0, base)
        _, ly = xy(0, base * LIMIT)
        s.append(f'<line x1="{pad}" x2="{w - pad}" y1="{by:.1f}" y2="{by:.1f}" class="base"/>')
        if pad <= ly <= h - pad:
            s.append(f'<line x1="{pad}" x2="{w - pad}" y1="{ly:.1f}" y2="{ly:.1f}" class="limit"/>')
    s.append(f'<polyline points="{pts}" class="line"/>')
    for i, (d, c, v) in enumerate(hist):
        x, y = xy(i, v)
        s.append(f'<circle cx="{x:.1f}" cy="{y:.1f}" r="2.5" class="dot"><title>{html.escape(d)} {html.escape(c)}: {v:g}</title></circle>')
    s.append('</svg>')
    return ''.join(s)


def page(runs, rows):
    alerts = [r for r in rows if is_alert(r)]
    d, c, _ = runs[-1]
    e = html.escape
    out = ['<!DOCTYPE html><html lang="en"><head><meta charset="utf-8"><title>Kestrel performance</title><style>',
           'body{font:13px Tahoma,Verdana,sans-serif;background:#d4d0c8;margin:0;color:#000}',
           'h1{font-size:14px;margin:0;padding:4px 8px;color:#fff;background:linear-gradient(90deg,#0a246a,#a6caf0)}',
           'main{padding:8px}.grid{display:flex;flex-wrap:wrap;gap:8px}',
           '.card{background:#fff;border:2px solid;border-color:#808080 #fff #fff #808080;padding:6px;width:372px}',
           '.card h2{font-size:12px;margin:0 0 2px;word-break:break-all}.num{font-variant-numeric:tabular-nums}',
           '.bad{color:#c00;font-weight:bold}.good{color:#060}.ref{color:#555}',
           '.line{fill:none;stroke:#0a246a;stroke-width:1.5}.dot{fill:#0a246a}',
           '.base{stroke:#808080;stroke-dasharray:3 3}.limit{stroke:#c00;stroke-dasharray:2 4}',
           '.alert{background:#ffffe1;border:1px solid #000;padding:6px;margin-bottom:8px}</style></head><body>',
           f'<h1>Kestrel performance &mdash; {len(runs)} runs, latest {e(d)} ({e(c)})</h1><main>']
    if alerts:
        out.append(f'<div class="alert"><b>{len(alerts)} regression{"s" if len(alerts) > 1 else ""}</b> '
                   f'(more than {round((LIMIT - 1) * 100)}% slower than the median of the previous {WINDOW} runs; at least {MIN_RUNS} runs, desktop latency differences under 0.1 ms ignored):<ul>')
        for n, v, u, b, r, _, _ in alerts:
            out.append(f'<li>{e(n)}: {v:g} {e(u)} against {b:g} ({(r - 1) * 100:+.1f}%)</li>')
        out.append('</ul></div>')
    else:
        out.append(f'<p>No regression: every Kestrel benchmark is within {round((LIMIT - 1) * 100)}% of its baseline.</p>')
    out.append('<p class="ref">Lower is better. Dashed grey: baseline (median of the previous runs); '
               'dotted red: the alert limit. linux_* rows: Linux on the same machine, for reference.</p><div class="grid">')
    order = sorted(rows, key=lambda r: (not is_alert(r), r[0].startswith('linux_'), r[0]))
    for row in order:
        n, v, u, b, r, hist, _ = row
        if r is None:
            delta = '<span class="ref">first run</span>'
        else:
            cls = 'bad' if is_alert(row) else 'ref' if n.startswith('linux_') else 'good' if r <= 1 else ''
            delta = f'<span class="{cls}">{(r - 1) * 100:+.1f}%</span> against {b:g}'
        out.append(f'<div class="card"><h2>{e(n)}</h2><div class="num">{v:g} {e(u)} &nbsp; {delta}</div>{chart(hist, b)}</div>')
    out.append('</div></main></body></html>\n')
    return ''.join(out)


def main(argv):
    check = '--check' in argv
    args = [a for a in argv if a != '--check']
    src = args[0] if args else 'bench/results.csv'
    dst = args[1] if len(args) > 1 else os.path.join(os.path.dirname(src) or '.', 'dashboard.html')
    runs = load(src)
    if not runs:
        print('dashboard: no results yet (make bench)')
        return 0
    rows = analyse(runs)
    with open(dst + '.part', 'w') as f:
        f.write(page(runs, rows))
    os.replace(dst + '.part', dst)
    alerts = [r for r in rows if is_alert(r)]
    print(f'dashboard: {dst} ({len(runs)} runs)')
    for n, v, u, b, r, _, _ in alerts:
        print(f'REGRESSION {n}: {v:g} {u} against {b:g} ({(r - 1) * 100:+.1f}%)')
    machine = [r for r in rows if r[0].startswith('linux_') and r[4] and r[4] > LIMIT]
    if alerts and machine:
        print('  (the Linux reference was slower too: the machine was busy -- run make bench again)')
    return 1 if check and alerts else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
