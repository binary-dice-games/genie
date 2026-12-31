"""A box: breaks after some hits from below or stomps, and throws out coins."""
import genie
from genie import Behaviour, Param
import scripts.platformer.level as level


class Box(Behaviour):
    hits: int = Param(1, hint='How many hits it takes')
    coins: int = Param(1, hint='Coins inside')
    bounce: float = Param(170.0, hint='How the hero bounces off its top')

    def on_create(self):
        self.broken = False

    def on_contact(self, contact):
        if self.broken or not contact['other'].has_tag('hero') or contact['speed'] < 60:
            return
        # The normal points out of the hero: up when its head hits, down when its feet land.
        way = contact['normal'].y
        if abs(way) < 0.5:
            return
        if way > 0:
            level.hero.launch(self.bounce)
        self.hits -= 1
        if self.hits > 0:
            genie.publish('box_hit')
            self.start(self.shake())
        else:
            self.break_up()

    def shake(self):
        self.object.anim.animation = 'hit'
        yield genie.wait_seconds(3 / 20)
        self.object.anim.animation = 'idle'

    def break_up(self):
        self.broken = True
        genie.publish('box_broke')
        self.object.rigidbody.collides_with = 'None'
        self.object.anim.animation = 'break'
        level.now.add_coins(self.coins)
        p = self.object.pose.position
        for i in range(self.coins):
            coin = genie.scene.instantiate('prefabs/coin_pop.prefab', layer='World')
            coin.pose.set_position(p.x + (i - (self.coins - 1) / 2) * 10, p.y + 1, p.z + 8)
        self.start(self.vanish())

    def vanish(self):
        yield genie.wait_seconds(0.25)
        genie.scene.destroy(self.object)
