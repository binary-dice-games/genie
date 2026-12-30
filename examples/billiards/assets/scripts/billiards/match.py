"""The game: sets the balls, waits until they rest, asks rules.py what follows, and
gives the table to the next player. The only script that changes the state in table.py;
aim.py and placement.py do it by calling its methods. The others listen to its events."""
import math
import random
import genie
from genie import Behaviour
import scripts.billiards.cloth as cloth
import scripts.billiards.table as table
from scripts.billiards.rules import Game, Shot

GAP = 0.1                       # between the balls of the rack
STILL_FRAMES = 10               # this long at rest ends a shot


class Match(Behaviour):
    def on_create(self):
        table.state, table.game, table.shot, table.called = 'moving', Game(), None, None
        self.breaker = 0
        self.still = 0

    def on_start(self):
        self.subscribe('clicked_Rematch', lambda e: self.rematch())
        self.subscribe('clicked_ConcedeYes', lambda e: self.concede())
        self.new_game()

    # -- Starting --------------------------------------------------------------

    def new_game(self):
        table.game = Game(self.breaker)
        self.rack()
        genie.publish('new_game')
        self.next_turn('head')

    def rematch(self):
        if table.state == 'over':
            self.breaker = 1 - self.breaker
            self.new_game()

    def rack(self):
        """The triangle: the 8 in the middle, one ball of each group in the back corners."""
        numbers = [1, 2, 3, 4, 5, 6, 7, 9, 10, 11, 12, 13, 14, 15]
        random.shuffle(numbers)
        solid = [n for n in numbers if n < 8][0]
        stripe = [n for n in numbers if n > 8][0]
        corners = [solid, stripe]
        random.shuffle(corners)
        rest = [n for n in numbers if n not in corners]
        order = rest[:4] + [8] + rest[4:9] + [corners[0]] + rest[9:] + [corners[1]]
        width = 2 * table.BALL + GAP
        for column in range(5):
            for row in range(column + 1):
                x = table.FOOT + column * width * math.sqrt(3) / 2
                table.balls[order.pop(0)].put(x, (row - column / 2) * width)

    # -- A turn ----------------------------------------------------------------

    def next_turn(self, hand):
        """`hand`: None, or where the player may place the cue ball."""
        table.shot, table.called, table.hand = None, None, hand
        table.pull = table.side = table.up = table.tilt = 0.0
        if hand:
            table.state = 'placing'
            y = 0.0
            while not table.is_free(table.HEAD, y):
                y += 1.0
            table.balls[0].put(table.HEAD, y)
        else:
            table.state = 'aiming'
        genie.publish('turn_changed')

    def placed(self):
        table.state = 'aiming'
        genie.publish('turn_changed')

    def call(self, pocket):
        """The pocket for the 8, or None to choose again."""
        table.called = pocket
        genie.publish('pocket_called')

    def play(self):
        """The cue arrives at the ball."""
        v, spin = cloth.strike(table.speed(table.pull), table.aim, table.side, table.up, table.tilt)
        table.balls[0].strike(v, spin)
        table.shot, table.state = Shot(), 'moving'
        self.still = 0
        genie.publish('shot_played', strength=table.pull)

    def on_tick(self, dt):
        if table.state != 'moving' or dt <= 0:
            return
        self.still = self.still + 1 if table.resting() else 0
        if self.still >= STILL_FRAMES:
            self.judge()

    def judge(self):
        shot, player = table.shot, table.game.player
        out = table.game.judge(shot, table.called)
        if out.foul:
            genie.publish('foul', reason=out.foul, player=player)
        if out.group:
            genie.publish('groups_decided', player=player, group=out.group)
        if out.winner is not None:
            self.finish(out)
            return
        if out.rack:
            self.rack()
        if out.spot:
            self.spot_the_eight()
        self.next_turn(out.hand)

    def spot_the_eight(self):
        x, step = table.FOOT, 0.5
        while not table.is_free(x, 0.0, 8):
            x += step
            if x > table.HALF[0] - table.BALL:
                x, step = table.FOOT, -0.5
        table.balls[8].put(x, 0.0)

    # -- The end ---------------------------------------------------------------

    def concede(self):
        if table.state in ('placing', 'aiming', 'pulling'):
            self.finish(table.game.concede())

    def finish(self, out):
        table.state, table.pull = 'over', 0.0
        table.wins[out.winner] += 1
        genie.publish('game_over', winner=out.winner, reason=out.reason)
