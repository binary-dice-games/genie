"""A ball on the table. Box2D moves it; cloth.py turns it and slows it down while it
slides. The number is in the object's name: "Ball 0" is the cue ball."""
import genie
from genie import vec2
import scripts.billiards.cloth as cloth
import scripts.billiards.table as table
from scripts.billiards.ball_skin import BallSkin

FALL = 0.3                          # seconds a ball needs to fall


class Ball(BallSkin):
    def on_create(self):
        super().on_create()
        self.number = int(self.object.name.split(' ')[1])
        self.body = self.object.rigidbody
        self.voice = self.object.get_component('AudioSourceComponent')
        self.spin = cloth.STILL
        self.rolling = True         # the spin fits the speed
        self.struck = None          # (speed, spin) from the cue, for the next frame
        self.rubs = []              # cushions touched since the last frame
        self.moved = None           # where it was just put
        self.gone = False           # in a pocket
        self.shadow = None
        self.fall = None            # (from x, from y, pocket x, pocket y, seconds)
        table.balls[self.number] = self

    def on_start(self):
        super().on_start()
        self.shadow = genie.scene.instantiate('prefabs/shadow.prefab', at=self.place(), layer='Shadows')

    def on_destroy(self):
        if table.balls.get(self.number) == self:
            del table.balls[self.number]

    # -- What others ask of it ------------------------------------------------

    def place(self):
        return self.moved if self.moved is not None else self.object.pose.position.xy

    def resting(self):
        if self.fall or self.struck:
            return False
        v = self.body.velocity
        return self.gone or self.rolling and v.x == 0 and v.y == 0

    def strike(self, v, spin):
        """The cue hits it."""
        self.struck = (v, spin)

    def put(self, x, y):
        """Stands here, at rest; also after it was in a pocket."""
        self.body.teleport(x, y)
        self.body.set_linear_velocity(0.0, 0.0)
        self.object.pose.set_position(x, y)     # where the body begins, if there is none yet
        self.moved = vec2(x, y)
        self.spin, self.rolling, self.struck, self.rubs = cloth.STILL, True, None, []
        self.gone, self.fall = False, None
        self.look(1.0)

    def drop(self, pocket):
        """Falls into this pocket."""
        here = self.object.pose.position.xy
        self.gone, self.rubs = True, []
        self.fall = (here.x, here.y, pocket[0], pocket[1], 0.0)

    # -------------------------------------------------------------------------

    def look(self, size):
        """1 is on the table, 0 deep in a pocket."""
        self.sprite.width = self.sprite.height = 2 * table.BALL * (0.5 + 0.5 * size)
        self.sprite.shader_params.dim = [1.0 - size]
        if self.shadow:
            size = 1.0 if size == 1 else 0.0
            self.shadow.pose.set_scale(size, size)

    def sound(self, name, volume):
        self.voice.sound_name = 'audio/sfx/' + name + '.wav'
        self.voice.volume = volume
        self.voice.play()

    def on_contact(self, contact):
        if self.gone:
            return
        speed = contact['speed']
        if contact['other'].has_tag('cushion'):
            self.rubs.append((contact['normal'], speed, contact['point']))
            if table.shot:
                table.shot.cushion(self.number)
            if speed > 4:
                self.sound('cushion', min(1.0, 0.05 + speed / 200))
            return
        other = table.ball_of(contact['other'])
        if other is None or other.gone:
            return
        if self.number == 0 and table.shot:
            table.shot.hit(other.number)
        if self.number < other.number and speed > 2:    # one of the two is enough
            self.sound('ball', min(1.0, 0.04 + speed / 220))

    def on_tick(self, dt):
        if dt <= 0:
            return
        if self.gone:
            self.sink(dt)
            return
        if self.struck:
            # The speed for this frame is that of its middle, as in the preview. Box2D
            # takes off the rolling friction, so only the rest counts here.
            v, self.spin, self.rolling = cloth.step(self.struck[0], self.struck[1], False, dt / 2)
            self.struck = None
            self.body.set_linear_velocity(v[0], v[1])
            return
        now = self.body.velocity
        if self.rolling and now.x == 0 and now.y == 0:
            self.spin = (0.0, 0.0, self.spin[2])
        v = (now.x, now.y)
        if self.rubs:
            v = self.rub(v)
        v, self.spin, self.rolling = cloth.step(v, self.spin, self.rolling, dt)
        if v[0] != now.x or v[1] != now.y:
            self.body.set_linear_velocity(v[0], v[1])

    def rub(self, v):
        """The spin meets the cushions touched in the last frame. The ball moved on without
        that since then, so it is also put where it would be by now."""
        x, y = 0.0, 0.0
        here = self.place()
        for normal, speed, point in self.rubs:
            old = v
            v, self.spin = cloth.cushion(v, self.spin, (normal.x, normal.y), speed)
            away = v[0] * normal.x + v[1] * normal.y
            gap = (here.x - point.x) * normal.x + (here.y - point.y) * normal.y - table.BALL
            if away > 1 and gap > 0:
                since = min(1 / 30, gap / away)
                x, y = x + (v[0] - old[0]) * since, y + (v[1] - old[1]) * since
        self.rubs = []
        if x or y:
            self.body.teleport(here.x + x, here.y + y)
        return v

    def sink(self, dt):
        if not self.fall:
            return
        x, y, to_x, to_y, time = self.fall
        time = min(FALL, time + dt)
        t = time / FALL
        self.body.set_linear_velocity(0.0, 0.0)
        self.body.teleport(x + (to_x - x) * t, y + (to_y - y) * t)
        self.look(1.0 - t)
        self.fall = (x, y, to_x, to_y, time)
        if t == 1:                          # it waits far away from the table
            self.body.teleport(self.number * 6.0, 200.0)
            self.fall, self.spin = None, cloth.STILL

    def spinning(self, dt):
        return self.spin

    def on_late_tick(self, dt):
        self.moved = None
        super().on_late_tick(dt)
        if not self.gone:
            at = self.object.pose.position.xy
            self.shadow.pose.set_position(at.x + 0.7, at.y + 0.9)
