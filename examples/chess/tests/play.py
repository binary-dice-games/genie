"""Plays the game like a person: real clicks in real windows, sent through the
MCP server (docs/mcp.md, `send_input`), and reads the texts on the screen.

    python3 play.py <genie app> <project folder> <local|draw|computer|network|settings|touch> [renderer]

Exits with 0 when everything went as expected, 1 when not, and 77 when this
computer cannot open the renderer. With GENIE_CHESS_SHOTS set to a folder the
pictures are kept there. ctest runs it (tests/CMakeLists.txt).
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
SHOTS = os.environ.get('GENIE_CHESS_SHOTS')
WEB = urllib.request.build_opener(urllib.request.ProxyHandler({}))

# Buttons of the scenes in the pixels of the 1280 x 720 window.
BUTTONS = {
    'Single Player': (640, 258), 'Local Game': (640, 310), 'Host Game': (640, 362), 'Join Game': (640, 414),
    'Settings': (640, 466), 'Credits': (640, 518),
    'Play White': (540, 306), 'Play Black': (740, 306), 'Easy': (456, 434), 'Normal': (640, 434), 'Hard': (824, 434),
    'Start': (532, 522), 'Address': (640, 320), 'Connect': (532, 484), 'Credits Back': (640, 542), 'Art Link': (640, 380),
    'Board': (400, 250), 'Pieces': (640, 250), 'Markers': (880, 250), 'Settings Back': (640, 572),
    'Next Page': (478, 570), 'Picker Back': (640, 570), 'Rematch': (532, 640),
}
for place in range(8):      # in the grid of boards, pieces or markers
    BUTTONS['Pick %d' % place] = (373 + 178 * (place % 4), 252 + 180 * (place // 4))


class Failure(Exception):
    pass


def free_port():
    with socket.socket() as s:
        s.bind(('127.0.0.1', 0))
        return s.getsockname()[1]


class Game:
    """One running game."""

    def __init__(self, name, app, project, renderer, folder=None, flags=()):
        self.name = name
        self.port = free_port()
        # The player's own folder: neither yours nor the other game's.
        self.folder = folder or tempfile.mkdtemp(prefix='chess_' + name + '_')
        self.log = open(os.path.join(self.folder, 'log'), 'w+', errors='replace')
        # In place of a browser: writes down the address it should open.
        browser = os.path.join(self.folder, 'xdg-open')
        with open(browser, 'w') as f:
            f.write('#!/bin/sh\necho "$1" >> "%s/opened"\n' % self.folder)
        os.chmod(browser, 0o755)
        env = dict(os.environ, SDL_AUDIODRIVER='dummy', HOME=self.folder, XDG_DATA_HOME=self.folder,
                   PATH=self.folder + os.pathsep + os.environ['PATH'])
        env.setdefault('SDL_VIDEODRIVER', 'offscreen')
        self.process = subprocess.Popen(
            [app, '--project=' + project, '--mode=game', '--rebake=false', '--renderer=' + renderer,
             '--mcp_port=%d' % self.port] + list(flags), cwd=self.folder, env=env, stdout=self.log, stderr=subprocess.STDOUT)
        self.until(lambda: self.text('GameTitle') == 'CHESS', 'the menu', 60)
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

    def opened_page(self):
        """The web address the game opened last."""
        try:
            with open(os.path.join(self.folder, 'opened')) as f:
                return f.read().split()[-1]
        except (OSError, IndexError):
            return None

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

    def move(self, move, black_side=False):
        """Clicks the piece and then its target, such as e2e4 (Top view)."""
        events = []
        for square in (move[:2], move[2:4]):
            column, row = 'abcdefgh'.index(square[0]), 8 - int(square[1])
            if black_side:
                column, row = 7 - column, 7 - row
            events.append({'type': 'click', 'x': 416 + 64 * column, 'y': 168 + 64 * row})
            events.append({'type': 'wait', 'ms': 50})
        self.send(*events)

    def check_log(self):
        lines = self.output().splitlines()
        for i, line in enumerate(lines):
            if re.search(r'\berror\b', line, re.I) and 'audio' not in line.lower():
                raise Failure(self.name + ' logged: ' + '\n'.join(lines[i:i + 20]))


def play(game, moves):
    """Both sides on one computer."""
    for i, move in enumerate(moves):
        turn = 'Black' if i % 2 else 'White'
        game.until(lambda: (game.text('Status') or '').endswith(turn + ' to move'), turn + "'s turn")
        game.move(move)


def local(start):
    """Checkmate in four moves, then a rematch."""
    game = start('local')
    game.press('Local Game')
    play(game, 'e2e4 e7e5 f1c4 b8c6 d1h5 g8f6 h5f7'.split())
    game.says('Title', 'White wins')
    game.says('ResultReason', 'by checkmate')
    game.says('ResultMoves', '4 moves')
    white = game.text('WhiteMoves').split()
    black = game.text('BlackMoves').split()
    if white != ['e4', 'Bc4', 'Qh5', 'Qxf7#'] or black != ['e5', 'Nc6', 'Nf6']:
        raise Failure('wrong history: %s %s' % (white, black))
    time.sleep(3.5)     # the animation
    game.picture('win')
    game.press('Rematch')
    game.says('Status', 'White to move')
    if (game.text('WhiteMoves') or '').strip():
        raise Failure('the history was not emptied')


def draw(start):
    """The shortest stalemate known, ten moves (Sam Loyd)."""
    game = start('draw')
    game.press('Local Game')
    play(game, ('e2e3 a7a5 d1h5 a8a6 h5a5 h7h5 h2h4 a6h6 a5c7 f7f6 c7d7 e8f7 d7b7 d8d3 b7b8 d3h7 b8c8 f7g6 '
                'c8e6').split())
    game.says('Title', 'Draw')
    game.says('ResultReason', 'Stalemate: no legal move is left')
    game.says('ResultMoves', '10 moves')
    time.sleep(3.5)
    game.picture('draw')


def computer(start):
    """The credits, and the first moves against the computer, with black."""
    game = start('computer')
    game.press('Credits')
    game.opened('CreditsPanel')
    game.picture('credits')
    game.press('Art Link')
    if sys.platform.startswith('linux'):
        game.until(lambda: game.opened_page() == 'https://pulsarcp.itch.io/chess', 'the browser to open')
    game.press('Credits Back')
    game.closed('CreditsPanel')
    game.press('Single Player')
    game.opened('SinglePanel')
    game.press('Play Black')
    game.press('Normal')
    game.picture('single')
    game.press('Start')
    for i, move in enumerate(('a7a6', 'h7h6')):
        # The computer has white: it moves first, and only once.
        game.until(lambda: len((game.text('WhiteMoves') or '').split()) == i + 1, 'move %d of the computer' % (i + 1),
                   60)
        game.until(lambda: (game.text('Status') or '').endswith('Your move'), 'our turn')
        if len((game.text('BlackMoves') or '').split()) != i:
            raise Failure('the computer moved for us: ' + game.text('BlackMoves'))
        game.move(move, True)
        game.until(lambda: len((game.text('BlackMoves') or '').split()) == i + 1, 'our move ' + move)
        if i == 0:
            game.picture('thinking')
    game.until(lambda: len((game.text('WhiteMoves') or '').split()) == 3, 'the third move of the computer', 60)
    game.picture('playing')


def network(start):
    """Two games on this computer: the shortest checkmate, then black leaves."""
    host = start('host')
    host.press('Host Game')
    host.says('Status', 'Waiting for your opponent')
    host.picture('waiting')
    guest = start('guest')
    guest.press('Join Game')
    guest.send({'type': 'wait', 'ms': 300}, {'type': 'click', 'x': BUTTONS['Address'][0], 'y': BUTTONS['Address'][1]},
               {'type': 'text', 'text': '127.0.0.1'})
    guest.press('Connect')
    guest.says('Status', "Your opponent's move", 30)
    for i, move in enumerate('f2f3 e7e5 g2g4 d8h4'.split()):
        mover = guest if i % 2 else host
        mover.until(lambda: (mover.text('Status') or '').endswith('Your move'), 'its turn')
        mover.move(move, mover is guest)
    for game in (host, guest):
        game.says('Title', 'Black wins')
        game.says('ResultMoves', '2 moves')
    guest.press('Rematch')
    host.says('RematchNote', 'Your opponent wants a rematch')
    host.picture('rematch')
    guest.check_log()
    guest.process.terminate()
    host.says('RematchNote', 'Your opponent is gone', 30)


def settings(start):
    """Choices from the grids show at once, are saved in the player's folder and
    are there next time."""
    game = start('settings')
    game.press('Settings')
    game.opened('SettingsPanel')
    game.says('BoardName', 'Maple Burl')
    game.picture('panel')
    for what, page, pick, name in (('Board', 0, 5, 'Porcelain Kintsugi'), ('Pieces', 1, 2, 'Delft Porcelain'),
                                   ('Markers', 0, 1, 'Bold')):
        game.press(what)
        game.opened('PickerPanel')
        game.says('PickerTitle', what)
        for _ in range(page):
            game.press('Next Page')
            game.says('PageNumber', '2 / 2')
        game.press('Pick %d' % pick)
        game.says(what + 'Name', name)
        game.picture(what.lower())
        game.press('Picker Back')
        game.closed('PickerPanel')
    saved = lambda: [os.path.join(folder, name) for folder, _, names in os.walk(game.folder) for name in names
                     if name == 'settings.json' and 'bold' in open(os.path.join(folder, name)).read()]
    game.until(saved, 'the settings to be saved in ' + game.folder)
    game.process.kill()
    game.process.wait()
    again = start('again', game.folder)
    again.press('Settings')
    again.opened('SettingsPanel')
    again.says('PiecesName', 'Delft Porcelain')
    again.press('Settings Back')
    again.closed('SettingsPanel')
    again.press('Local Game')
    again.says('Status', 'White to move')
    again.move('e2e4')
    again.until(lambda: again.text('Status') == 'Black to move', "black's turn")
    again.send({'type': 'click', 'x': 416 + 64 * 3, 'y': 168 + 64})
    time.sleep(0.5)
    again.picture('board')


def touch(start):
    """In a phone's browser: no network game, large buttons, a larger board."""
    game = start('touch', flags=['--platform=browser,mobile'])
    game.picture('menu')
    game.send({'type': 'click', 'x': 640, 'y': 360})        # Local Game: the second of five, not of seven
    game.says('Status', 'White to move')
    for square in ('e2', 'e4'):
        column, row = 'abcdefgh'.index(square[0]), 8 - int(square[1])
        game.send({'type': 'click', 'x': 640 + 76.8 * (column - 3.5), 'y': 374 + 76.8 * (row - 3.5)})
    game.says('Status', 'Black to move')
    game.send({'type': 'click', 'x': 120, 'y': 44})
    game.opened('GameMenu')
    game.picture('game-menu')


def main():
    app, project, name = sys.argv[1:4]
    renderer = sys.argv[4] if len(sys.argv) > 4 else 'sdl3_gl'
    games = []

    def start(title, folder=None, flags=()):
        # In the list before it runs, so that a failed start is closed too.
        game = Game.__new__(Game)
        games.append(game)
        game.__init__(title, os.path.abspath(app), os.path.abspath(project), renderer, folder, flags)
        return game

    try:
        {'local': local, 'draw': draw, 'computer': computer, 'network': network, 'settings': settings, 'touch': touch}[name](start)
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
