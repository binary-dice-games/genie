"""The pieces each side has captured, most valuable first."""
import genie
from genie import Behaviour
import scripts.chess.table as table
from scripts.chess.board import piece_image
from scripts.chess.rules import is_white

PLACES = 15         # pictures in the scene for each side: ByWhite0, ByWhite1...


class Captured(Behaviour):
    def on_start(self):
        self.look = ''
        self.subscribe('new_game', self.refresh)
        self.subscribe('move_played', self.refresh)

    def on_tick(self, dt):
        look = genie.settings.get('chess.pieces', 'classic')
        if look != self.look and table.game:
            self.look = look
            self.refresh(None)

    def refresh(self, event):
        for name in ('ByWhite', 'ByBlack'):
            pieces = [p for p in table.game.captured if is_white(p) == (name == 'ByBlack')]
            pieces = sorted(pieces, key=lambda p: 'qrbnp'.index(p.lower()))
            for i in range(PLACES):
                place = genie.scene.find(name + str(i))
                place.visible = i < len(pieces)
                if place.visible:
                    place.get_component('SpriteComponent').image = piece_image(pieces[i])
