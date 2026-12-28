#!/usr/bin/env python3
"""CPU time and voluntary wake-ups per second of every thread of an idle genie
at 60 fps, in game and in editor mode. '*' marks the main thread. Linux only.

Usage: idle_threads.py GENIE PROJECT      PROJECT: a baked copy of projects/demo
"""
import os, re, subprocess, sys, time

binary, project = sys.argv[1:3]
env = dict(os.environ, SDL_VIDEODRIVER='offscreen', SDL_AUDIODRIVER='dummy', GALLIUM_NOOP='true')
SECS = 5


def snapshot(pid):
    threads = {}
    for tid in os.listdir('/proc/%d/task' % pid):
        base = '/proc/%d/task/%s/' % (pid, tid)
        run_ns = int(open(base + 'schedstat').read().split()[0])
        switches = int(re.search(r'\nvoluntary_ctxt_switches:\s+(\d+)', open(base + 'status').read())[1])
        threads[tid] = (run_ns, switches, open(base + 'comm').read().strip())
    return threads


for mode in ('game', 'editor'):
    p = subprocess.Popen(
        [binary, '--mode=' + mode, '--project=' + project, '--scene=scenes/hub.scene', '--renderer=sdl3_gl',
         '--mute=true', '--rebake=false', '--max_fps=60', '--vsync=false'],
        env=env, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True)
    try:
        for line in p.stdout:
            if 'project ready' in line:
                break
        time.sleep(3)
        a = snapshot(p.pid)
        time.sleep(SECS)
        b = snapshot(p.pid)
        print('%s, %d threads' % (mode, len(b)))
        rows = [(b[t][0] - a[t][0], b[t][1] - a[t][1], b[t][2], t) for t in b if t in a]
        for ns, switches, name, tid in sorted(rows, reverse=True):
            if switches > SECS or ns > 1e6:
                print('  %-17s %7.2f ms CPU/s %6.0f wake-ups/s' % (
                    name + ('*' if tid == str(p.pid) else ''), ns / 1e6 / SECS, switches / SECS))
    finally:
        p.terminate()
        p.wait(10)
