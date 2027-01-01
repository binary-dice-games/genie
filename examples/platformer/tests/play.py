"""Plays the game like a person: real keys and clicks in a real window, sent through the
MCP server (docs/mcp.md, `send_input`), and looks where the hero is.

    python3 play.py <genie app> <project folder> <levels|hero|moves|patrol|traps|results|touch|wide> [renderer]

levels starts all nine from the menu. hero runs, jumps, collects, stomps and pauses in the
first one. moves tries the second jump. patrol watches an enemy, traps the coil, the
plank and the crusher. results starts with a save and looks at the marks of the level buttons. touch plays
as on a phone, with fingers on the controls. wide looks at the camera on such a screen. Exits with 0 when everything went as
expected, 1 when not, and 77 when this computer cannot open the renderer. ctest runs it (tests/CMakeLists.txt).
"""
import base64
import json
import os
import re
import shutil
import socket
import subprocess
import sys
import tempfile
import time
import urllib.request

SKIP = 77
PROJECT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
WEB = urllib.request.build_opener(urllib.request.ProxyHandler({}))

# Buttons in the pixels of the 1280 x 720 window.
PLAY = (640, 300)
PAUSE = (1236, 40)
PAUSE_TO_MENU = (640, 498)
RESUME = (640, 296)
JUMP = (1144, 596)
STICK = (200, 560)          # anywhere in the lower left corner


def level_button(number):
    return 520 + (number - 1) % 3 * 120, 224 + (number - 1) // 3 * 112


class Failure(Exception):
    pass


def check(condition, text):
    if not condition:
        raise Failure(text)
    print('ok: ' + text)


class Game:
    def __init__(self, app, project, renderer, flags=()):
        with socket.socket() as s:
            s.bind(('127.0.0.1', 0))
            self.port = s.getsockname()[1]
        self.folder = tempfile.mkdtemp(prefix='platformer_')     # the saves go here
        self.log = open(os.path.join(self.folder, 'log'), 'w+', errors='replace')
        self.command = [app, '--project=' + project, '--mode=game', '--rebake=false', '--renderer=' + renderer,
                        '--mcp_port=%d' % self.port, *flags]
        self.open()

    def open(self):
        env = dict(os.environ, SDL_AUDIODRIVER='dummy', HOME=self.folder, XDG_DATA_HOME=self.folder)
        env.setdefault('SDL_VIDEODRIVER', 'offscreen')
        self.process = subprocess.Popen(self.command, cwd=self.folder, env=env, stdout=self.log,
                                        stderr=subprocess.STDOUT)
        self.until(lambda: self.find('MainMenu'), 'the menu', 60)
        time.sleep(0.5)

    def restart(self):
        """Ends the game and starts it again, with its saves."""
        self.process.kill()
        self.process.wait()
        self.open()

    def close(self):
        self.process.kill()
        self.process.wait()
        self.log.close()
        shutil.rmtree(self.folder, ignore_errors=True)

    def output(self):
        self.log.flush()
        with open(self.log.name, errors='replace') as f:
            return f.read()

    def answer(self, tool, **arguments):
        body = json.dumps({'jsonrpc': '2.0', 'id': 1, 'method': 'tools/call',
                           'params': {'name': tool, 'arguments': arguments}}).encode()
        request = urllib.request.Request('http://127.0.0.1:%d/mcp' % self.port, body,
                                         {'Content-Type': 'application/json'})
        with WEB.open(request, timeout=30) as answer:
            return json.load(answer)['result']['content']

    def call(self, tool, **arguments):
        for part in self.answer(tool, **arguments):
            if part['type'] == 'text':
                return json.loads(part['text'])

    def find(self, name):
        """The id of an object, or None."""
        try:
            found = self.call('find_objects', name=name, limit=100).get('objects', [])
        except OSError:
            return None
        found = [o['id'] for o in found if o['name'] == name]
        return found[0] if found else None

    def fields(self, name, component):
        found = self.find(name)
        return self.call('get_object', object=found, include_hidden=True)['components'][component] if found else None

    def place(self, name='Hero'):
        """(x, height) of an object in tiles, or None."""
        pose = self.fields(name, 'PoseComponent')
        return (pose['position'][0] / 16, pose['position'][2] / 16) if pose else None

    def picture(self, name):
        """Kept when PLATFORMER_SCREENSHOTS names a folder."""
        folder = os.environ.get('PLATFORMER_SCREENSHOTS')
        if folder:
            for part in self.answer('get_screenshot', target='game'):
                if part['type'] == 'image':
                    with open(os.path.join(folder, name + '.png'), 'wb') as f:
                        f.write(base64.b64decode(part['data']))

    def text(self, name):
        found = self.fields(name, 'TextComponent')
        return found['text'] if found else None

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

    def shown(self, name):
        """Is the object on screen? False too when there is none."""
        found = [o['id'] for o in self.call('find_objects', name=name, limit=100)['objects'] if o['name'] == name]
        if not found:
            return False
        return self.call('get_object', object=found[0], include_hidden=True)['fields'].get('visible', True)

    def click(self, at):
        self.send({'type': 'click', 'x': at[0], 'y': at[1]})
        time.sleep(0.4)

    def start(self, number):
        self.click(PLAY)
        self.click(level_button(number))
        self.until(lambda: self.place() is not None, 'level %d' % number)
        time.sleep(0.5)

    def highest(self, hold_ms):
        """How many tiles the hero rises when the button is held that long."""
        self.until(lambda: abs(self.place()[1] - 4) < 0.05, 'the ground')
        hero, top, begin, down = self.find('Hero'), 0, time.time(), True
        self.call('send_action', action='Platformer/Jump', hold=True)
        while time.time() < begin + 1.0:
            if down and time.time() > begin + hold_ms / 1000:
                self.call('send_action', action='Platformer/Jump', release=True)
                down = False
            top = max(top, self.call('get_object', object=hero)['components']['PoseComponent']['position'][2] / 16)
        return top - 4


