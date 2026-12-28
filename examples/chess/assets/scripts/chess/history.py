"""The list of moves: three columns of text that grow downwards in a scroll view."""
import genie
from genie import Behaviour, vec2
import scripts.chess.table as table

LINE = 12.0         # height of a line of the columns, in canvas units


class History(Behaviour):
    def on_start(self):
        for event in ('new_game', 'move_played', 'game_over'):
            self.subscribe(event, self.refresh)

    def refresh(self, event):
        moves = table.game.notation
        rows = (len(moves) + 1) // 2
        genie.scene.find('MoveNumbers').text.text = '\n'.join([str(i + 1) + '.' for i in range(rows)])
        genie.scene.find('WhiteMoves').text.text = '\n'.join(moves[0::2])
        genie.scene.find('BlackMoves').text.text = '\n'.join(moves[1::2])
        content = genie.scene.find('MoveList').get_component('UiRectComponent')
        content.offset_max = vec2(content.offset_max.x, rows * LINE + 8)
        # Keep the newest move in sight.
        self.object.get_component('UiScrollViewComponent').normalized_position = vec2(0.0, 0.0)
