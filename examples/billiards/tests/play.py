"""Plays the game like a person: real clicks in a real window, sent through the MCP
server (docs/mcp.md, `send_input`), and reads the texts on the screen.

    python3 play.py <genie app> <project folder> <match|win|lose|fouls|settings|preview|breaks> [renderer]

win, lose, fouls, preview and breaks run a copy of the project with setup.py in the game
scene, which puts the balls where the test needs them. Exits with 0 when everything went
as expected, 1 when not, and 77 when this computer cannot open the renderer. With
GENIE_BILLIARDS_SHOTS set to a folder the pictures are kept there. ctest runs it
(tests/CMakeLists.txt).
"""
import base64
import json
import math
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
SHOTS = os.environ.get('GENIE_BILLIARDS_SHOTS')
WEB = urllib.request.build_opener(urllib.request.ProxyHandler({}))
HERE = os.path.dirname(os.path.abspath(__file__))

# Buttons of the scenes in the pixels of the 1280 x 720 window.
BUTTONS = {
    'Start Game': (640, 310), 'Settings': (640, 382), 'Credits': (640, 454), 'Credits Back': (640, 538),
    'Blue': (690, 382), 'First ball': (738, 442), 'Settings Back': (640, 538),
    'Menu': (66, 34), 'Resume': (640, 298), 'Concede': (640, 422), 'Main Menu': (640, 484),
    'Yes, concede': (540, 401), 'No': (740, 401), 'Rematch': (520, 535), 'Result Menu': (760, 535),
}


class Failure(Exception):
    pass


def free_port():
    with socket.socket() as s:
        s.bind(('127.0.0.1', 0))
        return s.getsockname()[1]


