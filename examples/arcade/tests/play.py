"""Plays the game like several people: simulated gamepads and keys, sent through the
MCP server (docs/mcp.md, `send_input`), and looks where the heroes are.

    python3 play.py <genie app> <project folder> <game, see below> [renderer]

join    lets four devices join and walk;
dark    looks at a room before, while and after a hero is in it, lights a cold torch, climbs the platform, drops off;
stairs  walks down the stairs;
fight   throws in eight directions, destroys a hut and its goblins;
hunt    hides on a platform behind a wall, is found, and falls;
party   opens a door, and stays in one picture with the others;
below   three take the stairs, one of them fallen;
strains looks at monsters of all sizes and colors;
horde   stands among 80 monsters;
torch   collects points and time until the torch dies;
traps   finds powers and potions, breaks crates, opens chests and gates, stands on spikes;
touch   does it with fingers on a phone's wide screen: hero, level, pause;
menu    chooses heroes, pauses, leaves, continues and gives up;
level_1 runs to the stairs of a level (also level_2; level_3 enters a name for the scores, too).

Exits with 0 when everything went as expected, 1 when not, and 77 when this computer cannot open the
renderer. ctest runs them (tests/CMakeLists.txt). ARCADE_SCREENSHOTS names a folder to keep the pictures in.
"""
import base64
import heapq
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

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import check_levels                     # noqa: E402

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
    def __init__(self, app, project, renderer, scene, run=None, flags=()):
        with socket.socket() as s:
            s.bind(('127.0.0.1', 0))
            self.port = s.getsockname()[1]
        self.folder = tempfile.mkdtemp(prefix='arcade_')     # the saves go here
        self.log = open(os.path.join(self.folder, 'log'), 'w+', errors='replace')
        env = dict(os.environ, SDL_AUDIODRIVER='dummy', HOME=self.folder, XDG_DATA_HOME=self.folder)
        env.setdefault('SDL_VIDEODRIVER', 'offscreen')
        if run:                                 # one that the menu can continue
            saves = os.path.join(self.folder, 'genie', 'Arcade', 'saves')
            os.makedirs(saves)
            with open(os.path.join(saves, 'storage.json'), 'w') as f:
                json.dump({'run': run}, f)
        self.process = subprocess.Popen([app, '--project=' + project, '--mode=game', '--rebake=false',
                                         '--scene=scenes/%s.scene' % scene, '--width=640', '--height=360',
                                         '--renderer=' + renderer, '--mcp_port=%d' % self.port, *flags],
                                        cwd=self.folder, env=env, stdout=self.log, stderr=subprocess.STDOUT)
        self.until(lambda: self.find('Choose') or self.find('Start') or self.find('TitlePanel'), 'the scene', 60)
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

    def walk(self, player, *stops, throw=False):
        """Walks the hero of a gamepad from cell to cell, slower where it is nearly there, and may stop to
        throw ahead twice a second."""
        thrown = 0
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
                stick = (pad(player, 'left_stick_x', value=dx * push, hold=True),
                         pad(player, 'left_stick_y', value=dy * push, hold=True))
                self.send(*stick, keep=True)
                if throw and time.time() > thrown + 0.5:
                    thrown = time.time()
                    self.send(pad(player, 'button_south', hold=True), {'type': 'wait', 'ms': 60},
                              {'type': 'release_all'}, *stick, keep=True)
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
        right = min(right, len(rows[0]) // step)
        top, bottom = (int((y * 16 - camera[1]) * scale + len(rows) / 2) for y in (y0, y1))
        seen = [row[x * step:x * step + 3] for row in rows[max(0, top):bottom] for x in range(max(0, left), right)]
        if not seen:                            # not in the picture
            return 0, 0
        return sum(sum(p) / 3 for p in seen) / len(seen), sum(max(p) - min(p) for p in seen) / len(seen)

    def all(self, name):
        """Every object of this name, as get_object tells it."""
        found = self.call('find_objects', name=name, limit=100).get('objects', [])
        objects = []
        for o in found:
            try:
                if o['name'] == name:
                    objects.append(self.call('get_object', object=o['id']))
            except Failure:             # gone since
                pass
        return objects

    def living(self, name):
        return [o for o in self.all(name) if 'target' in o['fields'].get('tags', '')]

    def health(self, player):
        for found in self.all('Bar%d' % player):        # the bars of a gate have such names, too
            bar = found['components'].get('UiProgressBarComponent')
            if bar:
                return int(bar['value'])
        raise Failure('player %d has no health bar' % player)

    def heard(self, name):
        """How many objects of this name have played their sound."""
        return len([o for o in self.all(name) if o['components']['AudioSourceComponent']['play_request_id'] > 0])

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
    check(game.glow(cold[0]) > 0.5, 'it burns once a hero comes')
    check(game.field('Camera', 'PoseComponent', 'position')[0] > camera + 32, 'the camera followed')

    game.walk(1, (33.9, 15.6), (33.9, 12.5), (30, 12.5), (30, 7), (5, 7), (5, 15), (10, 17), (18, 17))
    check(game.field('Hero1', 'PoseComponent', 'position')[2] == 16, 'the ramp leads up to the platform')
    game.walk(1, (18, 20.5))
    time.sleep(0.5)
    check(game.field('Hero1', 'PoseComponent', 'position')[2] == 0, 'who walks over the edge lands below')


def stairs(game):
    def joined():
        game.send(pad(1, 'button_south'))
        return game.find('Hero1')
    game.until(joined, 'the hero')
    game.walk(1, (30, 7), (30, 12.5), (33.9, 12.5), (33.9, 15.6), (36.5, 19))
    time.sleep(0.5)
    game.look('stairs_1_before', 37, 17, 42, 21)
    check(game.field('Hero1', 'PoseComponent', 'position')[2] == 0, 'he stands before the stairs')
    push(game, 1, 1, 0, 400)                    # not to a place: down there is no way back
    check(game.field('Hero1', 'PoseComponent', 'position')[2] < -4, 'and walks down, below the floor')
    game.look('stairs_2_on_them', 37, 17, 42, 21)


def goblins_fall(game):
    """Walks at the nearest goblin and throws, until none is left."""
    end = time.time() + 25
    while game.living('goblin') and time.time() < end:
        here = game.place(1)
        there = [o['components']['PoseComponent']['position'] for o in game.living('goblin')]
        ways = [(p[0] / 16 - here[0], p[1] / 16 - here[1]) for p in there]
        if ways:
            x, y = min(ways, key=lambda way: math.hypot(*way))
            away = max(math.hypot(x, y), 0.01)
            game.send(pad(1, 'left_stick_x', value=x / away * 0.5, hold=True),
                      pad(1, 'left_stick_y', value=y / away * 0.5, hold=True),
                      pad(1, 'button_south', hold=True), keep=True)
    game.send({'type': 'release_all'})


def fight(game):
    def joined():
        game.send(pad(1, 'button_south'))
        return game.find('Hero1')
    game.until(joined, 'the hero')
    check(not game.all('Shot1'), 'the press that joins does not throw')

    def look(x, y):                             # a touch of the stick: turn, hardly move
        game.send(pad(1, 'left_stick_x', value=x * 0.5, hold=True), pad(1, 'left_stick_y', value=y * 0.5, hold=True),
                  {'type': 'wait', 'ms': 60}, {'type': 'release_all'})

    game.walk(1, (7, 8))
    look(0, -1)
    game.send(pad(1, 'button_south', hold=True), keep=True)
    most = 0
    end = time.time() + 25
    while len(game.living('Hut')) == 2 and time.time() < end:
        most = max(most, len(game.all('Shot1')))
        x = game.place(1)[0]
        if abs(x - 7) > 0.8:                    # a goblin pushed him aside
            game.send({'type': 'release_all'})
            game.walk(1, (7, 8))
            look(0, -1)
            game.send(pad(1, 'button_south', hold=True), keep=True)
    check(len(game.living('Hut')) == 1, 'five swords destroy a hut')
    check(0 < most <= 2, 'never more than two in the air')
    game.look('fight_1_heap', 5, 2, 9, 6)

    goblins_fall(game)
    check(not game.living('goblin'), 'and its goblins can be killed')
    time.sleep(3.5)
    check(not game.living('goblin'), 'no more come out of a heap')

    game.walk(1, (7, 8))
    for x, y in ((1, 0), (1, 1), (0, 1), (-1, 1), (-1, 0), (-1, -1), (0, -1), (1, -1)):
        look(x, y)
        game.until(lambda: not game.all('Shot1'), 'the last sword to land')
        game.send(pad(1, 'button_south', hold=True), {'type': 'wait', 'ms': 30}, keep=True)
        flying = [o['components']['RigidbodyComponent']['velocity'] for o in game.all('Shot1')]
        game.send({'type': 'release_all'})
        flying = [v for v in flying if math.hypot(*v) > 1]
        part = math.hypot(x, y)
        if not flying or math.hypot(flying[0][0] - 240 * x / part, flying[0][1] - 240 * y / part) > 5:
            raise Failure('the sword to %d, %d flies %s' % (x, y, flying))
    check(True, 'swords fly all eight ways, equally fast')


def hunt(game):
    def joined():
        game.send(pad(1, 'button_south'))
        return game.find('Hero1')
    game.until(joined, 'the hero')
    game.walk(1, (14.5, 8), (17, 11), (24, 11))  # out of sight of both huts
    check(game.field('Hero1', 'PoseComponent', 'position')[2] == 16, 'he is up on the platform')
    health, most = game.health(1), 0
    end = time.time() + 60
    while game.health(1) > 0 and time.time() < end:
        most = max(most, len(game.living('goblin')))
        if game.health(1) < health:
            health = -1                         # said once
            check(True, 'goblins find him, around the wall and up the ramp')
            game.look('hunt_1_found', 22, 9, 26, 13)
    check(game.health(1) == 0, 'who does not fight back falls')
    check(most == 8, 'two huts have four goblins each at most (%d)' % most)
    game.look('hunt_2_fallen', 22, 9, 26, 13)
    check(game.field('ResultText', 'TextComponent', 'text') == 'GAME OVER', 'he was the last: the game is over')
    go_on(game, 1)
    game.until(lambda: game.find('TitlePanel'), 'the title')


def joins(game, number, *press):
    def press_again():
        game.send(*press)
        return game.find('Hero%d' % number)
    game.until(press_again, 'hero %d' % number)
    game.send({'type': 'release_all'})


def shown(game, name):
    return game.call('get_object', object=game.find(name))['visible']


def go_on(game, player):
    """Leaves the result of a level with Throw, which counts a second after it came."""
    time.sleep(1.3)
    game.send(pad(player, 'button_south', hold=True), {'type': 'wait', 'ms': 150}, {'type': 'release_all'})


def keys(game):
    return int(game.field('Keys', 'TextComponent', 'text'))


def push(game, player, x, y, ms=700):
    """Walks against something that may not give way."""
    game.send(pad(player, 'left_stick_x', value=x, hold=True), pad(player, 'left_stick_y', value=y, hold=True),
              {'type': 'wait', 'ms': ms}, {'type': 'release_all'})
    return game.place(player)


def first_door(game):
    game.walk(1, (7.5, 10), (7.5, 18.5))
    game.until(lambda: keys(game) == 1, 'the key')
    game.walk(1, (7.5, 10), (11.5, 6))
    check(game.heard('Door') == 0, 'a closed door is silent')
    check(push(game, 1, 1, 0)[0] > 12.5 and keys(game) == 0, 'with a key a door opens, and uses the key up')
    check(game.heard('Door') == 1, 'and is heard')


def party(game):
    HALL = 16, 2, 22, 7                         # behind the first door
    joins(game, 1, pad(1, 'button_south'))
    game.walk(1, (11.5, 6))
    check(push(game, 1, 1, 0)[0] < 13, 'without a key the door stays closed')
    bright, _ = game.look('party_1_closed', *HALL)
    check(bright < 3, 'and nothing is seen of the hall behind it (%.1f)' % bright)
    first_door(game)
    time.sleep(0.7)
    bright, _ = game.look('party_2_open', *HALL)
    check(bright > 8, 'the hall is seen at once (%.1f)' % bright)

    joins(game, 2, pad(2, 'button_south'))
    game.walk(2, (11, 6), (7, 12), (1.6, 12))
    game.walk(1, (16, 6), (24, 6.5))
    far = push(game, 1, 1, 0, 1500)[0] - game.place(2)[0]
    time.sleep(0.5)
    game.look('party_3_far', *HALL)
    check(22 < far < 24.5, 'they are never farther apart than the picture is wide (%.1f cells)' % far)
    game.walk(2, (7, 12), (11, 6), (16, 6))     # now the first can go on
    check(push(game, 1, 1, 0)[0] > 25, 'the one behind catches up, and the first can go on')

    joins(game, 3, pad(3, 'button_south'))
    near = min(math.dist(game.place(3), game.place(n)) for n in (1, 2))
    check(0.5 < near < 2, 'who joins late appears beside another hero (%.1f cells)' % near)


def below(game):
    joins(game, 1, pad(1, 'button_south'))
    joins(game, 2, pad(2, 'button_south'))
    game.walk(2, (8, 10))                       # never more than a picture away from the first
    first_door(game)
    game.walk(1, (16, 6), (21.5, 6.8))
    game.until(lambda: keys(game) == 1, 'the second key')
    game.walk(2, (11.5, 6), (16, 6), (21.5, 6))
    game.walk(1, (25.4, 8.5))
    push(game, 1, 1, 0)                         # the door to the hut
    check(keys(game) == 0, 'the same keys open narrow doors')
    game.walk(2, (25.2, 7), (25.4, 8.5), (29, 8.5))       # he stays there
    game.walk(1, (29, 8.5), (37.5, 10.7))
    game.until(lambda: keys(game) == 1, 'the third key')
    game.walk(1, (32.5, 11))
    push(game, 1, 0, 1)
    game.walk(1, (32.5, 15))
    game.until(lambda: game.health(2) == 0, 'the goblins to win', 40)
    time.sleep(1.2)
    fallen = game.call('get_object', object=game.find('Hero2'))
    check('gravestone' in fallen['components']['SpriteComponent']['image'], 'who falls leaves a gravestone')
    game.look('below_1_gravestone', 0, 0, 40, 22)
    color = game.field('Hero1', 'SpriteComponent', 'shader_params')
    check(game.health(1) < 100 and color['flash'] == [0], 'who was hit has his colors again')
    joins(game, 3, pad(3, 'button_south'))      # beside the first

    game.walk(1, (31.5, 18))
    push(game, 1, 1, 0, 500)
    health = game.health(1)
    time.sleep(0.5)
    first = game.call('get_object', object=game.find('Hero1'))
    check(first['fields']['tags'] == 'below' and not first['visible'], 'the first is down the stairs, out of sight')
    check(not shown(game, 'Result'), 'and waits there for the other')
    game.look('below_2_waiting', 0, 0, 40, 22)
    game.walk(3, (31.5, 18))
    push(game, 3, 1, 0, 500)
    check(game.field('ResultText', 'TextComponent', 'text') == 'LEVEL DONE', 'the last one ends the level')
    last = game.health(3)
    game.look('below_3_done', 0, 0, 40, 22)
    go_on(game, 3)
    game.until(lambda: not game.find('Door') and game.find('Hero3'), 'the next level')     # it has no doors
    time.sleep(0.5)
    game.look('below_4_next', 0, 0, 30, 16)
    there = [game.health(n) for n in (1, 2, 3)]
    check(there == [health, 50, last], 'all are there, the fallen one with 50 health %s' % there)


def torch(game):
    def text(name):
        return game.field(name, 'TextComponent', 'text')

    def left():
        minutes, seconds = text('Time').split(':')
        return int(minutes) * 60 + int(seconds)

    def reach():
        """How far the hero's lamp and eyes reach."""
        hero = game.call('get_object', object=game.find('Hero1'))
        lamp = next(c['id'] for c in hero['children'] if c['name'] == 'Lamp')
        lamp = game.call('get_object', object=lamp)['components']['LightComponent']
        return lamp['range'], hero['components']['VisionComponent']['range']

    def kill(name):
        """Throws to the north until it is gone."""
        game.send(pad(1, 'left_stick_y', value=-0.5, hold=True), {'type': 'wait', 'ms': 60}, {'type': 'release_all'})
        end = time.time() + 15
        while game.living(name) and time.time() < end:
            game.send(pad(1, 'button_south', hold=True), {'type': 'wait', 'ms': 200}, keep=True)
        game.send({'type': 'release_all'})
        check(not game.living(name), 'the %s falls' % name)

    joins(game, 1, pad(1, 'button_south'))
    check(text('Points1') == '0', 'a hero begins without points')
    game.walk(1, (5, 8))
    kill('Hut')
    time.sleep(0.5)
    check(game.all('treasure') and game.all('spare-torch'), 'a hut leaves a treasure and a torch')
    game.look('torch_1_drops', 0, 0, 30, 14)
    before, points = left(), int(text('Points1'))
    game.walk(1, (5, 5.5), (4.5, 4.9), (5.5, 4.9))
    game.until(lambda: not game.all('spare-torch') and not game.all('treasure'), 'both to be taken')
    check(left() > before + 10, 'a torch gives time (%d, then %d seconds)' % (before, left()))
    check(int(text('Points1')) >= points + 100, 'and the treasure points (%s)' % text('Points1'))

    goblins_fall(game)
    check(not game.living('goblin'), 'nobody is left to hunt him')
    game.walk(1, (5, 7), (13.5, 6.5), (20.5, 7.5))
    points = int(text('Points1'))
    kill('Goblin')
    check(int(text('Points1')) == points, 'killing alone gives no points')
    game.until(lambda: game.all('coins'), 'the coins it drops')
    game.walk(1, (20.5, 4.8))
    game.until(lambda: int(text('Points1')) >= points + 20, 'the points for its coins')

    lamp, eyes = reach()
    game.until(lambda: left() <= 8, 'the torch to burn down', 60)
    late = reach()
    game.look('torch_2_late', 0, 0, 30, 14)
    check(late[0] < lamp * 0.8 and late[1] < eyes * 0.8, 'light and view shrink (%d, then %d)' % (lamp, late[0]))
    points = text('Points1')
    game.until(lambda: text('ResultText') == 'THE TORCH IS DEAD', 'the torch to die', 20)
    check(text('Points1') == points, 'the points are still shown')
    game.look('torch_3_dead', 0, 0, 30, 14)

    go_on(game, 1)
    game.until(lambda: game.find('TitlePanel'), 'the title')
    check(not shown(game, 'ScoresPanel') or not text('ScoreNames'), 'a level that is only for trying leaves no score')


def strains(game):
    joins(game, 1, pad(1, 'button_south'))

    def looks(name):
        """Size, color, turned hue, and whether it glows, from the smallest to the largest."""
        found = []
        for o in game.living(name):
            sprite = o['components']['SpriteComponent']
            found.append((o['components']['PoseComponent']['scale'][0], [round(c, 2) for c in sprite['color'][:3]],
                          round(sprite['shader_params']['hue'][0], 2),
                          any(c['name'] == 'Ember' for c in o['children'])))
        return sorted(found)

    goblins = looks('Goblin')
    check([g[0] for g in goblins] == [0.75, 1, 1.25, 1.25, 2], 'five strains of goblins, by size')
    check(len({g[2] for g in goblins}) == 4, 'and by color')
    check([g[3] for g in goblins].count(True) == 1, 'one of them glows')
    check(len({tuple(r[1]) for r in looks('Rat')}) == 5, 'the gray rats are tinted')
    king = game.living('King')[0]
    check(king['components']['PoseComponent']['scale'][0] == 3 and king['children'], 'the King is three times as large')

    before = {o['id']: o['components']['PoseComponent']['position'] for o in game.living('Shaman')}
    time.sleep(2)
    after = {o['id']: o['components']['PoseComponent']['position'] for o in game.living('Shaman')}
    check(before == after, 'who sleeps deeply does not wake by looking at him')


def horde(game):
    joins(game, 1, pad(1, 'button_south'))
    joins(game, 2, pad(2, 'button_south'))
    game.call('get_performance_stats')          # it counts from now on
    start = game.place(1)

    def count():
        return len(game.call('find_objects', component='SightTargetComponent', limit=300)['objects'])
    most, end = 0, time.time() + 60
    while most < 80 and time.time() < end:
        most = max(most, count())
        time.sleep(0.2)
    for _ in range(25):
        most = max(most, count())
        time.sleep(0.2)
    check(most == 80, 'four buildings fill the level up to 80 monsters, and no more (%d)' % most)
    check(math.dist(game.place(1), start) < 0.5, 'who stands is not pushed away by a crowd')
    here = [o['components']['PoseComponent']['position'] for o in game.living('Orc')][0]
    check(math.dist((here[0] / 16, here[1] / 16), start) < 5, 'a giant finds his way from his room')
    game.until(lambda: game.all('Spell'), 'a shaman to shoot', 15)
    away = [o['components']['PoseComponent']['position'] for o in game.living('shaman')]
    away = min(min(math.dist((p[0] / 16, p[1] / 16), game.place(n)) for n in (1, 2)) for p in away)
    check(away > 3, 'shamans shoot from afar (%.1f cells)' % away)
    game.look('horde', 0, 0, 60, 42)
    stats = game.call('get_performance_stats')
    print('    ' + json.dumps(stats)[:int(os.environ.get('ARCADE_STATS', 0))])
    for _ in range(8):
        game.send(pad(1, 'left_stick_x', value=-1, hold=True), pad(2, 'left_stick_x', value=-1, hold=True),
                  {'type': 'wait', 'ms': 700}, keep=True)
    places = [game.place(n) for n in (1, 2)]
    check(places[0][0] < start[0] - 2, 'a hero can push his way out of the crowd (%.1f, %.1f)' % places[0])
    check(all(1 <= x <= 59 and 1 <= y <= 41 for x, y in places), 'and walls still stop him')


def traps(game):
    def things():
        """The icons below the name of player 1."""
        found = []
        for place in range(1, 10):
            icon = game.call('get_object', object=game.find('Icon1%d' % place))
            if icon['visible']:
                found.append(icon['components']['SpriteComponent']['image'].split('#')[1])
        return found

    def face(x, y):
        game.send(pad(1, 'left_stick_x', value=x * 0.5, hold=True), pad(1, 'left_stick_y', value=y * 0.5, hold=True),
                  {'type': 'wait', 'ms': 60}, {'type': 'release_all'})

    def throw():
        game.send(pad(1, 'button_south', hold=True), {'type': 'wait', 'ms': 60}, {'type': 'release_all'})
        time.sleep(0.1)
        game.until(lambda: not game.all('Shot1'), 'the weapon to land')

    def line_up(at, axis=1):
        """Stands on that height, or with axis 0 in that column, within a few pixels: a walk ends up to half a cell
        away from where it should."""
        for _ in range(30):
            off = at - game.place(1)[axis]
            if abs(off) < 0.15:
                return
            step = 0.5 if off > 0 else -0.5
            push(game, 1, step * (1 - axis), step * axis, 40)
        raise Failure('the hero does not find his place')

    def points():
        return int(game.field('Points1', 'TextComponent', 'text'))

    joins(game, 1, pad(1, 'button_south'))
    check(things() == [], 'a hero begins with nothing')
    game.walk(1, (4.5, 6.2))
    time.sleep(0.5)
    check(game.all('potion-red'), 'who is whole leaves the red potion for others')
    game.walk(1, (2.5, 6.2), (2.5, 3.7), (4.5, 3.7), (6.5, 3.7), (8.5, 3.7))
    time.sleep(0.6)
    check(things() == ['potion-blue', 'whetstone', 'shield', 'quiver', 'boots'], 'he carries what he walks over')
    game.look('traps_1_powers', 0, 0, 30, 14)
    game.send(pad(1, 'left_stick_x', value=-1, hold=True), {'type': 'wait', 'ms': 150}, keep=True)
    speed = math.hypot(*game.velocity(1)) / 16
    game.send({'type': 'release_all'})
    check(abs(speed - 5.5) < 0.1, 'the boots make him faster (%.1f)' % speed)

    game.walk(1, (3.5, 7.5))
    face(0, 1)
    throw()
    check(game.all('food') and not [o for o in game.living('Crate') if o['fields']['tags'] and
          o['components']['PoseComponent']['position'][0] < 64], 'a crate breaks at one hit, and holds food')
    check(game.heard('Crate') == 1, 'only this crate is heard')
    throw()
    check(not game.all('food'), 'a second throw destroys the food')
    game.walk(1, (5.5, 7.5))
    face(0, 1)
    throw()
    game.until(lambda: game.all('coins'), 'the coins in the pot')
    game.walk(1, (5.5, 9.6))
    game.until(lambda: points() == 20, 'their points')

    HALL = 20, 11, 26, 13
    before, _ = game.look('traps_2_unknown', *HALL)
    game.walk(1, (5.5, 12.6), (3.5, 12.6))
    line_up(3.5, 0)                             # or he slides along the chest, and misses what falls out
    push(game, 1, 0, -1, 300)
    game.until(lambda: not game.all('map') and
               game.look('traps_3_map', *HALL)[0] > before + 2, 'the map from the chest to show the next room')
    check(game.heard('Chest') == 1, 'a chest opens at a touch, and the map in it shows the whole level')

    game.walk(1, (9.5, 10.5), (11.8, 7))
    check(push(game, 1, 1, 0)[0] < 13, 'a gate stops him')
    game.walk(1, (10.5, 10), (12.3, 11.5))
    time.sleep(0.8)
    game.look('traps_4_gate_open', 0, 0, 30, 14)
    game.walk(1, (10.5, 9), (8.5, 6.3))
    check('star' in things(), 'a star')
    check([sum(game.heard(name + number) for number in '123') for name in ('Lever', 'Gate')] == [1, 1],
          'one lever and one gate are heard')
    health, goblins = game.health(1), len(game.living('goblin')) + len(game.living('Goblin'))
    game.walk(1, (11.5, 7), (15.5, 7), (19.5, 9.5))
    game.until(lambda: len(game.living('Goblin')) < goblins, 'the spikes to kill a goblin who comes', 5)
    game.look('traps_5_star', 0, 0, 36, 14)
    check(game.health(1) == health, 'nothing hurts him while the star shines')
    game.until(lambda: 'star' not in things(), 'the star to go out', 9)
    game.until(lambda: game.health(1) < health, 'the spikes to hurt him', 5)
    check(game.health(1) == health - 6, 'by 10 less his armor, 3, and his shield, 1')

    check(len(game.living('Goblin')) == goblins - 1, 'the others sleep')
    game.walk(1, (20.5, 6))
    game.send(pad(1, 'button_east', hold=True), {'type': 'wait', 'ms': 60}, keep=True)
    game.look('traps_6_potion', 0, 0, 36, 14)
    game.send({'type': 'release_all'})
    time.sleep(0.5)
    check(len(game.living('Goblin')) == goblins - 3 and 'potion-blue' not in things(),
          'the potion kills both he sees, not the one behind the gate')

    game.walk(1, (25.5, 4.5))
    line_up(4.5)
    face(1, 0)
    throw()
    check(len(game.living('Goblin')) == 1, 'a weapon does not get through the bars')
    game.look('traps_7_through_the_bars', 0, 0, 36, 14)
    game.walk(1, (27.2, 6.7))
    time.sleep(0.8)
    game.walk(1, (25.5, 4.5))
    line_up(4.5)
    face(1, 0)
    throw()
    check(not game.living('Goblin'), 'once the lever is pulled it does')
    game.walk(1, (32, 4), (34.3, 6.7))
    time.sleep(0.8)
    game.walk(1, (32, 7), (32, 10), (29.7, 10.5), (29.7, 12.6), (31.5, 12.6))
    line_up(31.5, 0)
    push(game, 1, 0, -1, 300)
    game.until(lambda: 'potion-blue' in things(), 'the potion in the iron chest')
    game.look('traps_8_iron_chest', 0, 0, 36, 14)
    game.walk(1, (29.7, 12.6), (29.7, 10.5), (32, 10), (32, 4), (20, 4), (19.5, 9.5))
    # A goblin may have left food, and who is whole does not take the potion.
    game.until(lambda: game.health(1) < 100, 'the spikes to hurt him again', 5)
    game.walk(1, (19.5, 6.5))
    hurt = game.health(1)
    game.walk(1, (15.5, 7), (11, 7), (4.5, 6.5))
    game.until(lambda: not game.all('potion-red') and game.health(1) > hurt, 'the red potion to heal him')
    check(True, 'the red potion is still there, and heals him')


def begin(game, title, torch='2:00'):
    """The title of a level stands there for two seconds; until then the torch does not burn."""
    check(game.field('Title', 'TextComponent', 'text') == title and shown(game, 'Title'), 'the title of the level')
    joins(game, 1, pad(1, 'button_south'))
    check(game.field('Time', 'TextComponent', 'text') == torch, 'the torch waits for the light')
    game.until(lambda: not shown(game, 'Title'), 'the title to go')


def onto_stairs(game):
    """Walks right onto the stairs of a level, and holds the button to throw as the result comes."""
    game.send(pad(1, 'left_stick_x', value=1, hold=True), {'type': 'wait', 'ms': 600},
              pad(1, 'button_south', hold=True), {'type': 'wait', 'ms': 300}, keep=True)


def done(game, level, text, gains):
    """The result after the stairs of a level: the points of each, and the time the torch gains."""
    def text_of(name):
        return game.field(name, 'TextComponent', 'text')
    game.until(lambda: shown(game, 'Result'), 'the result', 3)
    game.send(pad(1, 'button_south', hold=True), {'type': 'wait', 'ms': 1800}, {'type': 'release_all'})
    check(shown(game, 'Result'), 'who still throws does not skip it')
    check(text_of('ResultText') == text, 'it says ' + text)
    check(text_of('ResultHero1') == '1 KNIGHT' and not text_of('ResultHero2'), 'one line for each who plays')
    here = '+' + text_of('Points1') if gains else None      # after the last level his name is asked for there
    check(text_of('ResultAll1') == text_of('Points1') and here in (None, text_of('ResultHere1')),
          'with his points (%s)' % text_of('ResultAll1'))
    check(text_of('ResultTorch').endswith(gains), 'and what the torch gains (%s)' % text_of('ResultTorch'))
    game.look(level + '_done', 0, 0, 40, 20)
    return text_of('Points1'), game.health(1)


def next_level(game):
    go_on(game, 1)
    game.until(lambda: game.find('Title') and shown(game, 'Title'), 'the next level')


def level_1(game):
    begin(game, '1 - THE CELLAR')
    game.look('level_1_start', 0, 0, 40, 20)
    game.walk(1, (5.5, 20), (6.5, 15), (17.5, 15.5), (20.5, 14), (20.5, 9.7), (22, 7), (22.5, 4), throw=True)
    game.until(lambda: keys(game) == 1, 'the key')
    game.walk(1, (22, 7), (20.5, 9.7), (20.5, 14), (28, 14), throw=True)
    push(game, 1, 1, 0, 900)
    check(keys(game) == 0, 'it opens the door')
    game.walk(1, (33, 14), (33, 24), throw=True)
    onto_stairs(game)
    points, health = done(game, 'level_1', 'LEVEL DONE', ' + 1:00')
    next_level(game)
    check(game.field('Title', 'TextComponent', 'text') == '2 - GOBLIN MARKET', 'the second level follows')
    check(game.field('Points1', 'TextComponent', 'text') == points and game.health(1) == health, 'he keeps what he has')


def level_2(game):
    begin(game, '2 - GOBLIN MARKET')
    Guide(game, 'level_2')      # without the monsters: who only throws ahead does not always live through it
    game.walk(1, (11, 18.5), (15, 18.5), (15, 24), (21.5, 25.5), (21.5, 31), (28.5, 32.5), throw=True)
    game.until(lambda: keys(game) == 1, 'the key')
    game.look('level_2_key', 0, 0, 44, 36)
    game.walk(1, (21.5, 31), (21.5, 28), (24, 25), (30, 24), throw=True)
    push(game, 1, 1, 0, 900)
    check(keys(game) == 0, 'it opens the door')
    game.walk(1, (34, 26), (36.5, 30), throw=True)
    onto_stairs(game)
    done(game, 'level_2', 'LEVEL DONE', ' + 1:15')
    next_level(game)
    check(game.field('Title', 'TextComponent', 'text') == '3 - THE BALCONY', 'the third level follows')


def level_3(game):
    def height():
        return game.call('get_object', object=game.find('Hero1'))['components']['PoseComponent']['position'][2]

    begin(game, '3 - THE BALCONY')
    Guide(game, 'level_3')      # without the monsters, as in level 2
    game.walk(1, (5.5, 33), (5.5, 25), (10, 22.7), (14.5, 22.7), (14.5, 16.5), (14.8, 10.5), throw=True)
    game.look('level_3_ramp', 0, 0, 44, 36)
    game.walk(1, (24.5, 10.6), (31, 12), throw=True)
    check(height() == 16, 'a ramp leads up to the balcony')
    game.walk(1, (31.5, 20.5), (27.6, 20.5), throw=True)
    game.until(lambda: keys(game) == 1, 'the key')
    check(height() == 0, 'he dropped down to it')
    game.look('level_3_pit', 0, 0, 44, 36)
    game.walk(1, (24.6, 18.6), (26.5, 17.5), (31.5, 17.5), throw=True)
    check(height() == 16, 'another ramp leads out')
    game.walk(1, (31.5, 27), (26, 30), (26.5, 33.7), throw=True)
    push(game, 1, 0, 1, 900)
    check(keys(game) == 0 and height() == 0, 'the key opens the door to the stairs')
    game.walk(1, (26, 38), (33, 40), (36.5, 40), throw=True)
    onto_stairs(game)
    done(game, 'level_3', 'LEVEL DONE', ' + 1:30')
    next_level(game)
    check(game.field('Title', 'TextComponent', 'text') == '4 - BARRACKS', 'the fourth level follows')


# A run that has come to the last level, with a knight who has found what most have until there.
RUNS = {'level_9': {'scene': 'scenes/level_9.scene', 'level': 9, 'torch': 300.0, 'heroes': {
    '1': {'kind': 'knight', 'health': 100, 'points': 0, 'before': 0, 'potions': 3,
          'powers': {'whetstone': 3, 'shield': 2, 'boots': 1, 'quiver': 1}}}}}


def go_on_from_menu(game):
    """Continues the run that was saved."""
    def press(control):
        game.send(pad(1, control, hold=True), {'type': 'wait', 'ms': 150}, {'type': 'release_all'},
                  {'type': 'wait', 'ms': 150})
    time.sleep(1.3)
    press('dpad_down')
    press('button_south')
    game.until(lambda: game.find('HeroesPanel') and shown(game, 'HeroesPanel'), 'who goes on')
    time.sleep(0.3)
    press('button_south')
    press('button_south')
    game.until(lambda: game.find('Hero1'), 'the level')


class Guide:
    """Finds the way through a level in its plan, and walks it alone.

    What bars the way is opened in the order asked for. The monsters and buildings are taken away first, or
    each run would be another one; only the King stays."""
    def __init__(self, game, level):
        self.game, self.map, self.opened = game, check_levels.Map(check_levels.Plan(level)), set()
        self.cell = tuple(self.map.plan.cells('@')[0])
        kinds = [name.capitalize() for name in check_levels.BUILDINGS.values()]
        targets = [o for o in game.call('find_objects', tag='target', limit=300)['objects']]
        buildings = [o for o in targets if o['name'] in kinds]
        check(len(buildings) == len(self.map.buildings) / 4, 'all %d buildings of the plan are there' % len(buildings))
        gone = [o['id'] for o in targets if o['name'] in kinds] + \
               [o['id'] for o in game.call('find_objects', tag='monster', limit=300)['objects'] if o['name'] != 'King']
        game.call('delete_objects', objects=gone)

    def cells(self, goal):
        """The shortest way, a little aside from walls and edges, cell by cell."""
        todo, came = [(0, self.cell, None)], {}
        while todo:
            far, cell, before = heapq.heappop(todo)
            if cell in came:
                continue
            came[cell] = before
            if cell == goal:
                break
            for to in self.map.steps(cell, self.opened):
                if self.map.at(to) == '%':
                    continue
                around = [(to[0] + x, to[1] + y) for x in (-1, 0, 1) for y in (-1, 0, 1)]
                floors = [-9 if self.map.at(c) == '%' else self.map.height(c) for c in around]
                narrow = sum(floor is None or floor < floors[4] - 1 for floor in floors)
                heapq.heappush(todo, (far + 1 + 0.3 * narrow + 2 * (self.map.at(to) == '^'), to, cell))
        if goal not in came:
            raise Failure('the plan has no way to %s, %s' % goal)
        cells = [goal]
        while came[cells[-1]]:
            cells.append(came[cells[-1]])
        return cells[::-1]

    def way(self, goal):
        """The places where the way turns."""
        cells = self.cells(goal)
        turns = [b for a, b, c in zip(cells, cells[1:], cells[2:])
                 if (b[0] - a[0], b[1] - a[1]) != (c[0] - b[0], c[1] - b[1])]
        return turns + [goal]

    def go(self, goal):
        for x, y in self.way(goal):
            self.game.walk(1, (x + 0.5, y + 0.5))
        self.cell = goal

    def key(self, goal):
        had = keys(self.game)
        self.go(goal)
        self.game.until(lambda: keys(self.game) == had + 1, 'the key', 3)

    def lever(self, goal, gate):
        self.go(goal)
        time.sleep(0.6)
        self.opened.add(self.map.gates[gate - 1])

    def door(self, cell):
        """The next way may lead through it."""
        self.opened.add(self.map.taken[cell])

    def stairs(self):
        x, y = min(self.map.plan.cells('%'))
        self.go((x - 1, y))
        self.game.walk(1, (x - 0.5, y + 1))
        onto_stairs(self.game)


def level_4(game):
    begin(game, '4 - BARRACKS')
    guide = Guide(game, 'level_4')
    guide.lever((7, 25), 2)
    guide.go((14, 15))
    game.look('level_4_spikes', 0, 0, 52, 40)
    guide.go((28, 14))
    game.look('level_4_yard', 0, 0, 52, 40)
    guide.lever((16, 36), 1)
    guide.key((48, 5))
    guide.door((33, 23))
    guide.stairs()
    done(game, 'level_4', 'LEVEL DONE', ' + 1:30')


def level_5(game):
    begin(game, '5 - THE DARK HALL')
    guide = Guide(game, 'level_5')
    guide.go((18, 32))
    game.look('level_5_dark', 0, 0, 48, 48)
    guide.key((45, 45))
    guide.door((40, 7))
    guide.stairs()
    done(game, 'level_5', 'LEVEL DONE', ' + 1:45')


def level_6(game):
    begin(game, '6 - SHRINE')
    guide = Guide(game, 'level_6')
    guide.go((15, 17))
    game.look('level_6_shrine', 0, 0, 52, 44)
    guide.key((28, 19))
    game.look('level_6_up', 0, 0, 52, 44)
    guide.door((25, 7))
    guide.stairs()
    done(game, 'level_6', 'LEVEL DONE', ' + 1:45')


def level_7(game):
    def height():
        return game.field('Hero1', 'PoseComponent', 'position')[2]
    begin(game, '7 - THE WELL')
    guide = Guide(game, 'level_7')
    guide.go((22, 36))
    game.look('level_7_bottom', 0, 0, 48, 56)
    guide.go((31, 20))
    check(height() == 16, 'the first ramp leads to the lower gallery')
    game.look('level_7_middle', 0, 0, 48, 56)
    guide.go((37, 20))
    check(height() == 32, 'the second to the upper one')
    guide.key((11, 32))
    game.look('level_7_top', 0, 0, 48, 56)
    guide.go((11, 37))
    check(height() == 0, 'he jumps down both floors at once')
    guide.door((10, 42))
    guide.stairs()
    done(game, 'level_7', 'LEVEL DONE', ' + 2:00')


def level_8(game):
    begin(game, '8 - MAZE OF GATES')
    guide = Guide(game, 'level_8')
    guide.lever((44, 38), 2)
    guide.key((4, 3))
    guide.door((31, 27))
    game.look('level_8_maze', 0, 0, 60, 48)
    guide.lever((49, 13), 1)
    guide.key((39, 3))
    guide.door((53, 5))
    guide.stairs()
    done(game, 'level_8', 'LEVEL DONE', ' + 2:00')


def king_falls(game):
    """Throws at the King from afar, and walks around him in a circle when he comes near."""
    middle, end, fleeing = (27.5, 17.5), time.time() + 180, False
    while time.time() < end:
        kings = game.living('King')
        if not kings:
            break
        here = game.place(1)
        there = [v / 16 for v in kings[0]['components']['PoseComponent']['position'][:2]]
        x, y = there[0] - here[0], there[1] - here[1]
        away = max(math.hypot(x, y), 0.01)
        fleeing = away < (5 if fleeing else 3.2)
        if fleeing:                             # along the circle, on the side away from him
            out = here[0] - middle[0], here[1] - middle[1]
            far = max(math.hypot(*out), 0.01)
            side = 1 if -out[1] * x + out[0] * y < 0 else -1
            pull = (5 - far) / 3
            x = (-out[1] * side + out[0] * pull) / far
            y = (out[0] * side + out[1] * pull) / far
            away = max(math.hypot(x, y), 0.01)
        push, throw = 1, False
        if not fleeing:                         # a weapon flies in one of eight directions: he has to stand in line
            turn = round(math.atan2(y, x) / (math.pi / 4)) * math.pi / 4
            line = math.cos(turn), math.sin(turn)
            beside = x * line[1] - y * line[0]
            throw = abs(beside) < 1
            x, y = line if throw else (line[1] * beside, -line[0] * beside)
            push, away = (0.3, 1) if throw else (0.6, abs(beside))
        game.send(pad(1, 'left_stick_x', value=x / away * push, hold=True),
                  pad(1, 'left_stick_y', value=y / away * push, hold=True),
                  *([pad(1, 'button_south', hold=True)] if throw else []),
                  keep=True)
    game.send({'type': 'release_all'})
    check(not game.living('King'), 'the King falls')


def level_9(game):
    begin(game, "9 - THE KING'S FLOOR", '5:00')
    guide = Guide(game, 'level_9')
    guide.lever((6, 14), 1)
    guide.lever((49, 14), 2)
    guide.go((32, 30))                          # the red potion is in this chest, the star in the other one
    guide.go((23, 30))
    guide.go((27, 24))
    time.sleep(0.5)
    game.look('level_9_king', 0, 0, 56, 56)
    print('the King wakes: health %d' % game.health(1))
    began = time.time()
    king_falls(game)
    print('the King is dead after %d s: health %d' % (time.time() - began, game.health(1)))
    guide.cell = tuple(int(v) for v in game.place(1))
    for thing in ('coins', 'key'):
        for lies in [o['components']['PoseComponent']['position'] for o in game.all(thing)]:
            if math.hypot(lies[0] / 16 - guide.cell[0], lies[1] / 16 - guide.cell[1]) < 12:     # not if he has it
                game.walk(1, (lies[0] / 16, lies[1] / 16))
    guide.cell = tuple(int(v) for v in game.place(1))
    game.until(lambda: keys(game) == 1, 'the key the King left', 3)
    check(int(game.field('Points1', 'TextComponent', 'text')) >= 2500, 'and his points')
    guide.door((27, 7))
    guide.stairs()
    the_end(game, 'level_9')


def the_end(game, level):
    points, _ = done(game, level, 'YOU DID IT', '')

    check(game.field('ResultHint', 'TextComponent', 'text') == 'ENTER YOUR NAME', 'he is among the best')
    time.sleep(1.3)
    for y in (1, -1, 0):                        # one letter on, one back, and A as it is
        if y:
            game.send(pad(1, 'left_stick_y', value=y, hold=True), {'type': 'wait', 'ms': 90}, {'type': 'release_all'})
        game.look('name', 0, 0, 40, 20)
        game.send(pad(1, 'button_south', hold=True), {'type': 'wait', 'ms': 250}, {'type': 'release_all'},
                  {'type': 'wait', 'ms': 250})
    game.until(lambda: game.find('ScoresPanel') and shown(game, 'ScoresPanel'), 'the table of the best')
    time.sleep(0.5)
    game.look('scores', 0, 0, 28, 16)
    best = [game.field(name, 'TextComponent', 'text') for name in
            ('ScoreNames', 'ScoreHeroes', 'ScoreLevels', 'ScorePoints')]
    check(best == ['B9A', 'KNIGHT', level[-1], points], 'with his name (%s)' % best)


def menu(game):
    """From the title to a level and back, with gamepads only."""
    def press(player, control):
        game.send(pad(player, control, hold=True), {'type': 'wait', 'ms': 120}, {'type': 'release_all'},
                  {'type': 'wait', 'ms': 150})

    def text(name, within=None):
        if within:
            found = [game.call('get_object', object=c['id']) for c in game.call('find_objects', name=name)['objects']]
            return next(o for o in found if '/%s/' % within in o['path'])['components']['TextComponent']['text']
        return game.field(name, 'TextComponent', 'text')

    def open_panel(name):
        game.until(lambda: game.find(name) and shown(game, name), name)
        time.sleep(0.3)

    open_panel('TitlePanel')
    time.sleep(1)
    game.look('menu_title', 0, 0, 28, 16)
    press(1, 'button_south')                    # New Game has the focus
    open_panel('HeroesPanel')
    press(1, 'button_south')
    press(2, 'button_south')
    press(1, 'dpad_right')
    press(2, 'dpad_left')
    press(1, 'button_south')
    check([text('Name', 'Place1'), text('Name', 'Place2')] == ['MAGE', 'KNIGHT'], 'each chooses a hero')
    check(text('Hint', 'Place1') == 'READY!' and text('Hint', 'Place3') == 'THROW TO\nJOIN', 'the first is ready')
    time.sleep(1.5)
    check(shown(game, 'HeroesPanel'), 'and waits for the second')
    game.look('menu_heroes', 0, 0, 28, 16)
    press(2, 'button_south')
    game.until(lambda: game.find('Hero1') and game.find('Hero2'), 'the first level')
    check(text('Player1') == '1 MAGE' and text('Player2') == '2 KNIGHT', 'the heroes they chose')
    game.until(lambda: not shown(game, 'Title'), 'the title to go')
    time.sleep(0.3)
    game.look('menu_level', 0, 0, 28, 16)

    press(2, 'button_start')
    open_panel('PausePanel')
    left = text('Time')
    time.sleep(1.5)
    game.look('menu_pause', 0, 0, 28, 16)
    check(text('Time') == left, 'the torch does not burn in a pause')
    press(1, 'dpad_down')
    press(1, 'button_south')
    open_panel('SettingsPanel')
    game.look('menu_settings', 0, 0, 28, 16)
    for control in ('dpad_down', 'dpad_down', 'dpad_right'):
        press(1, control)                       # Brightness, a step up
    time.sleep(0.3)
    exposure = game.field('Camera', 'CameraComponent', 'exposure')
    check(1.0 < exposure < 1.3, 'the slider makes the level brighter (%.2f)' % exposure)
    press(1, 'button_east')
    press(1, 'button_east')
    game.until(lambda: not shown(game, 'PausePanel'), 'the game to go on')
    check(text('Time') <= left, 'back twice, and the game goes on')

    game.send({'type': 'gamepad', 'gamepad': 3, 'connected': True}, {'type': 'wait', 'ms': 300},
              {'type': 'gamepad', 'gamepad': 3, 'connected': False}, {'type': 'wait', 'ms': 300})
    check(not shown(game, 'PausePanel'), 'a gamepad nobody plays with may go')
    game.send({'type': 'gamepad', 'gamepad': 2, 'connected': False}, {'type': 'wait', 'ms': 300})
    open_panel('PausePanel')
    left = text('Time')
    time.sleep(1.5)
    check(text('Time') == left, 'a player loses his gamepad, and the game waits')
    press(2, 'button_east')                     # it is back, and has the same hero
    game.until(lambda: not shown(game, 'PausePanel'), 'the game to go on')
    check(game.find('Hero2'), 'and goes on with him')

    press(1, 'button_start')
    open_panel('PausePanel')
    for _ in range(3):
        press(1, 'dpad_down')                   # to the last button
    press(1, 'button_south')
    open_panel('TitlePanel')
    press(1, 'dpad_down')
    press(1, 'button_south')                    # Continue
    open_panel('HeroesPanel')
    check(text('HeroesText') == 'LEVEL 1', 'the run can be continued')
    press(2, 'button_south')                    # with one of the two
    check(text('Name', 'Place1') == 'MAGE', 'with the hero of the first place')
    press(2, 'button_south')
    game.until(lambda: game.find('Hero1'), 'the level again')
    check(not game.find('Hero2'), 'who did not join again is not there')
    game.until(lambda: not shown(game, 'Title'), 'the title to go')

    press(2, 'button_start')
    open_panel('PausePanel')
    press(2, 'dpad_down')
    press(2, 'dpad_down')
    press(2, 'button_south')                    # Give Up
    open_panel('Result')
    check(text('ResultText') == 'GAME OVER' and text('ResultHint') == 'THROW TO GO ON', 'without points no name')
    time.sleep(1.2)
    press(2, 'button_south')
    open_panel('ScoresPanel')
    game.look('menu_scores', 0, 0, 28, 16)
    button = game.call('get_object', object=game.find('Continue'))['components']['UiButtonComponent']
    check(not button['interactable'], 'a lost run cannot be continued')


def finger(number, x, y, event='touch_down'):
    return {'type': event, 'finger': number, 'x': x, 'y': y}


def touch(game):
    """From the title into a level on a phone: no keys, no gamepad. 874 x 360: wider than the 640 the pictures are
    made for. In the menus a click is the tap of a finger."""
    stick, throw, pause = (66, 290), (874 - 60, 300), (874 - 20, 88)

    def lift(number):
        return {'type': 'touch_up', 'finger': number}

    def tap(x, y):
        game.send(finger(0, x, y), {'type': 'wait', 'ms': 120}, lift(0), {'type': 'wait', 'ms': 200})

    def controls():
        return shown(game, 'TouchControls')

    game.until(lambda: shown(game, 'TitlePanel'), 'the title')
    time.sleep(1)
    game.send({'type': 'click', 'x': 437, 'y': 175})        # New Game
    game.until(lambda: shown(game, 'HeroesPanel'), 'the hero selection')
    time.sleep(0.4)
    check(controls(), 'the controls show')
    game.look('touch_heroes', 0, 0, 28, 16)
    tap(831, 336)                                           # the small Throw: joins
    game.send(finger(0, 43, 336), finger(0, 70, 336, 'touch_move'), {'type': 'wait', 'ms': 200}, lift(0))
    for _ in range(2):                                      # a friend with a gamepad joins, and is ready
        game.send(pad(1, 'button_south', hold=True), {'type': 'wait', 'ms': 120}, {'type': 'release_all'},
                  {'type': 'wait', 'ms': 120})
    check(controls(), 'a gamepad leaves the controls to the finger')
    tap(831, 336)                                           # ready
    game.until(lambda: game.find('Start'), 'the level', 20)
    game.until(lambda: not shown(game, 'Title'), 'the title to go')
    check(game.field('Player1', 'TextComponent', 'text') == '1 MAGE', 'the stick chose the next hero')

    x = game.place(1)[0]
    game.send(finger(0, *stick), finger(0, stick[0] + 44, stick[1], 'touch_move'), {'type': 'wait', 'ms': 500},
              keep=True)
    there = game.place(1)[0]
    check(there > x + 1.5, 'the stick walks to the right')
    game.send(pad(1, 'button_south', hold=True), {'type': 'wait', 'ms': 200}, keep=True)
    check(game.velocity(1)[0] > 0 and game.find('Shot2'), 'and goes on while the friend throws')
    game.send(pad(1, 'button_south', value=0, hold=True), keep=True)
    game.send(finger(1, *throw), {'type': 'wait', 'ms': 400}, keep=True)
    check(game.velocity(1)[0] == 0 and game.find('Shot1'), 'another finger throws, and the hero stands')
    game.look('touch_level', 0, 0, 28, 16)
    game.send(finger(0, stick[0] - 44, stick[1], 'touch_move'), lift(1), {'type': 'wait', 'ms': 100}, keep=True)
    check(game.velocity(1)[0] < 0, 'and walks on, the other way, when it lets go')
    game.send(lift(0), {'type': 'wait', 'ms': 300})
    check(game.velocity(1)[0] == 0, 'without a finger it stands')
    tap(*pause)
    game.until(lambda: shown(game, 'PausePanel'), 'the pause')
    check(not controls(), 'the controls are away in the pause')
    time.sleep(0.3)
    game.send({'type': 'click', 'x': 437, 'y': 142})        # Resume
    game.until(lambda: controls(), 'the game to go on with its controls')


SCENES = {'touch': 'menu', 'menu': 'menu', 'level_1': 'level_1', 'level_2': 'level_2', 'level_3': 'level_3',
          **{'level_%d' % n: 'level_%d' % n for n in range(4, 9)}, 'level_9': 'menu',
          'traps': 'traps', 'torch': 'torch', 'strains': 'strains', 'horde': 'horde',
          'party': 'party', 'below': 'party',
          'join': 'heroes', 'dark': 'dark_room', 'stairs': 'dark_room', 'fight': 'fight', 'hunt': 'fight'}


FLAGS = {'touch': ['--platform=android', '--width=874']}


def main():
    app, project, what = sys.argv[1:4]
    game = Game(app, project, sys.argv[4] if len(sys.argv) > 4 else 'sdl3_gl', SCENES[what],
                RUNS.get(what), FLAGS.get(what, ()))
    try:
        if what in RUNS:
            go_on_from_menu(game)
        {'join': join, 'dark': dark, 'stairs': stairs, 'fight': fight, 'hunt': hunt, 'party': party, 'below': below,
         'strains': strains, 'horde': horde, 'torch': torch,
         'traps': traps, 'touch': touch, 'menu': menu,
         'level_1': level_1, 'level_2': level_2, 'level_3': level_3, 'level_4': level_4, 'level_5': level_5,
         'level_6': level_6, 'level_7': level_7, 'level_8': level_8, 'level_9': level_9}[what](game)
        # A frame over the scripts' budget tells of a busy computer, not of the game.
        wrong = [line for line in game.output().splitlines()
                 if '[genie]' in line and (' error ' in line or (' warning ' in line and 'scripting.frame_ms' not in line)) or
                 'cannot play' in line]
        check(not wrong, 'no errors or warnings in the log, and every sound was found ' + ' '.join(wrong))
    except Failure as failure:
        print('FAILED: %s' % failure)
        if game.find('Bar1'):
            print('health %d' % game.health(1))
        print(game.output()[-3000:])
        return 1
    finally:
        game.close()
    return 0


if __name__ == '__main__':
    sys.exit(main())
