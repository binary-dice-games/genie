"""A coin, a gem or a star: collected at a touch."""
import genie
from genie import Behaviour, Param
import scripts.platformer.level as level


class Pickup(Behaviour):
    coins: int = Param(1, hint='What it is worth')
    star: bool = Param(False, hint='One of the three stars of the level')

    def on_create(self):
        self.taken = False

    def on_enter(self, other):
        if self.taken or not other.has_tag('hero'):
            return
        self.taken = True
        if self.star:
            level.now.add_star()
        else:
            level.now.add_coins(self.coins)
            genie.publish('coin_taken', coins=self.coins)
        p = self.object.pose.position
        flash = genie.scene.instantiate('prefabs/sparkle.prefab', layer='World')
        flash.pose.set_position(p.x, p.y, p.z)
        genie.scene.destroy(self.object)
