"""Puts the balls where a test wants them. play.py adds this script to its own copy of the
game, never to the project, and writes the name of the test in place of SITUATION."""
import math
import genie
from genie import Behaviour
import scripts.billiards.pointer as pointer
import scripts.billiards.preview as preview
import scripts.billiards.table as table
from scripts.billiards.rules import SOLIDS, STRIPES

NAME = 'SITUATION'


class Setup(Behaviour):
    def on_start(self):
        self.start(getattr(self, NAME)())

    def mouse_away(self):
        """Until the mouse is over the spin at the right, where it does not aim."""
        while pointer.place() is None or table.tool_at(pointer.place()) != 'spot':
            yield genie.next_frame()

    def on_the_table(self, places, cue, down):
        """Only these balls are left; the first player has the solids."""
        for number, ball in table.balls.items():
            if number and number not in places and not ball.gone:
                ball.drop((ball.number * 6.0, 200.0))
        for number, place in places.items():
            table.balls[number].put(place[0], place[1])
        table.balls[0].put(cue[0], cue[1])
        game = table.game
        game.phase, game.groups, game.down = 'groups', [SOLIDS, STRIPES], down
        table.state, table.hand = 'aiming', None
        genie.publish('turn_changed')

    def win(self):
        """One shot ends the game: the 8 lies near the pocket at the bottom right."""
        yield genie.wait_seconds(0.5)
        self.on_the_table({8: (60, 24), 9: (-60, -20)}, (40, 14), [1, 2, 3, 4, 5, 6, 7, 10, 11, 12, 13, 14, 15])

    def lose(self):
        """The same, but a solid ball is left."""
        yield genie.wait_seconds(0.5)
        self.on_the_table({8: (60, 24), 1: (-60, -20)}, (40, 14), [2, 3, 4, 5, 6, 7, 9, 10, 11, 12, 13, 14, 15])

    def fouls(self):
        yield genie.wait_seconds(0.5)
        self.on_the_table({1: (0, 20), 9: (-60, -20), 8: (-60, 20)}, (50, 14), [])

    def preview(self):
        """Shoots and compares the way of the ball hit with the line shown before."""
        yield from self.mouse_away()
        player = genie.scene.find('Match')
        for pull, off, limit in ((0.35, 0.25, 1.0), (0.35, 0.8, 1.0), (0.65, 0.5, 1.0), (0.8, 0.25, 1.0), (1.0, 0.5, 2.0),
                                 (1.0, 0.8, 2.0)):
            self.on_the_table({1: (10, -5), 8: (-60, 30)}, (-40, 10), [])
            yield genie.wait_frames(3)
            dx, dy = 50.0, -15.0
            angle = math.atan2(dy, dx) + math.asin(off * 4 / math.sqrt(dx * dx + dy * dy))
            table.aim, table.pull, table.state = (math.cos(angle), math.sin(angle)), pull, 'aiming'
            yield genie.wait_frames(3)
            wanted = preview.hits
            genie.send(player, 'play')
            ball, waited = table.balls[1], 0
            while ball.body.velocity.x == 0 and waited < 200:
                yield genie.next_frame()
                waited += 1
            v = ball.body.velocity
            error = 99.0
            if wanted and wanted[0] == 1:
                error = abs(math.degrees(math.atan2(v.y, v.x) - math.atan2(wanted[1][1], wanted[1][0])))
            print('# preview' if error <= limit else '# preview WRONG', pull, off, 'degrees', round(error, 2))
            table.game.winner, table.shot, table.state = 0, None, 'over'
        print('# done')

    def breaks(self):
        """Full breaks: no ball may leave the table, and all come to rest."""
        player = genie.scene.find('Match')
        yield from self.mouse_away()
        for i in range(5):
            yield genie.wait_seconds(0.3)
            table.balls[0].put(table.HEAD, 0.0)
            yield genie.wait_frames(3)
            table.aim, table.pull = (1.0, 0.004 * (i - 2)), 1.0
            genie.send(player, 'play')
            yield genie.wait_frames(5)
            waited = 0
            while not table.resting() and waited < 1500:
                yield genie.next_frame()
                waited += 1
            lost, moved = [], 0
            for number, ball in table.balls.items():
                p = ball.place()
                if ball.gone or p.x < table.FOOT - 3:
                    moved += 1
                if not ball.gone and (abs(p.x) > table.HALF[0] or abs(p.y) > table.HALF[1]):
                    lost.append(number)
            print('# break' if not lost and waited < 1500 and moved > 3 else '# break WRONG', i, 'lost', lost, 'left the rack', moved, 'frames', waited)
            table.game.winner, table.shot, table.state = 0, None, 'over'
            genie.publish('clicked_Rematch')
        print('# done')
