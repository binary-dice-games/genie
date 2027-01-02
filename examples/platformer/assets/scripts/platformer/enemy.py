"""What all enemies share: they walk to and fro on their route and can be stomped.
walker.py, hopper.py and the others add what is special.

The route is the line of the *Path Follower*, from where the enemy stands to where it turns: drag
its end in the Scene view. *Playing* is off, for the script and gravity move the enemy."""
import genie
from genie import Behaviour, Param
import scripts.platformer.level as level


class Enemy(Behaviour):
    speed: float = Param(30.0, hint='Walking speed, units a second', category='Enemy')
    half: float = Param(12.0, 'Half Width', hint='From the middle to the front', category='Enemy')

    def on_create(self):
        self.way = -1               # to the left; 1 is to the right
        self.alive = True
        self.route = None           # (left end, right end)
        self.last_x = 0.0
        self.stopped = 0.0          # seconds without getting on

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

    def find_route(self):
        """Once, before it turns: the line turns with the object."""
        path = self.object.path
        ends = path.shape_point(0.0).x, path.shape_point(path.shape_length()).x
        self.route = (min(ends), max(ends))

    def walk(self, speed):
        """One frame of walking; turns at the ends of the route, and where something is in the way."""
        if self.route is None:
            self.find_route()
        x = self.object.pose.position.x
        self.stopped = self.stopped + genie.time.dt if abs(x - self.last_x) < 0.01 else 0.0
        self.last_x = x
        if x <= self.route[0]:
            self.way = 1
        elif x >= self.route[1]:
            self.way = -1
        elif self.stopped > 0.3:
            self.way = -self.way
            self.stopped = 0.0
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
