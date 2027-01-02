"""One level: the torch and the keys of the party, points, who is still in it, and how it ends."""
import math
import genie
from genie import Behaviour, Param
import scripts.arcade.data as data
import scripts.arcade.run as run

OPENING = 2.0                       # seconds the title of a level stays


class Level(Behaviour):
    title: str = Param('', hint='Shown on black while the level begins; empty: it begins at once')
    next: str = Param('scenes/party.scene', 'Next Level', hint='The scene its stairs lead to; empty: the run is won')
    more: float = Param(60.0, 'Torch For Finishing', hint='Seconds the torch burns longer after this level')
    burns: bool = Param(True, 'Torch Burns', hint='Off: no end and no dimming, to try a level')
    starts: float = Param(0.0, 'Torch At Start', hint='Seconds, to try a level; 0: what the last level left')
    unhurt: bool = Param(False, 'Nobody Is Hurt', hint='On: heroes lose no health, to try a level')

    def on_create(self):
        run.unhurt = self.unhurt
        if self.starts > 0:
            run.torch = self.starts
        self.told = 0               # the seconds last told
        self.opening = OPENING if self.title else 0.0
        self.keys = 0
        self.unlocked = []          # the doors that took one
        self.below = 0              # so many heroes took the stairs
        self.over = False
        self.subscribe('picked_up', self.on_picked_up)
        self.subscribe('hero_below', self.on_below)
        self.subscribe('hero_down', lambda e: self.count())
        self.subscribe('give_up', lambda e: self.give_up())
        self.subscribe('result_seen', self.on_result_seen)

    def on_param_changed(self, name):       # in the Inspector, while the game runs
        run.unhurt = self.unhurt

    def on_start(self):
        genie.nav.bake_async(self.scene)
        self.tell_keys()
        self.tell_time()
        if self.title:
            genie.publish('level_begins', title=self.title, seconds=OPENING)

    def on_tick(self, dt):
        if self.opening > 0:        # the torch waits for the light to come
            self.opening -= dt
            return
        if self.over or not self.burns or not genie.scene.find_by_tag('hero'):
            return
        run.torch = max(0.0, run.torch - dt)
        self.tell_time()
        if run.torch == 0:
            self.over = True
            genie.publish('torches_out')
            self.leave('THE TORCH IS DEAD', False)

    # ── Torch, points and keys ─────────────────────────────────────────────────────────────────

    def tell_time(self):
        seconds = math.ceil(run.torch)
        if seconds != self.told:
            self.told = seconds
            genie.publish('time_changed', seconds=seconds)

    def tell_keys(self):
        genie.publish('keys_changed', keys=self.keys)

    def on_picked_up(self, event):
        what = event['params']
        if what['kind'] == 'key':
            self.keys += 1
            self.tell_keys()
        elif what['kind'] == 'map':
            self.show_all()
        elif what['kind'] == 'spare-torch' and not self.over:
            run.torch += data.TORCH['spare']
            self.tell_time()
        if what['points'] > 0:
            player = run.players[what['player']]
            player['points'] += what['points']
            genie.publish('points_changed', player=what['player'], points=player['points'])

    def show_all(self):
        """The whole level is remembered, as if somebody had seen it."""
        level = genie.scene.find('Map')
        west, north, east, south = level.get_component('TilemapComponent').bounds()
        cells = []
        for y in range(north, south + 1):
            for x in range(west, east + 1):
                cells += [x, y]
        genie.vision.reveal(level, cells)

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
            self.leave('LEVEL DONE' if self.next else 'YOU DID IT', True)
        else:
            self.leave('GAME OVER', False)

    def leave(self, text, won):
        """Shows the result, which tells when the players have seen it."""
        self.goes_on = won and self.next != ''
        genie.publish('level_result', text=text, more=self.more if self.goes_on else 0.0, last=not self.goes_on,
                      won=won, counts=self.title != '')

    def on_result_seen(self, event):
        if self.goes_on:
            run.next_level(self.more)
            if self.title:          # a level that is only for trying is not kept
                run.save(self.next)
            genie.scene.load(self.next)
        else:
            if self.title:
                run.over()
            genie.scene.load(run.MENU)

    def give_up(self):
        if not self.over:
            self.over = True
            self.leave('GAME OVER', False)
