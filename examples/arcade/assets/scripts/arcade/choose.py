"""Who plays: a device joins with its own Throw button and gets a hero, near this object."""
import genie
from genie import Behaviour, Param

KINDS = ['knight', 'mage', 'archer', 'barbarian']


class Choose(Behaviour):
    places: float = Param(48.0, hint='Distance between two heroes')

    def on_start(self):
        self.heroes = {}
        genie.input.enable_action_map('Player')
        self.subscribe('player_joined', self.on_joined)
        self.subscribe('player_left', self.on_left)
        genie.input.allow_joining('Player/Throw', 4)

    def on_destroy(self):
        genie.input.stop_joining()

    def on_joined(self, event):
        player = event['params']['player']
        here = self.object.pose.position
        at = genie.vec2(here.x + (player - 2.5) * self.places, here.y)
        hero = genie.scene.instantiate('prefabs/hero.prefab', at=at, name='Hero' + str(player))
        genie.send(hero, 'become', player, KINDS[player - 1])
        self.heroes[player] = hero
        self.log('player ' + str(player) + ' joined with ' + event['params']['device'])

    def on_left(self, event):
        player = event['params']['player']
        if player in self.heroes:
            genie.scene.destroy(self.heroes[player])
            del self.heroes[player]
