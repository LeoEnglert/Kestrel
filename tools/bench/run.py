#!/usr/bin/env python3
"""make bench (KST-60): runs Kestrel's micro benchmarks (the scheduler's, a
verified native program's) and their Linux counterparts, prints a table and
appends one row per result to bench/results.csv (date, commit, name, value,
unit), so every commit's numbers can be compared (KST-66).

Usage: run.py KESTREL KBENCH.kxe LINUX_BENCH SCHED_TEST [HOG.kxe]

With HOG.kxe (an endless loop), also the desktop's latency (KST-64): key
presses into Notes until the screen shows them, idle and with two hostile
loops running (the script command "latency", runtime/wm/script.c)."""
import csv, datetime, os, re, subprocess, sys

kestrel, kbench, linux, sched = sys.argv[1:5]
hog = sys.argv[5] if len(sys.argv) > 5 else None
LINE = re.compile(r'BENCH\s+(.+?):?\s+([0-9.]+)\s*(ns|us|ms)\S*')
results = []


def collect(cmd, env=None, prefix=''):
    out = subprocess.run(cmd, capture_output=True, text=True, env=env, timeout=900)
    for line in (out.stdout + out.stderr).splitlines():
        m = LINE.search(line)
        if m:
            name = prefix + re.sub(r'[^a-z0-9]+', '_', m.group(1).lower()).strip('_')
            results.append((name, float(m.group(2)), m.group(3)))


collect([sched], prefix='sched_')
collect([linux])
root = os.path.join(os.path.dirname(os.path.abspath(kestrel)), 'bench-root')
os.makedirs(root, exist_ok=True)
collect([kestrel, '--console', '--run', kbench], env={**os.environ, 'KESTREL_ROOT': root})

LAT = re.compile(r'^latency: \d+ keys: input to pixel median ([0-9.]+) ms, 95% ([0-9.]+) ms, max ([0-9.]+) ms; whole-screen frame median ([0-9.]+) ms')
if hog:
    home = os.path.join(root, 'users', 'user')
    os.makedirs(home, exist_ok=True)
    with open(hog, 'rb') as src, open(os.path.join(home, 'hog.kxe'), 'wb') as dst:
        dst.write(src.read())
    script = os.path.join(root, 'latency.txt')
    with open(script, 'w') as f:
        f.write('run notes\nwait 2000\nlatency 100 a\n'
                'run /users/user/hog.kxe\nrun /users/user/hog.kxe\nwait 1000\nlatency 100 a\n')
    out = subprocess.run([kestrel, '--headless', '--script', script], capture_output=True, text=True,
                         env={**os.environ, 'KESTREL_ROOT': root}, timeout=300).stdout
    for tag, m in zip(('idle', '2_hostile_loops'), filter(None, map(LAT.match, out.splitlines()))):
        results += [(f'desktop_input_to_pixel_median_{tag}', float(m.group(1)), 'ms'),
                    (f'desktop_input_to_pixel_95_{tag}', float(m.group(2)), 'ms'),
                    (f'desktop_input_to_pixel_max_{tag}', float(m.group(3)), 'ms'),
                    (f'desktop_frame_whole_screen_{tag}', float(m.group(4)), 'ms')]

commit = subprocess.run(['git', 'rev-parse', '--short', 'HEAD'], capture_output=True, text=True).stdout.strip()
dirty = subprocess.run(['git', 'status', '--porcelain', '--untracked-files=no'], capture_output=True, text=True).stdout.strip()
if dirty:
    commit += '+'
date = datetime.datetime.now().strftime('%Y-%m-%d %H:%M')
path = 'bench/results.csv'
new = not os.path.exists(path)
with open(path, 'a', newline='') as f:
    w = csv.writer(f)
    if new:
        w.writerow(['date', 'commit', 'name', 'value', 'unit'])
    for name, v, unit in results:
        w.writerow([date, commit, name, v, unit])

width = max(len(n) for n, _, _ in results) if results else 10
for name, v, unit in results:
    print(f'{name:<{width}}  {v:>12.3f} {unit}')
pairs = {'loop_iteration': 'fuel checks in a loop', 'yield_alone': 'yield (nothing else to run)'}
by = {n: v for n, v, _ in results}
for k, what in pairs.items():
    a, b = by.get('kestrel_' + k), by.get('linux_' + k)
    if a and b:
        print(f'{what}: Kestrel {a / b:.2f}x Linux')
if 'kestrel_runtime_call' in by and 'linux_syscall' in by:
    print(f'runtime call vs system call: Kestrel {by["kestrel_runtime_call"] / by["linux_syscall"]:.2f}x Linux')
sw = by.get('sched_k_yield_task_scheduler_task_2_switches')
if sw and 'linux_thread_switch' in by:
    print(f'task switch vs thread switch: Kestrel {sw / 2 / by["linux_thread_switch"]:.3f}x Linux')
print(f'{len(results)} results appended to {path} ({commit})')