class Game:
    """One running game."""

    def __init__(self, name, app, project, renderer, folder=None, setup=None, flags=()):
        self.name = name
        self.port = free_port()
        # The player's own folder: neither yours nor the other game's.
        self.folder = folder or tempfile.mkdtemp(prefix='billiards_' + name + '_')
        self.log = open(os.path.join(self.folder, 'log'), 'w+', errors='replace')
        if setup:
            project = with_setup(project, setup, self.folder)
        env = dict(os.environ, SDL_AUDIODRIVER='dummy', HOME=self.folder, XDG_DATA_HOME=self.folder)
        env.setdefault('SDL_VIDEODRIVER', 'offscreen')
        self.process = subprocess.Popen(
            [app, '--project=' + project, '--mode=game', '--rebake' if setup else '--rebake=false', '--renderer=' + renderer,
             '--mcp_port=%d' % self.port] + list(flags), cwd=self.folder, env=env, stdout=self.log, stderr=subprocess.STDOUT)
        self.until(lambda: self.text('GameTitle') == 'BILLIARDS', 'the menu', 60)
        time.sleep(0.5)

    def close(self):
        self.process.kill()
        self.process.wait()
        self.log.close()
        shutil.rmtree(self.folder, ignore_errors=True)

    def output(self):
        self.log.flush()
        with open(self.log.name, errors='replace') as f:
            # Without a sound card its library fills the log.
            return ''.join(line for line in f if not re.search('ALSA|[Jj]ack|Cannot connect', line))

    def call(self, tool, **args):
        body = {'jsonrpc': '2.0', 'id': 1, 'method': 'tools/call', 'params': {'name': tool, 'arguments': args}}
        request = urllib.request.Request('http://127.0.0.1:%d/mcp' % self.port, json.dumps(body).encode(),
                                         {'Content-Type': 'application/json'})
        with WEB.open(request, timeout=60) as answer:
            result = json.loads(answer.read())['result']
        if result['isError']:
            raise Failure('%s: %s %s: %s' % (self.name, tool, args, result['structuredContent']))
        return result

    def object(self, name):
        found = self.call('find_objects', name=name)['structuredContent']['objects']
        for o in found:
            if o['name'] == name:
                return self.call('get_object', object=o['id'])['structuredContent']
        return None

    def text(self, name):
        """What the text object `name` says now; None while there is none."""
        try:
            o = self.object(name)
        except (OSError, Failure):
            if self.process.poll() is not None:
                if self.process.returncode == 4:
                    sys.exit(SKIP)
                raise Failure(self.name + ' ended:\n' + self.output()[-3000:])
            return None
        return (o or {}).get('components', {}).get('TextComponent', {}).get('text')

    def until(self, condition, what, seconds=20):
        end = time.time() + seconds
        while time.time() < end:
            if condition():
                return
            time.sleep(0.05)
        self.picture('failure')
        raise Failure('%s: waited too long for %s. It says "%s".\n%s' %
                      (self.name, what, self.text('Status'), self.output()[-2000:]))

    def opened(self, panel):
        """Waits until a panel is open."""
        self.until(lambda: (self.object(panel) or {}).get('panel_open'), panel + ' to open')

    def closed(self, panel):
        self.until(lambda: not (self.object(panel) or {}).get('panel_open'), panel + ' to close')

    def says(self, name, text, seconds=20):
        self.until(lambda: self.text(name) == text, '%s to say "%s"' % (name, text), seconds)

    def send(self, *events):
        self.call('send_input', events=list(events))

    def press(self, button):
        x, y = BUTTONS[button]
        self.send({'type': 'click', 'x': x, 'y': y})

    def picture(self, name):
        if not SHOTS:
            return
        time.sleep(1)       # images just asked for are still loading
        for part in self.call('get_screenshot')['content']:
            if part['type'] == 'image':
                with open(os.path.join(SHOTS, '%s-%s.png' % (self.name, name)), 'wb') as f:
                    f.write(base64.b64decode(part['data']))

    def on_table(self, *steps):
        """Mouse on the table: (type, x, y) in the units of the table. All in one call, because a
        button is let go at its end."""
        events = []
        for step in steps:
            kind, x, y = step[:3]
            event = {'type': kind, 'x': 640 + 7 * x, 'y': 409 + 7 * y}
            if len(step) > 3:
                event['button'] = step[3]
            events += [event, {'type': 'wait', 'ms': 80}]
        self.send(*events)

    def shoot(self, at, back):
        """Aims at a place, pulls the mouse back to another one and lets go."""
        half = ((at[0] + back[0]) / 2, (at[1] + back[1]) / 2)
        self.on_table(('move',) + at, ('mouse_down',) + at, ('move',) + half, ('move',) + back, ('mouse_up',) + back)

    def printed(self):
        """What setup.py printed, oldest first."""
        entries = self.call('get_log', limit=300)['structuredContent']['entries']
        return [e['message'] for e in reversed(entries) if e['message'].startswith('# ')]

    def check_log(self):
        lines = self.output().splitlines()
        for i, line in enumerate(lines):
            if re.search(r'\berror\b', line, re.I) and 'audio' not in line.lower():
                raise Failure(self.name + ' logged: ' + '\n'.join(lines[i:i + 20]))


def match(start):
    """Place, a shot that is cancelled, one too weak, the break; menu, concede, rematch."""
    game = start('match')
    game.press('Start Game')
    game.says('Status', 'Player 1: place the cue ball behind the line')
    game.on_table(('move', -50, 10), ('click', 20, 10))         # it stays behind the line
    game.says('Status', 'Player 1: break')
    game.on_table(('move', 36, 0), ('mouse_down', 36, 0), ('move', 16, 4), ('mouse_down', 16, 4, 'right'),
                  ('mouse_up', 16, 4, 'right'), ('mouse_up', 16, 4))
    game.shoot((36, 0), (35.5, 0))
    time.sleep(0.5)
    game.says('Status', 'Player 1: break')
    game.press('Menu')
    game.opened('GameMenu')
    game.press('Resume')
    game.closed('GameMenu')
    game.shoot((36, 0), (8, 8))
    game.until(lambda: game.text('Status') != 'Player 1: break', 'the balls to rest', 40)
    game.picture('break')
    game.press('Menu')
    game.opened('GameMenu')
    game.picture('menu')
    game.press('Concede')
    game.opened('ConfirmConcede')
    game.press('No')
    game.closed('ConfirmConcede')
    game.press('Concede')
    game.opened('ConfirmConcede')
    loser = 1 if 'Player 1' in game.text('Status') else 2
    game.press('Yes, concede')
    game.opened('ResultPanel')
    game.says('ResultTitle', 'Player %d wins' % (3 - loser))
    game.says('ResultReason', 'Player %d conceded' % loser)
    game.says('ResultShots', 'after 1 shot')
    time.sleep(3)               # the animation
    game.press('Rematch')
    game.says('Status', 'Player 2: place the cue ball behind the line')
    game.says('Wins%d' % (3 - loser), '1')
    game.press('Menu')
    game.opened('GameMenu')
    game.press('Main Menu')
    game.says('GameTitle', 'BILLIARDS')


