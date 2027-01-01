"""Plays the game like several people: simulated gamepads and keys, sent through the
MCP server (docs/mcp.md, `send_input`), and looks where the heroes are.

    python3 play.py <genie app> <project folder> <join> [renderer]

join lets four devices join and walk. Exits with 0 when everything went as expected, 1 when
not, and 77 when this computer cannot open the renderer. ctest runs it (tests/CMakeLists.txt).
"""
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

SKIP = 77
WEB = urllib.request.build_opener(urllib.request.ProxyHandler({}))


class Failure(Exception):
    pass


def check(condition, text):
    if not condition:
        raise Failure(text)
    print('ok: ' + text)


def pad(number, control, **more):
    return dict(type='gamepad', gamepad=number, control=control, **more)


def key(name, **more):
    return dict(type='key', key=name, **more)


class Game:
    def __init__(self, app, project, renderer):
        with socket.socket() as s:
            s.bind(('127.0.0.1', 0))
            self.port = s.getsockname()[1]
        self.folder = tempfile.mkdtemp(prefix='arcade_')     # the saves go here
        self.log = open(os.path.join(self.folder, 'log'), 'w+', errors='replace')
        env = dict(os.environ, SDL_AUDIODRIVER='dummy', HOME=self.folder, XDG_DATA_HOME=self.folder)
        env.setdefault('SDL_VIDEODRIVER', 'offscreen')
        self.process = subprocess.Popen([app, '--project=' + project, '--mode=game', '--rebake=false',
                                         '--renderer=' + renderer, '--mcp_port=%d' % self.port],
                                        cwd=self.folder, env=env, stdout=self.log, stderr=subprocess.STDOUT)
        self.until(lambda: self.find('Choose'), 'the hero selection', 60)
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


def main():
    app, project, what = sys.argv[1:4]
    game = Game(app, project, sys.argv[4] if len(sys.argv) > 4 else 'sdl3_gl')
    try:
        {'join': join}[what](game)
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
