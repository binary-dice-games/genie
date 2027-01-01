"""Who plays: a device joins with its own Throw button, at any time, and gets a hero near this object."""
import genie
from genie import Behaviour, Param
import scripts.arcade.run as run

KINDS = ['knight', 'mage', 'archer', 'barbarian']


class Choose(Behaviour):
    places: float = Param(48.0, hint='Distance between two heroes')
    near: float = Param(96.0, hint='When a hero has gone farther than this, who joins appears beside him')

    def on_start(self):
        genie.input.enable_action_map('Player')
        self.subscribe('player_joined', self.on_joined)
        for player in sorted(run.players.keys()):       # they come from the level above
            self.appear(player, self.place_of(player))
        genie.input.allow_joining('Player/Throw', 4)

    def on_destroy(self):
        genie.input.stop_joining()

    def place_of(self, player):
        here = self.object.pose.position
        return genie.vec3(here.x + (player - 2.5) * self.places, here.y, here.z)

    def on_joined(self, event):
        player = event['params']['player']
        run.join(player, KINDS[player - 1])
        at = self.place_of(player)
        for hero in genie.scene.find_by_tag('hero'):
            there = hero.pose.position
            if abs(there.x - at.x) > self.near or abs(there.y - at.y) > self.near:
                at = self.beside(there)
        self.appear(player, at)
        self.log('player ' + str(player) + ' joined with ' + event['params']['device'])

    def beside(self, there):
        """A free place next to a hero, or his own."""
        for x, y in ((-16, 0), (16, 0), (0, 16), (0, -16)):
            if not genie.physics.circle_cast(self.scene, there.x, there.y, there.x + x, there.y + y, 5,
                                             layers='Default,Building', level=int(there.z // 16)).hit:
                return genie.vec3(there.x + x, there.y + y, there.z)
        return there

    def appear(self, player, at):
        hero = genie.scene.instantiate('prefabs/hero.prefab', name='Hero' + str(player), layer='World')
        hero.pose.set_position(at.x, at.y, at.z)
        genie.send(hero, 'become', player, run.players[player]['kind'], run.players[player]['health'])
