"""Multiplayer demo (spec/39_networking): the host spawns an avatar for
every player, each player moves their own, and a key picked up by anyone
opens a host-authority door for everybody.

Run two apps:  genie --scene=scenes/multiplayer.scene --net_host
               genie --scene=scenes/multiplayer.scene --net_connect=127.0.0.1
Offline the scene plays alone with the same scripts."""
import genie
from genie import Behaviour, OwnerBehaviour, ServerBehaviour, NetVar, Param, vec2

# Where each peer's avatar appears (peer 1 = the host).
SPAWNS = [(-170.0, 40.0), (-120.0, 40.0), (-170.0, 90.0), (-120.0, 90.0)]


class Game(ServerBehaviour):
    """Host only: one Owner-authority avatar per peer. An avatar is
    destroyed with its owner's connection (NetworkComponent
    on_owner_leave = Destroy)."""

    def on_create(self):
        self.subscribe('peer_joined', self.on_join)

    def on_start(self):
        self.spawn_avatar(genie.multiplayer.local_peer)

    def on_join(self, event):
        self.spawn_avatar(event['params']['peer'])

    def spawn_avatar(self, peer):
        x, y = SPAWNS[(peer - 1) % len(SPAWNS)]
        # World is the YSort layer; without `layer` the avatar would land in
        # the first one (Ground, which orders by depth: all avatars tie).
        genie.scene.instantiate('prefabs/avatar.prefab', at=vec2(x, y), name='Avatar' + str(peer),
                                layer='World', owner=peer)


class Avatar(OwnerBehaviour):
    """Owner only: walk from the Move action. The pose and the animation
    name replicate by themselves (the owner is their authority)."""
    speed: float = Param(90.0, 'Walk Speed', hint='World units per second.', range=(0, 500))

    def on_start(self):
        self.facing = 'down'

    def on_tick(self, dt):
        v = genie.input.action_value2d('Move')
        x, y = v.x, v.y
        moving = abs(x) > 0.01 or abs(y) > 0.01
        if moving:
            if abs(x) > abs(y):
                self.facing = 'right' if x > 0 else 'left'
            else:
                self.facing = 'down' if y > 0 else 'up'
            n = (x * x + y * y) ** 0.5
            x, y = x / n * self.speed, y / n * self.speed
        else:
            x, y = 0.0, 0.0
        body = self.object.get_component('RigidbodyComponent')
        if body:
            body.set_linear_velocity(x=x, y=y)
        name = ('walk-' if moving else 'idle-') + self.facing
        if self.object.anim.animation != name:
            self.object.anim.animation = name


class Key(ServerBehaviour):
    """Host only: the first player to touch the key opens the door."""
    door: str = Param('Door', 'Door Object', hint='Name of the door this key opens.')

    def on_enter(self, other):
        if other.has_tag('player'):
            self.take()

    def take(self):
        d = genie.scene.find(self.door)
        if d:
            d.net.is_open = True
        genie.scene.destroy(self.object)


class Door(Behaviour):
    """Every app: the host (the door's authority) opens it; every app
    shows the message, also to players joining late."""
    is_open: bool = NetVar(False)

    def on_start(self):
        self.shown = False

    def on_tick(self, dt):
        if self.net.is_open == self.shown:
            return
        self.shown = self.net.is_open
        if self.is_authority:
            # The animation and the removed collider replicate.
            self.object.anim.animation = 'open'
            self.object.anim.playing = True
            if self.object.get_component('RigidbodyComponent'):
                self.object.remove_component('RigidbodyComponent')
        status = genie.scene.find('Status')
        if status:
            status.text.text = 'The door is open.'


class Hud(Behaviour):
    """Every app: who am I, and how many players."""

    def on_tick(self, dt):
        mp = genie.multiplayer
        if not mp.active:
            line = 'Offline. Start with --net_host, join with --net_connect=<address>'
        elif not mp.is_host and mp.local_peer == 0:
            line = 'Joining...'
        else:
            who = 'Host' if mp.is_host else 'Player ' + str(mp.local_peer)
            line = who + ' - ' + str(len(mp.peers())) + ' players'
        info = genie.scene.find('NetInfo')
        if info and info.text.text != line:
            info.text.text = line
