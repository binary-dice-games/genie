"""Plays the game like several people: simulated gamepads and keys, sent through the
MCP server (docs/mcp.md, `send_input`), and looks where the heroes are.

    python3 play.py <genie app> <project folder> <join|dark> [renderer]

join lets four devices join and walk; dark looks at a room before, while and after a hero is in
it, lights a cold torch, climbs the platform and drops off. Exits with 0 when everything went as
expected, 1 when not, and 77 when this computer cannot open the renderer. ctest runs it
(tests/CMakeLists.txt). ARCADE_SCREENSHOTS names a folder to keep the pictures in.
"""
import base64
import json
import math
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time
import urllib.request
import zlib

SKIP = 77
WEB = urllib.request.build_opener(urllib.request.ProxyHandler({}))


class Failure(Exception):
    pass


def check(condition, text):
    if not condition:
        raise Failure(text)
    print('ok: ' + text)


def pixels(png):
    """The rows of an 8-bit PNG without interlacing, and its bytes for each pixel."""
    at, data = 8, b''
    while at < len(png):
        size, kind = int.from_bytes(png[at:at + 4], 'big'), png[at + 4:at + 8]
        if kind == b'IHDR':
            width, height = (int.from_bytes(png[at + i:at + i + 4], 'big') for i in (8, 12))
            step = {2: 3, 6: 4}[png[at + 17]]
        elif kind == b'IDAT':
            data += png[at + 8:at + 8 + size]
        at += size + 12
    data, rows, above = zlib.decompress(data), [], bytes(width * step)
    for y in range(height):
        start = y * (width * step + 1)
        how, row = data[start], bytearray(data[start + 1:start + 1 + width * step])
        for i in range(len(row) if how else 0):
            a, b = row[i - step] if i >= step else 0, above[i]
            c = above[i - step] if i >= step else 0
            nearest = min((abs(b - c), 0, a), (abs(a - c), 1, b), (abs(a + b - 2 * c), 2, c))[2]
            row[i] = (row[i] + (0, a, b, (a + b) // 2, nearest)[how]) & 255
        rows.append(row)
        above = row
    return rows, step


def pad(number, control, **more):
    return dict(type='gamepad', gamepad=number, control=control, **more)


def key(name, **more):
    return dict(type='key', key=name, **more)


class Game:
    def __init__(self, app, project, renderer, scene):
        with socket.socket() as s:
            s.bind(('127.0.0.1', 0))
            self.port = s.getsockname()[1]
        self.folder = tempfile.mkdtemp(prefix='arcade_')     # the saves go here
        self.log = open(os.path.join(self.folder, 'log'), 'w+', errors='replace')
        env = dict(os.environ, SDL_AUDIODRIVER='dummy', HOME=self.folder, XDG_DATA_HOME=self.folder)
        env.setdefault('SDL_VIDEODRIVER', 'offscreen')
        self.process = subprocess.Popen([app, '--project=' + project, '--mode=game', '--rebake=false',
                                         '--scene=scenes/%s.scene' % scene, '--width=640', '--height=360',
                                         '--renderer=' + renderer, '--mcp_port=%d' % self.port],
                                        cwd=self.folder, env=env, stdout=self.log, stderr=subprocess.STDOUT)
        self.until(lambda: self.find('Choose') or self.find('Start'), 'the scene', 60)
        time.sleep(0.5)

    def close(self):
        self.process.kill()
        self.process.wait()
        self.log.close()
        shutil.rmtree(self.folder, ignore_errors=True)

    def output(self):
        self.log.flush()
        with open(self.log.name, errors='replace') as f:
            return f.read()

    def call(self, tool, **arguments):
        body = json.dumps({'jsonrpc': '2.0', 'id': 1, 'method': 'tools/call',
                           'params': {'name': tool, 'arguments': arguments}}).encode()
        request = urllib.request.Request('http://127.0.0.1:%d/mcp' % self.port, body,
                                         {'Content-Type': 'application/json'})
        with WEB.open(request, timeout=30) as answer:
            result = json.load(answer)['result']
        text = next(part['text'] for part in result['content'] if part['type'] == 'text')
        if result.get('isError'):
            raise Failure(tool + ': ' + text)
        return json.loads(text)

    def find(self, name):
        """The id of an object, or None."""
        try:
            found = self.call('find_objects', name=name, limit=100).get('objects', [])
        except (OSError, Failure):
            return None
        return next((o['id'] for o in found if o['name'] == name), None)

    def place(self, player):
        """(x, y) of a player's hero in cells."""
        hero = self.call('get_object', object=self.find('Hero%d' % player))
        x, y = hero['components']['PoseComponent']['position'][:2]
        return x / 16, y / 16

    def velocity(self, player):
        hero = self.call('get_object', object=self.find('Hero%d' % player))
        return hero['components']['RigidbodyComponent']['velocity'][:2]

    def until(self, condition, what, seconds=10):
        end = time.time() + seconds
        while time.time() < end:
            if self.process.poll() is not None:
                if 'renderer' in self.output().lower():
                    print(self.output()[-2000:])
                    sys.exit(SKIP)
                raise Failure('the game ended while waiting for ' + what)
            if condition():
                return
            time.sleep(0.05)
        raise Failure('waited in vain for ' + what)

    def walk(self, player, *stops):
        """Walks the hero of a gamepad from cell to cell, slower where it is nearly there."""
        for x, y in stops:
            last, moved = None, time.time()
            while True:
                here = self.place(player)
                dx, dy = x - here[0], y - here[1]
                if math.hypot(dx, dy) < 0.4:
                    break
                if last is None or math.hypot(here[0] - last[0], here[1] - last[1]) > 0.05:
                    last, moved = here, time.time()
                if time.time() > moved + 5:
                    raise Failure('no way to cell %s, %s: stuck at %.1f, %.1f' % (x, y, here[0], here[1]))
                push = min(1, 0.35 + math.hypot(dx, dy) / 3) / math.hypot(dx, dy)
                self.send(pad(player, 'left_stick_x', value=dx * push, hold=True),
                          pad(player, 'left_stick_y', value=dy * push, hold=True), keep=True)
            self.send({'type': 'release_all'})

    def look(self, name, x0, y0, x1, y1):
        """(brightness, colorfulness) of an area in cells on the screen, each 0 to 255."""
        body = json.dumps({'jsonrpc': '2.0', 'id': 1, 'method': 'tools/call',
                           'params': {'name': 'get_screenshot', 'arguments': {'target': 'game'}}}).encode()
        request = urllib.request.Request('http://127.0.0.1:%d/mcp' % self.port, body,
                                         {'Content-Type': 'application/json'})
        with WEB.open(request, timeout=30) as answer:
            content = json.load(answer)['result']['content']
        png = base64.b64decode(next(part['data'] for part in content if part['type'] == 'image'))
        if os.environ.get('ARCADE_SCREENSHOTS'):
            with open(os.path.join(os.environ['ARCADE_SCREENSHOTS'], name + '.png'), 'wb') as f:
                f.write(png)
        rows, step = pixels(png)
        camera = self.field('Camera', 'PoseComponent', 'position')
        scale = len(rows) / 240                 # pixels for a unit; the perspective moves a cell or so
        left, right = (int((x * 16 - camera[0]) * scale + len(rows[0]) / step / 2) for x in (x0, x1))
        top, bottom = (int((y * 16 - camera[1]) * scale + len(rows) / 2) for y in (y0, y1))
        seen = [row[x * step:x * step + 3] for row in rows[max(0, top):bottom] for x in range(max(0, left), right)]
        return sum(sum(p) / 3 for p in seen) / len(seen), sum(max(p) - min(p) for p in seen) / len(seen)

    def glow(self, number):
        """How bright a torch burns."""
        for child in self.call('get_object', object=self.find('Torch%d' % number))['children']:
            components = self.call('get_object', object=child['id'])['components']
            if 'LightComponent' in components:
                return components['LightComponent']['intensity']

    def field(self, name, component, field):
        return self.call('get_object', object=self.find(name))['components'][component][field]

    def send(self, *events, keep=False):
        self.call('send_input', target='game', events=list(events), keep_held=keep)


def join(game):
    joining = (pad(1, 'button_south'), key('space'), pad(2, 'button_south'), key('right_ctrl'))
    for number, press in enumerate(joining, 1):
        game.send(press)
        game.until(lambda: game.find('Hero%d' % number), 'hero %d' % number)
    players = [p['device'] for p in game.call('list_input_actions')['players']]
    check(players == ['gamepad1', 'keyboard/left', 'gamepad2', 'keyboard/right'], 'four devices joined')
    game.send(pad(3, 'button_south'))
    check(not game.find('Hero5'), 'a fifth has no place')

    moves = (pad(1, 'left_stick_y', value=-1, hold_ms=400), key('d', hold_ms=400),
             pad(2, 'left_stick_x', value=-1, hold_ms=400), key('down', hold_ms=400))
    ways = ((0, -1), (1, 0), (-1, 0), (0, 1))
    for mover, (press, way) in enumerate(zip(moves, ways), 1):
        before = [game.place(n) for n in range(1, 5)]
        game.send(press)
        time.sleep(0.2)
        gone = [(a[0] - b[0], a[1] - b[1]) for a, b in zip([game.place(n) for n in range(1, 5)], before)]
        check(gone[mover - 1][0] * way[0] + gone[mover - 1][1] * way[1] > 1, 'hero %d walks' % mover)
        check(all(abs(x) + abs(y) < 0.01 for n, (x, y) in enumerate(gone, 1) if n != mover), 'and nobody else')

    # Four pictures, eight ways to go: a diagonal is as fast as a straight line.
    speeds = {}
    for keys in ('d', 'ds', 's', 'as', 'a', 'aw', 'w', 'dw'):
        game.send(*[key(name, action='down') for name in keys], {'type': 'wait', 'ms': 150}, keep=True)
        x, y = game.velocity(2)
        game.send({'type': 'release_all'})
        speeds[keys] = math.hypot(x, y)
        wanted = math.atan2(('s' in keys) - ('w' in keys), ('d' in keys) - ('a' in keys))
        turned = math.remainder(math.atan2(y, x) - wanted, math.tau)
        check(speeds[keys] > 0 and abs(turned) < 0.01, 'hero 2 walks with ' + '+'.join(keys))
    check(max(speeds.values()) - min(speeds.values()) < 0.01 * max(speeds.values()), 'equally fast all eight ways')


def dark(game):
    def joined():
        game.send(pad(1, 'button_south'))
        return game.find('Hero1')
    game.until(joined, 'the hero')
    camera = game.field('Camera', 'PoseComponent', 'position')[0]
    cold = [n for n in range(1, 10) if game.glow(n) == 0]
    check(len(cold) == 1, 'one torch is cold')
    ROOM = 30, 2, 34, 4.5                       # where the rats are
    game.walk(1, (19, 7), (19, 3), (24, 3))
    time.sleep(1)
    bright, _ = game.look('1_never_seen', *ROOM)
    check(bright < 3, 'a room nobody has seen is black (%.1f)' % bright)
    game.walk(1, (24, 7), (30, 7))
    time.sleep(1)
    bright, colorful = game.look('2_in_sight', *ROOM)
    check(bright > 15 and colorful > 8, 'from inside it is lit, in color (%.1f, %.1f)' % (bright, colorful))
    game.walk(1, (24, 7), (24, 3))
    time.sleep(1)
    bright, colorful = game.look('3_remembered', *ROOM)
    check(bright > 3 and colorful < 4, 'left again, it stays as a gray memory (%.1f, %.1f)' % (bright, colorful))

    game.walk(1, (24, 7), (30, 7), (30, 12.5), (33.9, 12.5), (33.9, 15.6), (30.5, 15.6))
    check(game.glow(cold[0]) > 1, 'it burns once a hero comes')
    check(game.field('Camera', 'PoseComponent', 'position')[0] > camera + 32, 'the camera followed')

    game.walk(1, (33.9, 15.6), (33.9, 12.5), (30, 12.5), (30, 7), (5, 7), (5, 15), (10, 17), (18, 17))
    check(game.field('Hero1', 'PoseComponent', 'position')[2] == 16, 'the ramp leads up to the platform')
    game.walk(1, (18, 20.5))
    time.sleep(0.5)
    check(game.field('Hero1', 'PoseComponent', 'position')[2] == 0, 'who walks over the edge lands below')


SCENES = {'join': 'heroes', 'dark': 'dark_room'}


def main():
    app, project, what = sys.argv[1:4]
    game = Game(app, project, sys.argv[4] if len(sys.argv) > 4 else 'sdl3_gl', SCENES[what])
    try:
        {'join': join, 'dark': dark}[what](game)
        wrong = [line for line in game.output().splitlines() if '[genie]' in line and ' error ' in line]
        check(not wrong, 'no errors in the log ' + ' '.join(wrong))
    except Failure as failure:
        print('FAILED: %s' % failure)
        print(game.output()[-3000:])
        return 1
    finally:
        game.close()
    return 0


if __name__ == '__main__':
    sys.exit(main())
