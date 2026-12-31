"""What all enemies share: they walk, turn at walls and edges, and can be stomped.
walker.py, hopper.py and the others add what is special."""
import genie
from genie import Behaviour, Param
import scripts.platformer.level as level


class Enemy(Behaviour):
    speed: float = Param(30.0, hint='Walking speed, units a second', category='Enemy')
    half: float = Param(12.0, 'Half Width', hint='From the middle to the front', category='Enemy')
    right: bool = Param(False, 'Starts Right', hint='Walks to the right first', category='Enemy')

    def on_create(self):
        self.way = 1 if self.right else -1
        self.alive = True

    # ── For the scripts of the single enemies ────────────────────────────────

    def play(self, name):
        if self.object.anim.animation != name:
            self.object.anim.animation = name

    def look(self):
        """The kit's enemies are drawn looking to the left."""
        self.object.pose.set_scale(-float(self.way), 1.0)

    def ray(self, from_x, from_z, to_x, to_z, layers='Default'):
        """A ray in the play row, from the feet."""
        p = self.object.pose.position
        return genie.physics.ray_cast(self.scene, p.x + from_x, -p.z - from_z, p.x + to_x, -p.z - to_z,
                                      ignore=self.object, layers=layers)

    def on_ground(self):
        return self.ray(0, 6, 0, -4).hit

    def at_wall(self):
        return self.ray(0, 8, self.way * (self.half + 4), 8).hit

    def at_edge(self):
        return not self.ray(self.way * self.half, 6, self.way * self.half, -10).hit

    def walk(self, speed):
        """One frame of walking; turns at walls and edges."""
        if self.on_ground() and (self.at_wall() or self.at_edge()):
            self.way = -self.way
        self.look()
        self.object.rigidbody.set_linear_velocity(self.way * speed, self.object.rigidbody.velocity.y)

    def hero_at(self):
        """(distance along the way it looks, height above its feet) of the hero, or None."""
        hero = level.hero
        if hero is None or not hero.alive:
            return None
        h, p = hero.object.pose.position, self.object.pose.position
        return ((h.x - p.x) * self.way, h.z - p.z)

    # ── Being stomped ────────────────────────────────────────────────────────

    def stomped(self):
        """The hero landed on it."""
        self.die()

    def die(self):
        if not self.alive:
            return
        self.alive = False
        genie.publish('enemy_stomped')
        body = self.object.rigidbody
        body.collides_with = 'None'
        body.set_linear_velocity(self.way * -20, -140)      # drops out of the picture
        self.play('hit')
        self.start(self.leave())

    def leave(self):
        yield genie.wait_seconds(1.5)
        genie.scene.destroy(self.object)