def levels(game):
    for number in range(1, 10):
        game.start(number)
        found = re.findall(r'"number": (\d+)', json.dumps(game.fields('Level', 'ScriptComponent')))
        check((int(found[0]) if found else 1) == number, 'level %d starts' % number)    # 1 is not stored: the default
        game.click(PAUSE)
        game.click(PAUSE_TO_MENU)
        game.until(lambda: game.find('MainMenu') and not game.find('Hero'), 'the menu')
        time.sleep(0.4)


def hero(game):
    game.start(1)
    check(not game.shown('TouchControls'), 'no touch controls without a touch screen')
    x = game.place()[0]
    game.send({'type': 'key', 'key': 'd', 'hold_ms': 400})
    check(game.place()[0] > x + 2, 'the hero runs')
    check(int(game.text('CoinCount')) > 0, 'coins are collected: ' + game.text('CoinCount'))
    game.send({'type': 'key', 'key': 'a', 'hold_ms': 600})       # back, before the walker comes
    tap, full = game.highest(60), game.highest(600)
    check(3.7 < full < 4.5, 'a full jump is about 4.25 tiles: %.2f' % full)
    check(0.8 < tap < full - 1, 'a tap jumps lower: %.2f' % tap)
    for key in ('p', 'escape'):
        game.send({'type': 'key', 'key': key, 'hold_ms': 50})
        time.sleep(0.4)
        walker = game.place('Walker')
        time.sleep(0.3)
        check(walker == game.place('Walker'), key + ' stops the walker')
        game.send({'type': 'key', 'key': 'escape', 'hold_ms': 50})
        time.sleep(0.4)
        check(walker != game.place('Walker'), 'escape goes on')


