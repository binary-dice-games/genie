#!/usr/bin/env python3
"""Runs scenes headless, one after another, and prints their performance.

Usage: measure.py --binary build/app/genie --project /tmp/stress
           [--renderer sdl3_gl] [--secs 3] [--out DIR] SCENE...
       measure.py ... --grow SCENE...   memory maps and RSS over time instead

Reads get_performance_stats through the MCP server (docs/mcp.md): medians over
up to 120 frames. Needs a build with the MCP server. The game runs without a
display: SDL's offscreen video and dummy audio drivers.
"""
import argparse, json, os, subprocess, time, urllib.request

ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
ap.add_argument('scenes', nargs='+')
ap.add_argument('--binary', required=True)
ap.add_argument('--project', required=True)
ap.add_argument('--renderer', default='sdl3_gl')
ap.add_argument('--secs', type=float, default=3.0)
ap.add_argument('--port', type=int, default=8790)
ap.add_argument('--out', help='directory for the full statistics, one JSON per scene')
ap.add_argument('--grow', action='store_true')
a = ap.parse_args()

COUNTERS = ('objects_total', 'objects_visible', 'draw_calls', 'breaks_texture', 'breaks_shader', 'breaks_params',
            'triangles', 'text_glyphs', 'particles_live', 'lights_total', 'overdraw')


def start(scene, *extra):
    # Headless unless the caller names a video driver (Windows needs 'windows').
    env = dict({'SDL_VIDEODRIVER': 'offscreen', 'SDL_AUDIODRIVER': 'dummy'}, **os.environ)
    return subprocess.Popen(
        [a.binary, '--mode=game', '--project=' + os.path.abspath(a.project), '--scene=scenes/%s.scene' % scene,
         '--renderer=' + a.renderer, '--mute=true', '--rebake=false', *extra],
        env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def stop(p):
    if p.poll() is None:
        p.terminate()
        try:
            p.wait(10)
        except subprocess.TimeoutExpired:
            p.kill()


def rpc(method, params):
    body = json.dumps({'jsonrpc': '2.0', 'id': 1, 'method': method, 'params': params}).encode()
    req = urllib.request.Request('http://127.0.0.1:%d/mcp' % a.port, body, {
        'Content-Type': 'application/json', 'Accept': 'application/json, text/event-stream'})
    opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
    return json.loads(opener.open(req, timeout=30).read())


def stats():
    r = rpc('tools/call', {'name': 'get_performance_stats', 'arguments': {'window': 120}})
    return json.loads(r['result']['content'][0]['text'])


def measure(scene):
    # --max_fps=0 means 1 fps today (BUG-4).
    p = start(scene, '--mcp_port=%d' % a.port, '--max_fps=1000', '--vsync=false')
    try:
        deadline = time.time() + 60
        while True:
            try:
                rpc('initialize', {'protocolVersion': '2025-03-26', 'capabilities': {},
                                   'clientInfo': {'name': 'measure', 'version': '1'}})
                break
            except OSError:
                if p.poll() is not None or time.time() > deadline:
                    print('%s: no answer, exit code %s' % (scene, p.poll()))
                    return
                time.sleep(0.2)
        time.sleep(1.5)
        stats()  # collection starts with the first call
        time.sleep(a.secs)
        try:
            d = stats()
        except OSError:
            print('%s: stopped answering, exit code %s' % (scene, p.poll()))
            return
    finally:
        stop(p)
    if a.out:
        os.makedirs(a.out, exist_ok=True)
        with open(os.path.join(a.out, '%s.%s.json' % (scene, a.renderer)), 'w') as f:
            json.dump(d, f, indent=1)
    frame = d['frame']
    print('%s: work %.2f ms, present %.2f ms, %d frames' % (
        scene, frame['work']['p50'], frame['present']['p50'], frame['frames']))
    systems = sorted(((v['p50'], k) for k, v in d['systems'].items()), reverse=True)
    print('   ', '  '.join('%s %.2f' % (k, v) for v, k in systems if v >= 0.05))
    print('   ', '  '.join('%s %.6g' % (k, d['counters'][k]['last']) for k in COUNTERS if k in d['counters']))


def grow(scene):
    p = start(scene, '--max_fps=60')
    begin = time.time()
    try:
        while time.time() - begin < max(a.secs, 12):
            time.sleep(1)
            if p.poll() is not None:
                print('%s: exit code %d after %.1f s' % (scene, p.returncode, time.time() - begin))
                return
            with open('/proc/%d/maps' % p.pid) as f:
                maps = sum(1 for _ in f)
            with open('/proc/%d/status' % p.pid) as f:
                rss = next(int(l.split()[1]) // 1024 for l in f if l.startswith('VmRSS'))
            print('%s: %4.1f s  %6d maps  %5d MB' % (scene, time.time() - begin, maps, rss))
    finally:
        stop(p)


for name in a.scenes:
    (grow if a.grow else measure)(name)
