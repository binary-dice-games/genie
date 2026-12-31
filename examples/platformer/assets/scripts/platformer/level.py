"""The rules of a level: coins, stars, lives, checkpoint, winning and losing.
Only this script changes them; the interface and the sounds listen to its events.

Other scripts reach it with `level.now`, and the hero with `level.hero`.
"""
import genie
from genie import Behaviour, Param
import scripts.platformer.progress as progress

COINS_FOR_A_LIFE = 100
now = None                  # the Level of the scene that is played
hero = None                 # the Hero, who puts itself here


class Level(Behaviour):
    number: int = Param(1, 'Level Number', hint='1 to 9')
    lives: int = Param(3, hint='Lives at the beginning')
    width: float = Param(2048.0, hint='Length of the level in units; the camera stays inside')

    def on_create(self):
        global now
        now = self
        genie.time.scale = 1.0
        self.coins = 0
        self.stars = 0
        self.checkpoint = None      # (x, height) where the hero comes back
        self.over = False

    def on_start(self):
        genie.publish('level_started', number=self.number, lives=self.lives)

    def add_coins(self, count):
        before = self.coins // COINS_FOR_A_LIFE
        self.coins += count
        genie.publish('coins_changed', coins=self.coins)
        if self.coins // COINS_FOR_A_LIFE > before:
            self.lives += 1
            genie.publish('lives_changed', lives=self.lives)

    def add_star(self):
        self.stars += 1
        genie.publish('star_found', stars=self.stars)

    def lose_life(self):
        """Returns whether the hero may come back."""
        self.lives -= 1
        genie.publish('lives_changed', lives=self.lives)
        if self.lives > 0:
            return True
        self.over = True
        self.start(self.end('game_over', 1.0))
        return False

    def finish(self):
        if self.over:
            return
        self.over = True
        progress.keep(self.number, self.stars, self.coins)
        genie.publish('goal_reached')
        self.start(self.end('level_done', 1.8))

    def end(self, event, after):
        yield genie.wait_seconds(after)
        genie.publish(event, number=self.number, coins=self.coins, stars=self.stars)