def moves(game):
    """The second jump works each time, anywhere, and once."""
    game.start(1)
    hero = game.find('Hero')

    def rise(*presses, picture=False):
        """How high the hero gets when jump is pressed at these times, in seconds."""
        game.until(lambda: abs(game.place()[1] - 4) < 0.05, 'the ground')
        time.sleep(0.15)
        steps = sorted([(at, {'hold': True}) for at in presses] + [(at + 0.35, {'release': True}) for at in presses])
        top, begin = 0, time.time()
        while time.time() < begin + 1.8:
            if steps and time.time() > begin + steps[0][0]:
                game.call('send_action', action='Platformer/Jump', **steps.pop(0)[1])
            top = max(top, game.call('get_object', object=hero)['components']['PoseComponent']['position'][2] / 16)
            if picture and time.time() > begin + 0.6:
                game.picture('second_jump')
                picture = False
        return top - 4

    rise(0, 0.45, picture=True)         # not measured: the picture takes as long as the top of the jump
    for _ in range(3):
        high = rise(0, 0.45)
        check(6.3 < high < 8, 'a second jump in the air: %.2f' % high)
    high = rise(0, 0.45, 0.9)
    check(high < 8, 'there is no third one: %.2f' % high)


def patrol(game):
    """Enemies walk their whole route, and what broke or flashed looks as before."""
    game.start(1)
    walker, seen, end = game.find('Walker'), [], time.time() + 10
    while time.time() < end:
        seen.append(game.call('get_object', object=walker)['components']['PoseComponent']['position'][0] / 16)
        time.sleep(0.05)
    check(min(seen) < 9.3 and max(seen) > 15.7, 'the first walker goes from 9 to 16: %.1f to %.1f' % (min(seen), max(seen)))
    still = max(sum(abs(x - y) < 0.2 for x in seen[i:i + 20]) for i, y in enumerate(seen[:-20]))
    check(still < 19, 'and does not stay in one place')


def traps(game):
    """Traps put where the hero stands: they work, and then look as before."""
    game.start(1)
    game.until(lambda: abs(game.place()[1] - 4) < 0.05, 'the ground')
    x = game.place()[0] * 16

    def put(prefab, height):
        game.call('instantiate_prefab', prefab='prefabs/%s.prefab' % prefab, position=[x, 8, height * 16],
                  layer='World', name=prefab)
        check(game.find(prefab) is not None, 'a trap is put: ' + prefab)

    def looks_new(name):
        alpha = game.fields(name, 'SpriteComponent').get('color', [1, 1, 1, 1])[3]
        return alpha == 1 and not game.fields(name, 'AnimatedSpriteComponent').get('animation')

    put('coil', 12)
    game.until(lambda: not looks_new('coil'), 'the flash', 4)
    game.until(lambda: looks_new('coil'), 'the coil to rest without a spark', 3)

    game.call('send_action', action='Platformer/Jump', hold=True)
    game.until(lambda: game.place()[1] > 7, 'the hero to be in the air', 2)
    put('crumbling', 5)
    game.call('send_action', action='Platformer/Jump', release=True)
    game.until(lambda: not looks_new('crumbling'), 'the plank to break', 3)
    game.until(lambda: looks_new('crumbling'), 'the plank to be whole again', 6)
    game.call('delete_objects', objects=[game.find('crumbling')])
    time.sleep(0.3)         # the crusher looks for the ground below it at once

    lives = int(game.text('LifeCount'))
    put('crusher', 9)
    game.until(lambda: game.place('crusher')[1] < 5, 'the crusher to fall on the hero', 3)
    game.until(lambda: int(game.text('LifeCount')) == lives - 1, 'the hero to lose a life', 3)
    begin = time.time()
    game.until(lambda: game.place('crusher')[1] > 8.5, 'the crusher to go back', 5)
    check(time.time() - begin > 1, 'it goes back slowly')


def finger(number, at, dx=0, event='touch_down'):
    return {'type': event, 'finger': number, 'x': at[0] + dx, 'y': at[1]}


