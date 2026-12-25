"""Saving & loading demo (spec/43_persistence): the hero picks up gems
(a "Dynamic" subtree of the level), the gem count lives in the global tree
(it survives leaving the level), F5/K quick-saves the level's dynamic
objects, the hero and the global tree, F9/L loads them back, T starts a new
game."""
import genie
from genie import Behaviour, Param, Saved
from scripts.common.demo import Buttons

SLOT = 'quick'
_gems = 0  # the purse's count, shared with SaveDemo (same module)


def show(name, text):
    t = genie.scene.find(name)
    if t:
        t.text.text = text


def purse():
    """The global Purse object, created on first use."""
    p = genie.globals.find('Purse')
    if p is None:
        p = genie.globals.instantiate('prefabs/purse.prefab', name='Purse')
    return p


class Purse(Behaviour):
    """In the global tree: ticks in every level and is part of every save."""
    gems: int = Saved(0)

    def add(self, count=1):
        self.gems += count

    def on_tick(self, dt):
        global _gems
        if self.object.name != 'Purse':
            return  # the prefab's template, parked in the level file
        _gems = self.gems
        show('PurseText', 'Gems in purse (global tree): ' + str(self.gems))


class Gem(Behaviour):
    """Picked up when the hero walks over it: destroyed, purse + 1."""
    radius: float = Param(14.0, 'Pickup Radius', hint='World units from the hero.', range=(0, 100))

    def on_tick(self, dt):
        hero = genie.scene.find('Hero')
        if not hero:
            return
        d = hero.pose.position - self.object.pose.position
        if d.x * d.x + d.y * d.y < self.radius * self.radius:
            genie.send(purse(), 'add', 1)
            genie.scene.destroy(self.object)


class SaveDemo(Behaviour):
    """Quick save / quick load / new game keys and the status line."""

    def on_start(self):
        self.buttons = Buttons('QuickSave', 'QuickLoad', 'Toggle')
        purse()
        self.refresh_slot('')

    def refresh_slot(self, prefix):
        info = genie.save.info(SLOT) if genie.save.exists(SLOT) else None
        if info:
            meta = info['meta'] or {}
            text = 'Quick save: ' + str(meta.get('gems', 0)) + ' gems, ' + info['created']
        else:
            text = 'No quick save yet'
        show('SaveStatus', prefix + text)

    def on_tick(self, dt):
        if self.buttons.pressed('QuickSave'):
            genie.save.save(SLOT, objects=[genie.scene.find('Dynamic'), genie.scene.find('Hero')],
                            meta={'title': 'Gem meadow', 'gems': _gems})
            show('SaveStatus', 'Saving...')
        if self.buttons.pressed('QuickLoad'):
            if genie.save.exists(SLOT):
                genie.save.load(SLOT)
                show('SaveStatus', 'Loading...')
            else:
                show('SaveStatus', 'Nothing to load: press F5 first')
        if self.buttons.pressed('Toggle'):
            genie.save.reset_globals()
            genie.scene.load('scenes/persistence.scene')

    def on_game_saved(self, slot, error):
        self.refresh_slot('Saved.  ' if error is None else 'Save failed: ' + error + '  ')

    def on_game_loaded(self, slot, error):
        self.refresh_slot('Loaded.  ' if error is None else 'Load failed: ' + error + '  ')
