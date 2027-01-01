"""The hero: runs, jumps, jumps again in the air, stomps enemies and gets hurt.

Physics moves the body; this script sets its speed. In a side view speeds are (x, -height):
a jump is a negative y. Only on_tick sets the speed while the hero runs; launch() waits for it.
"""
import genie
from genie import Behaviour, Param
import scripts.platformer.level as level


class Hero(Behaviour):
    speed: float = Param(120.0, 'Running Speed', hint='Units a second; a tile is 16', category='Moving')
    ground_time: float = Param(0.1, hint='Seconds to full speed on the ground', category='Moving')
    air_time: float = Param(0.2, hint='Seconds to full speed in the air', category='Moving')
    jump: float = Param(286.0, 'Jump Speed', hint='286 is 4.25 tiles high', category='Jumping')
    second: float = Param(250.0, 'Second Jump Speed', hint='In the air; 250 is 3.25 tiles high', category='Jumping')
    cut: float = Param(0.45, hint='Part of the speed that is kept when the button is released', category='Jumping')
    fall: float = Param(320.0, 'Fastest Fall', category='Jumping')
    late: float = Param(0.1, 'Late Jump', hint='Seconds after leaving an edge', category='Jumping')
    early: float = Param(0.1, 'Early Jump', hint='Seconds before landing', category='Jumping')
    bounce: float = Param(200.0, hint='Speed after stomping an enemy: 2 tiles', category='Jumping')
    safe_time: float = Param(1.5, hint='Seconds without harm after coming back', category='Hurt')

    def on_create(self):
        level.hero = self
        self.alive = True
        self.safe = 0.0             # seconds left without harm
        self.since_ground = 9.0
        self.since_press = 9.0
        self.rising = False         # by a jump that can still be cut short
        self.second_left = False    # the jump in the air: one until it lands, stomps or is thrown up
        self.rolling = False        # in the second jump
        self.on_ground = False
        self.released = False       # the jump button, since it was pressed
        self.kick = 0.0             # speed to be thrown up with in the next frame

    def on_start(self):
        p = self.object.pose.position
        if level.now.checkpoint is None:
            level.now.checkpoint = (p.x, p.z)
        self.subscribe('hero_jump', self.on_jump_button)

    # ── Moving ───────────────────────────────────────────────────────────────

    def on_jump_button(self, event):
        if event['params']['pressed']:
            self.since_press = 0.0
            self.released = False
        else:
            self.released = True

    def find_ground(self, below=0.0):
        """Whether something to stand on is right below the feet, or that far @p below."""
        p = self.object.pose.position
        hit = genie.physics.circle_cast(self.scene, p.x, -p.z - 10, p.x, -p.z - 4 + below, 6, ignore=self.object,
                                        layers='Default')
        return hit.hit and hit.normal_y < -0.5

    def on_tick(self, dt):
        if not self.alive or dt == 0:
            return
        if self.safe > 0:
            self.stay_safe(dt)
        body = self.object.rigidbody
        v = body.velocity
        ground = self.find_ground() and v.y > -20
        if ground and not self.on_ground and self.since_ground > 0.15:
            genie.publish('hero_landed')
            self.dust()
        self.on_ground = ground
        self.since_ground = 0.0 if ground else self.since_ground + dt
        if ground:
            self.second_left = True
        if v.y >= 0:
            self.rising = self.rolling = False

        move = 0.0 if level.now.over else genie.input.action_value('Move')
        change = self.speed * dt / (self.ground_time if ground else self.air_time)
        x = genie.move_towards(v.x, move * self.speed, change)
        y = min(v.y, self.fall)
        pressed = self.since_press < self.early and not level.now.over
        if pressed and self.since_ground < self.late:
            y = self.jump_off(self.jump)
        elif self.kick:
            y = -self.kick
            self.rising = self.rolling = False
            self.second_left = True
            self.since_ground = 9.0
        elif pressed and self.second_left and not self.about_to_land(v.y):
            y = self.jump_off(self.second)
            self.second_left = False
            self.rolling = True
        elif self.released and self.rising:
            y *= self.cut
            self.rising = False
        self.kick = 0.0
        self.since_press += dt              # after its use: a press counts in the longest frame
        body.set_linear_velocity(x, y)
        self.show(move, x, y)
        if self.object.pose.position.z < -40:
            self.hurt()

    def jump_off(self, speed):
        """Starts a jump; returns the speed down."""
        self.since_press = self.since_ground = 9.0
        self.rising = True
        genie.publish('hero_jumped')
        self.dust()
        return -speed

    def about_to_land(self, falling):
        """Too low for a second jump: the button waits for the ground, for a full one."""
        return falling > 0 and self.find_ground(falling * self.early)

    def show(self, move, x, y):
        if move:
            self.object.pose.set_scale(1.0 if move > 0 else -1.0, 1.0)
        if self.since_ground < 0.06:
            name = 'run' if abs(x) > 10 else 'idle'
        elif self.rolling:
            name = 'roll'
        else:
            name = 'jump' if y < 0 else 'fall'
        if self.object.anim.animation != name:
            self.object.anim.animation = name

    def dust(self):
        p = self.object.pose.position
        genie.scene.instantiate('prefabs/dust.prefab', layer='World').pose.set_position(p.x, p.y + 1, p.z + 1)

    def launch(self, speed):
        """Thrown up, by a spring or an enemy; the button does not cut this short."""
        self.kick = speed

    # ── Enemies ──────────────────────────────────────────────────────────────

    def on_contact(self, contact):
        other = contact['other']
        if not self.alive or not other.has_tag('enemy'):
            return
        if contact['normal'].y < -0.5:      # the enemy's top: we came from above
            held = genie.input.action_pressed('Jump')
            self.launch(self.jump if held else self.bounce)
            genie.send(other, 'stomped')
        else:
            self.hurt()

    # ── Getting hurt ─────────────────────────────────────────────────────────

    def hurt(self):
        """Something harmful touched the hero."""
        if not self.alive or self.safe > 0 and self.object.pose.position.z > -40 or level.now.over:
            return
        self.alive = self.rolling = False
        genie.publish('hero_hurt')
        body = self.object.rigidbody
        body.collides_with = 'None'
        body.gravity_scale = 0.0
        body.set_linear_velocity(0, 0)
        self.object.anim.animation = 'hit'
        self.start(self.come_back())

    def come_back(self):
        yield genie.wait_seconds(0.35)
        self.set_alpha(0.0)
        self.effect('vanish')
        yield genie.wait_seconds(0.5)
        if not level.now.lose_life():
            return
        x, z = level.now.checkpoint
        body = self.object.rigidbody
        body.teleport(x, -z - 1)
        body.set_linear_velocity(0, 0)
        yield genie.wait_seconds(0.3)       # the camera follows
        self.effect('appear')
        yield genie.wait_seconds(0.35)
        body.gravity_scale = 1.0
        body.collides_with = 'Default'      # through enemies while the hero flashes
        self.set_alpha(1.0)
        self.object.anim.animation = 'idle'
        self.safe = self.safe_time
        self.alive = True

    def stay_safe(self, dt):
        self.safe -= dt
        self.set_alpha(1.0 if self.safe <= 0 or int(self.safe * 12) % 2 else 0.35)
        if self.safe <= 0:
            self.object.rigidbody.collides_with = ''

    def set_alpha(self, alpha):
        self.object.get_component('SpriteComponent').color = [1.0, 1.0, 1.0, alpha]

    def effect(self, animation):
        p = self.object.pose.position
        ring = genie.scene.instantiate('prefabs/ring.prefab', layer='World')
        ring.pose.set_position(p.x, p.y + 1, p.z + 14)
        ring.anim.animation = animation