def win(start):
    """The 8 in the called pocket."""
    game = start('win', 'win')
    game.press('Start Game')
    game.says('Status', 'Player 1: the 8 is left, click the pocket for it')
    game.shoot((57.17, 21.17), (45, 16))                        # not without a pocket
    time.sleep(0.5)
    game.on_table(('move', 73, -37), ('click', 73, -37), ('move', 73, 37), ('click', 73, 37))
    game.says('Status', 'Player 1: the 8 into the marked pocket')
    game.picture('called')
    game.shoot((57.17, 21.17), (45, 16.1))
    game.says('ResultReason', 'Player 1 pocketed the 8 in the called pocket')
    game.says('ResultTitle', 'Player 1 wins')
    game.opened('ResultPanel')
    time.sleep(4)
    game.picture('win')
    game.press('Result Menu')
    game.says('GameTitle', 'BILLIARDS')


def lose(start):
    """The 8 while a ball of the own group is left."""
    game = start('lose', 'lose')
    game.press('Start Game')
    game.says('Status', 'Player 1: solids')
    game.shoot((57.17, 21.17), (45, 16.1))
    game.says('ResultReason', 'Player 1 pocketed the 8 too early')
    game.says('ResultTitle', 'Player 2 wins')


def fouls(start):
    """The cue ball into a pocket; then the other player hits the wrong ball."""
    game = start('fouls', 'fouls')
    game.press('Start Game')
    game.says('Status', 'Player 1: solids')
    game.shoot((72.2, 36.2), (62, 26.2))
    game.says('MessageText', 'Foul: the cue ball was pocketed')
    game.says('Status', 'Player 2: ball in hand, place it anywhere')
    # Gently and not towards a pocket: how far the cue ball follows the other one depends on
    # the frame rate, and a cue ball in a pocket is the foul that counts.
    game.on_table(('move', 20, 0), ('click', 20, 0))
    game.says('Status', 'Player 2: stripes')
    game.shoot((0, 20), (6, 14))
    game.says('MessageText', 'Foul: the wrong ball was hit first')
    game.says('Status', 'Player 1: ball in hand, place it anywhere')


def settings(start):
    """Choices show at once, are saved in the player's folder and are there next time."""
    game = start('settings')
    game.press('Credits')
    game.opened('CreditsPanel')
    game.press('Credits Back')
    game.closed('CreditsPanel')
    game.press('Settings')
    game.opened('SettingsPanel')
    game.press('Blue')
    game.press('First ball')
    game.picture('panel')
    saved = lambda: [os.path.join(folder, name) for folder, _, names in os.walk(game.folder) for name in names
                     if name == 'settings.json' and 'blue' in open(os.path.join(folder, name)).read()]
    game.until(saved, 'the settings to be saved in ' + game.folder)
    game.press('Settings Back')
    game.closed('SettingsPanel')
    game.process.kill()
    game.process.wait()
    again = start('again', folder=game.folder)
    again.press('Start Game')
    again.says('Status', 'Player 1: place the cue ball behind the line')
    again.picture('table')
    cloth = again.object('Cloth')['components']['SpriteComponent']['color']
    if cloth[2] <= cloth[1]:
        raise Failure('the cloth is not blue: %s' % cloth)


def direction(game):
    return math.degrees(game.object('Cue')['components']['PoseComponent'].get('rotation', 0.0))


