"""The choice of a new piece for a pawn that reached the last row."""
import genie
from genie import Behaviour
import scripts.chess.table as table
from scripts.chess.board import piece_image


class Promotion(Behaviour):
    def on_start(self):
        self.subscribe('promotion_needed', self.on_needed)
        for kind in 'qrbn':
            self.subscribe('clicked_Promote' + kind.upper(), self.on_chosen)

    def on_needed(self, event):
        for kind in 'qrbn':
            letter = kind.upper() if table.game.position.white else kind
            picture = genie.scene.find('Promote' + kind.upper() + 'Picture')
            picture.get_component('SpriteComponent').image = piece_image(letter)
        genie.ui.open(self.object)

    def on_chosen(self, event):
        genie.ui.close(self.object)
        genie.publish('promotion_chosen', kind=event['params']['button'][-1].lower())
