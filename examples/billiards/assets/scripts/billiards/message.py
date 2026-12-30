"""The banner over the table: fouls with their reason, the groups, whose turn it is.
One after the other, and never in the way of the mouse."""
import genie
from genie import Behaviour
import scripts.billiards.table as table

FOULS = {
    'break': 'Foul: too few balls reached a cushion',
    'scratch': 'Foul: the cue ball was pocketed',
    'nothing': 'Foul: no ball was hit',
    'wrong': 'Foul: the wrong ball was hit first',
    'cushion': 'Foul: no ball reached a cushion',
}
FADE = 0.2


class Message(Behaviour):
    def on_start(self):
        self.waiting = []           # (text, seconds)
        self.text, self.time, self.long = None, 0.0, 0.0
        self.label = genie.scene.find('MessageText')
        self.player = None
        self.subscribe('new_game', self.on_new_game)
        self.subscribe('foul', lambda e: self.say(FOULS[e['params']['reason']], 2.2))
        self.subscribe('groups_decided', self.on_groups)
        self.subscribe('turn_changed', self.on_turn)
        self.subscribe('game_over', lambda e: self.clear())
        self.fade(0.0)

    def say(self, text, seconds):
        self.waiting.append((text, seconds))

    def clear(self):
        self.waiting, self.time = [], self.long

    def on_new_game(self, event):
        self.clear()
        self.player = None

    def on_groups(self, event):
        p = event['params']
        self.say('Player ' + str(p['player'] + 1) + ' plays ' + p['group'], 1.8)

    def on_turn(self, event):
        player = table.game.player
        if player != self.player:
            self.say('Player ' + str(player + 1) + (' breaks' if table.game.phase == 'break' else "'s turn"), 1.3)
        self.player = player

    def on_tick(self, dt):
        if self.text is None:
            if not self.waiting:
                return
            self.text, self.long = self.waiting.pop(0)
            self.time = 0.0
            self.label.text.text = self.text
        self.time += dt
        if self.time >= self.long:
            self.text = None
            self.fade(0.0)
        else:
            self.fade(min(1.0, self.time / FADE, (self.long - self.time) / FADE))

    def fade(self, alpha):
        self.object.get_component('SpriteComponent').color = [1.0, 1.0, 1.0, alpha * 0.92]
        self.label.text.color = [0.93, 0.95, 0.96, alpha]
