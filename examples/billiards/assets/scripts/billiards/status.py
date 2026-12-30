"""The line under the trays: whose shot it is, and what they must do."""
import genie
from genie import Behaviour
import scripts.billiards.table as table

HAND = {'head': 'place the cue ball behind the line', 'anywhere': 'ball in hand, place it anywhere'}


class Status(Behaviour):
    def on_start(self):
        self.shown = None

    def on_late_tick(self, dt):
        text = self.words()
        if text != self.shown:
            self.shown = text
            self.object.text.text = text

    def words(self):
        game = table.game
        if table.state == 'over':
            return 'Player ' + str(game.winner + 1) + ' wins'
        who = 'Player ' + str(game.player + 1) + ': '
        if table.state == 'placing':
            return who + HAND[table.hand]
        if game.phase == 'break':
            return who + 'break'
        if game.phase == 'open':
            return who + 'open table, any ball but the 8'
        if not game.on_the_eight():
            return who + game.groups[game.player]
        if table.called is None and table.state in ('aiming', 'pulling'):
            return who + 'the 8 is left, click the pocket for it'
        return who + 'the 8 into the marked pocket'
