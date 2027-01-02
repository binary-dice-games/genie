"""What happens to the party is heard, wherever it is: things, heroes who fall or go below, the torch, the end."""
import genie
from genie import Behaviour, Param
import scripts.arcade.sounds as sounds

ALIKE = {'potion-red': 'potion', 'potion-blue': 'potion'}       # things with a sound of another name
OWN = ('coins', 'treasure', 'food', 'key', 'spare-torch')       # the others are powers
WEAK = 25                           # health


class PartySounds(Behaviour):
    soon: int = Param(30, 'Ticks From', hint='Seconds the torch still burns')
    beat: float = Param(1.1, 'Heart Beats Every', hint='Seconds, while a hero is weak')

    def on_create(self):
        self.health = {}            # of each player
        self.wait = 0.0             # until the next beat
        self.subscribe('picked_up', self.on_picked_up)
        self.subscribe('hero_health', self.on_health)
        self.subscribe('hero_down', lambda e: sounds.play('fallen', 1.0))
        self.subscribe('hero_below', self.on_below)
        self.subscribe('player_joined', lambda e: sounds.play('ready'))
        self.subscribe('time_changed', self.on_time)
        self.subscribe('torches_out', lambda e: sounds.play('gong', 1.0))
        self.subscribe('level_result', self.on_result)

    def on_tick(self, dt):
        self.wait -= dt
        if self.wait <= 0 and any([0 < health < WEAK for health in self.health.values()]):
            self.wait = self.beat
            sounds.play('heart')

    def on_picked_up(self, event):
        kind = event['params']['kind']
        sounds.play(kind if kind in OWN else ALIKE.get(kind, 'power'))

    def on_health(self, event):
        self.health[event['params']['player']] = event['params']['health']

    def on_below(self, event):
        self.health[event['params']['player']] = 0      # safe: nobody worries about his heart
        sounds.play('stairs')

    def on_time(self, event):
        if 0 < event['params']['seconds'] <= self.soon:
            sounds.play('tick', 0.4)

    def on_result(self, event):
        self.health = {}
        if not event['params']['last']:     # the end of a run has music
            sounds.play('done')
