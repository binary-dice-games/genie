"""The result window: who won and why, a short animation, and the rematch."""
import genie
from genie import Behaviour
import scripts.billiards.table as table

# What the loser (L) or the winner (W) did.
REASONS = {
    'eight': 'W pocketed the 8 in the called pocket',
    'early': 'L pocketed the 8 too early',
    'foul': 'L pocketed the 8 with a foul',
    'pocket': 'L pocketed the 8 in another pocket than called',
    'conceded': 'L conceded',
}


class Result(Behaviour):
    def on_start(self):
        self.subscribe('game_over', lambda e: self.start(self.show(e['params']['winner'], e['params']['reason'])))
        self.subscribe('new_game', lambda e: genie.ui.close(self.object))

    def show(self, winner, reason):
        yield genie.wait_seconds(1.0)       # a last look at the table
        players = ('Player 1', 'Player 2')
        shots = table.game.shots
        genie.scene.find('ResultTitle').text.text = players[winner] + ' wins'
        genie.scene.find('ResultReason').text.text = \
            REASONS[reason].replace('W ', players[winner] + ' ').replace('L ', players[1 - winner] + ' ')
        genie.scene.find('ResultShots').text.text = 'after ' + str(shots) + (' shot' if shots == 1 else ' shots')
        genie.ui.open(genie.scene.find('ResultPanel'))
        # The way of the ball is three times around it: it ends as it begins.
        ball = genie.scene.find('ResultBall')
        ball.pose.set_position(-980.0, -66.0)
        genie.send(ball, 'roll', 8)
        yield genie.wait_frames(2)
        genie.scene.find('ResultStage').animation.play('win')
        genie.publish('result_shown')
