"""The end of a level: what each hero found, and what the torch gains. At the end of the run, who is among the
best enters three letters: up and down choose one, Throw goes on to the next."""
import math
import genie
from genie import Behaviour, Param
import scripts.arcade.run as run
import scripts.arcade.scores as scores

LETTERS = 'ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789'
NAME = 3                            # letters
REPEAT = 0.18                       # seconds between two letters while the stick is held


class Result(Behaviour):
    pause: float = Param(10.0, hint='Seconds it stays, if nobody presses Throw')
    patience: float = Param(60.0, hint='The same while somebody enters letters')

    def on_create(self):
        self.shown = 0.0            # seconds
        self.seen = True
        self.let_go = False         # all have, since it is shown
        self.names = {}             # player: {'letters': [0, 0, 0], 'at': 0, 'wait': 0.0, 'held': True}
        self.subscribe('level_result', self.on_result)

    def on_result(self, event):
        what = event['params']
        self.write('ResultText', what['text'])
        self.rows = sorted(run.players.keys())
        for row in range(1, 5):
            hero = run.players[self.rows[row - 1]] if row <= len(self.rows) else None
            self.write('ResultHero' + str(row), str(self.rows[row - 1]) + ' ' + hero['kind'].upper() if hero else '')
            self.write('ResultHere' + str(row), '+' + str(hero['points'] - hero['before']) if hero else '')
            self.write('ResultAll' + str(row), str(hero['points']) if hero else '')
            if hero:
                color = genie.scene.find('Player' + str(self.rows[row - 1])).text.color
                self.find('ResultHero' + str(row)).text.color = color
        self.write('ResultTorch', clock(math.ceil(run.torch)) + ' + ' + clock(int(what['more'])) if what['more'] > 0
                   else '')
        self.find('ResultTorchIcon').visible = what['more'] > 0
        if what['last'] and what['counts']:
            self.ask_names()
        self.write('ResultHint', 'ENTER YOUR NAME' if self.names else 'THROW TO GO ON')
        self.object.visible = True
        self.shown = 0.0
        self.seen = False
        self.let_go = False

    def ask_names(self):
        points = {}
        for player in self.rows:
            points[player] = run.players[player]['points']
        for player in scores.who_enters(points):
            self.names[player] = {'letters': [0] * NAME, 'at': 0, 'wait': 0.0, 'held': True}
        if self.names:
            self.write('HeadF', 'NAME')

    def on_tick(self, dt):
        if self.seen:
            return
        self.shown += dt
        entering = False
        for player in self.names.keys():
            self.spell(player, self.names[player], dt)
            entering = entering or self.names[player]['at'] < NAME
        if self.names:
            if not entering or self.shown > self.patience:
                self.leave()
        elif self.shown > 1:        # who still throws does not skip it
            throws = self.pressed()
            self.let_go = self.let_go or not throws
            if (throws and self.let_go) or self.shown > self.pause:
                self.leave()

    def spell(self, player, name, dt):
        """One player's name."""
        if name['at'] < NAME:
            throws = genie.input.action_pressed('Throw', player)
            if throws and not name['held'] and self.shown > 1:
                name['at'] += 1
            name['held'] = throws
        if name['at'] < NAME:
            y = genie.input.action_value2d('Move', player).y
            name['wait'] -= dt
            if abs(y) < 0.5:
                name['wait'] = 0.0
            elif name['wait'] <= 0:
                name['wait'] = REPEAT
                at = name['at']
                name['letters'][at] = (name['letters'][at] + (1 if y > 0 else -1)) % len(LETTERS)
        text = ''
        for i in range(NAME):
            blinks = i == name['at'] and self.shown % 0.5 > 0.35
            text += LETTERS[name['letters'][i]] if i <= name['at'] and not blinks else '-'
        self.write('ResultHere' + str(self.rows.index(player) + 1), text)

    def pressed(self):
        for player in self.rows:
            if genie.input.action_pressed('Throw', player):
                return True
        return False

    def leave(self):
        self.seen = True
        for player in self.names.keys():
            name = ''.join([LETTERS[i] for i in self.names[player]['letters']])
            scores.enter(name, run.players[player]['kind'], run.level, run.players[player]['points'])
        genie.publish('result_seen')

    def find(self, name):
        return self.object.find_child(name)

    def write(self, name, text):
        self.find(name).text.text = text


def clock(seconds):
    return str(seconds // 60) + ':' + ('0' if seconds % 60 < 10 else '') + str(seconds % 60)