def touch(start):
    """On a phone: a finger does not hover, so every press comes from nowhere."""
    game = start('touch', flags=['--platform=android'])
    game.send({'type': 'click', 'x': 640, 'y': 306})
    game.says('Status', 'Player 1: drag the cue ball to its place behind the line')
    game.on_table(('mouse_down', -50, 0), ('move', -50, 5), ('move', -50, 10), ('mouse_up', -50, 10))
    playing = 'Player 1: break. Drag to aim, the bar at the left shoots'
    game.says('Status', playing)
    game.on_table(('click', 36, 0))                             # a tap points the cue
    expected = math.degrees(math.atan2(-10, 86))
    game.until(lambda: abs(direction(game) - expected) < 0.5, 'the cue to point at the tap')
    game.on_table(('mouse_down', 0, 10), ('move', 0, 20), ('move', 0, 30), ('mouse_up', 0, 30))
    turned = expected + math.degrees(math.atan2(20, 50))        # as far as the finger went around
    game.until(lambda: abs(direction(game) - turned) < 1.5, 'the cue to turn with the finger')
    game.picture('aim')
    game.on_table(('click', 36, 0))
    wait = {'type': 'wait', 'ms': 80}
    low, high = {'type': 'move', 'x': 40, 'y': 698}, {'type': 'move', 'x': 40, 'y': 190}
    game.send({'type': 'mouse_down', 'x': 40, 'y': 690}, wait, high, wait, low, wait, {'type': 'mouse_up', 'x': 40, 'y': 698})
    time.sleep(0.5)
    game.says('Status', playing)                                # back at the bottom: cancelled
    game.send({'type': 'mouse_down', 'x': 40, 'y': 690}, wait, high, wait, {'type': 'mouse_up', 'x': 40, 'y': 190})
    game.until(lambda: game.text('Status') != playing, 'the balls to rest', 40)


def measured(start, name):
    """setup.py shoots, and writes what it measured into the log."""
    game = start(name, name)
    game.press('Start Game')
    game.says('Status', 'Player 1: place the cue ball behind the line')
    game.on_table(('move', 85.7, -8))
    game.until(lambda: '# done' in game.printed(), 'all shots', 90)
    print('\n'.join(game.printed()))
    if 'WRONG' in ''.join(game.printed()):
        raise Failure('see above')


def with_setup(project, name, folder):
    """A copy of the project with setup.py on an object of the game scene."""
    copy = os.path.join(folder, 'project')
    shutil.copytree(project, copy, ignore=shutil.ignore_patterns('docs', 'build', 'tests', 'tools'))
    shutil.copytree(os.path.join(project, '..', 'shared'), os.path.join(folder, 'shared'))
    scripts = os.path.join(copy, 'assets', 'scripts', 'billiards')
    with open(os.path.join(HERE, 'setup.py')) as f:
        source = f.read().replace('SITUATION', name)
    with open(os.path.join(scripts, 'setup.py'), 'w') as f:
        f.write(source)
    with open(os.path.join(scripts, 'setup.meta'), 'w') as f:
        f.write('{"toolchain": "script", "sources": [{"role": "script", "path": "setup.py"}]}')
    scene = os.path.join(copy, 'assets', 'scenes', 'game.scene')
    with open(scene) as f:
        data = json.load(f)
    slot = {'class_name': 'Setup', 'enabled': True, 'params': {'$list': []}, 'script': 'scripts/billiards/setup.py'}
    data['layers'][0]['objects'].append({
        'children': [], 'class': 'Object', 'fields': {'name': 'Setup'}, 'key': '#00dddd01', 'id': '#00dddd02',
        'components': [{'class': 'PoseComponent', 'fields': {}}, {'class': 'ScriptComponent', 'fields': {
            'slots': {'$obj': {'fields': {'0': {'$obj': {'fields': slot}}}}}}}]})
    with open(scene, 'w') as f:
        json.dump(data, f)
    return copy


def main():
    app, project, name = sys.argv[1:4]
    renderer = sys.argv[4] if len(sys.argv) > 4 else 'sdl3_gl'
    games = []

    def start(title, setup=None, folder=None, flags=()):
        # In the list before it runs, so that a failed start is closed too.
        game = Game.__new__(Game)
        games.append(game)
        game.__init__(title, os.path.abspath(app), os.path.abspath(project), renderer, folder, setup, flags)
        return game

    try:
        if name in ('preview', 'breaks'):
            measured(start, name)
        else:
            {'match': match, 'win': win, 'lose': lose, 'fouls': fouls, 'settings': settings,
             'touch': touch}[name](start)
        for game in games:
            game.check_log()
        print('ok')
    except Failure as failure:
        print(failure)
        sys.exit(1)
    finally:
        for game in games:
            if hasattr(game, 'process'):
                game.close()


if __name__ == '__main__':
    main()
