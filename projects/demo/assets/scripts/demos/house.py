"""Cull volumes demo (spec/67_cull_volumes): the roof goes while the hero is
in the house, and Toggle (T) shows only the room the hero is in."""
import genie
from genie import Behaviour, Param
from scripts.common.demo import Buttons


class Roof(Behaviour):
    """On the house's trigger, which also holds the volume over its roof."""

    def on_enter(self, other):
        if other.has_tag('player'):
            self.object.cull_volume.enabled = True

    def on_exit(self, other):
        if other.has_tag('player'):
            self.object.cull_volume.enabled = False


class Rooms(Behaviour):
    """Each room has two Include volumes: 'West' holds its floor and what
    stands on it, 'WestWalls' the walls around it, whose cells lie outside."""
    rooms: str = Param('West East', 'Rooms', hint='Names of the rooms, separated by spaces.')
    only_room: bool = Param(False, 'Only The Room', hint='Show nothing but the room the hero is in.')

    def on_start(self):
        self.buttons = Buttons('Toggle')

    def on_tick(self, dt):
        if self.buttons.pressed('Toggle'):
            self.only_room = not self.only_room
        p = genie.scene.find('Hero').pose.position
        # One script switches both rooms in the same tick: with equal fade
        # times, what lies outside both never shows in between.
        for name in self.rooms.split(' '):
            room = genie.scene.find(name).cull_volume
            shown = self.only_room and room.contains(x=p.x, y=p.y, z=0)
            room.enabled = shown
            genie.scene.find(name + 'Walls').cull_volume.enabled = shown
