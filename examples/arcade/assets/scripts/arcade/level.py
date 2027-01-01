"""One level: the keys of the party, who is still in it, and how it ends."""
import genie
from genie import Behaviour, Param
import scripts.arcade.run as run


class Level(Behaviour):
    next: str = Param('scenes/party.scene', 'Next Level', hint='The scene its stairs lead to')
    pause: float = Param(2.0, hint='Seconds between its end and the next level')

    unhurt: bool = Param(False, 'Nobody Is Hurt', hint='On: heroes lose no health, to try a level')

    def on_create(self):
        run.unhurt = self.unhurt
        self.keys = 0
        self.unlocked = []          # the doors that took one
        self.below = 0              # so many heroes took the stairs
        self.over = False
        self.subscribe('picked_up', self.on_picked_up)
        self.subscribe('hero_below', self.on_below)
        self.subscribe('hero_down', lambda e: self.count())

    def on_start(self):
        genie.nav.bake_async(self.scene)
        self.tell_keys()

    # ── Keys ─────────────────────────────────────────────────────────────────

    def tell_keys(self):
        genie.publish('keys_changed', keys=self.keys)

    def on_picked_up(self, event):
        if event['params']['kind'] == 'key':
            self.keys += 1
            self.tell_keys()

    def unlock(self, door):
        """Said by a door a hero touches."""
        if self.keys > 0 and door.id not in self.unlocked:     # two heroes may touch it at once
            self.keys -= 1
            self.unlocked.append(door.id)
            genie.send(door, 'swing')
            self.tell_keys()

    # ── The end ──────────────────────────────────────────────────────────────

    def on_below(self, event):
        self.below += 1
        self.count()

    def count(self):
        """The level ends when no living hero is left in it."""
        if self.over or genie.scene.find_by_tag('hero'):
            return
        self.over = True
        if self.below:
            self.start(self.leave('LEVEL DONE', self.next))
        else:
            self.start(self.leave('GAME OVER', run.FIRST))

    def leave(self, text, scene):
        genie.publish('message', text=text)
        yield genie.wait_seconds(self.pause)
        if self.below:
            run.next_level()
        else:
            run.again()
        genie.scene.load(scene)