def touch(game):
    """Two fingers at once, which a mouse cannot do."""
    game.start(1)
    game.until(lambda: abs(game.place()[1] - 4) < 0.05, 'the ground')
    check(game.shown('TouchControls'), 'the controls show')
    x = game.place()[0]
    game.send(finger(0, STICK), finger(0, STICK, 70, 'touch_move'), {'type': 'wait', 'ms': 400}, keep=True)
    running = game.place()[0]
    check(running > x + 1.5, 'the stick runs to the right')
    game.send(finger(1, JUMP), {'type': 'wait', 'ms': 250}, keep=True)
    game.picture('touch')
    there = game.place()
    check(there[1] > 5.5 and there[0] > running + 1, 'the other finger jumps on the way: %.1f, %.1f' % there)
    game.send({'type': 'touch_up', 'finger': 1}, finger(0, STICK, -70, 'touch_move'), {'type': 'wait', 'ms': 300},
              keep=True)
    x = game.place()[0]
    game.send({'type': 'wait', 'ms': 300}, keep=True)
    check(game.place()[0] < x - 1, 'the stick runs to the left')
    game.send(finger(2, PAUSE), {'type': 'touch_up', 'finger': 2}, keep=True)
    game.until(lambda: not game.shown('TouchControls'), 'the pause to hide the controls')
    check(game.shown('PausePanel'), 'a third finger presses an ordinary button, the pause')

    def still():
        x = game.place()
        game.send({'type': 'wait', 'ms': 300}, keep=True)
        return game.place() == x
    game.until(still, 'the hero to stand still in the pause', 4)   # not at once after slow frames: gap 28 in the notes
    game.send({'type': 'release_all'})
    game.click(RESUME)
    game.until(lambda: game.shown('TouchControls'), 'the controls to come back')
    time.sleep(0.4)         # it brakes from the run the pause stopped
    x = game.place()[0]
    time.sleep(0.4)
    check(abs(game.place()[0] - x) < 0.2, 'nothing is held after the pause')


def wide(game):
    """A phone's screen is wider than the game's 16:9 and shows more of the level, but nothing beside it."""
    game.start(2)       # its button is in the middle, so at the same place on every screen
    camera = game.fields('Camera', 'PoseComponent')['position'][0]
    check(abs(camera - 240 * 1600 / 720 / 2) < 1, 'the picture begins where the level does: %.1f' % camera)
    game.picture('wide')


def results(game):
    """The marks of the level selection, from a save in which level 1 is done with two stars."""
    with open(os.path.join(PROJECT, 'genie.project')) as f:
        name = json.load(f)['name']
    saves = [os.path.join(d, name, 'saves') for d, folders, _ in os.walk(game.folder) if name in folders]
    check(len(saves) == 1, 'the game has a folder of its own')
    os.makedirs(saves[0], exist_ok=True)
    with open(os.path.join(saves[0], 'storage.json'), 'w') as f:
        json.dump({'levels': {'1': {'done': True, 'stars': 2, 'coins': 30}}}, f)
    game.restart()
    game.click(PLAY)
    marks = []
    for number in (1, 2):
        children = game.call('get_object', object=game.find('Level%d' % number))['children']
        parts = {c['name']: game.call('get_object', object=c['id'], include_hidden=True) for c in children}
        gold = [parts['Star%d' % i]['components']['SpriteComponent']['color'][0] == 1 for i in (1, 2, 3)]
        marks.append((parts['Done']['fields']['visible'], gold.count(True)))
    check(marks == [(True, 2), (False, 0)], 'the level buttons show what was reached: %s' % marks)


def main():
    app, project, name = sys.argv[1:4]
    flags = {'touch': ['--platform=android'], 'wide': ['--platform=android', '--width=1600', '--height=720']}
    game = Game(app, project, sys.argv[4] if len(sys.argv) > 4 else 'sdl3_gl', flags.get(name, ()))
    try:
        {'levels': levels, 'hero': hero, 'moves': moves, 'patrol': patrol, 'traps': traps, 'results': results, 'touch': touch, 'wide': wide}[name](game)
        for line in game.output().splitlines():
            if 'script' in line and ('error' in line or 'stopped' in line):
                raise Failure('the log has: ' + line)
        print('ok: no script errors')
        return 0
    except Failure as failure:
        print('FAILED: %s' % failure)
        print(game.output()[-3000:])
        return 1
    finally:
        game.close()


if __name__ == '__main__':
    sys.exit(main())
