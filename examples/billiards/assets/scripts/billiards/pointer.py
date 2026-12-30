"""The mouse cursor: an arrow, and a hand over what can be clicked or dragged.
Buttons report themselves (button.py); what lies on the table is looked up here."""
import genie
from genie import Behaviour, vec2
import scripts.billiards.table as table

over = []           # ids of the buttons under the mouse


def enter(thing):
    if thing.id not in over:
        over.append(thing.id)


def leave(thing):
    if thing.id in over:
        over.remove(thing.id)


def place():
    """The point of the table under the mouse, or None."""
    at = genie.camera.pointer_world()
    return vec2(at[0], at[1]) if at else None


class Pointer(Behaviour):
    def on_create(self):
        over.clear()        # nothing of the last scene is left

    def on_table(self):
        """Is there something to use on the table under the mouse?"""
        if table.state != 'aiming' or genie.time.scale == 0 or genie.ui.is_pointer_over_ui():
            return False
        p = place()
        if p is None:
            return False
        return table.tool_at(p) is not None or (table.game.on_the_eight() and table.pocket_at(p) not in (None, table.called))

    def on_tick(self, dt):
        hand = over or (self.object.name == 'Match' and self.on_table())
        genie.cursor.set('cursors/hand.cursor' if hand else 'cursors/arrow.cursor')
