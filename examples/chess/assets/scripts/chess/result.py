"""The result screen: who won and why, an animation, and the rematch."""
import genie
from genie import Behaviour
import scripts.chess.session as session
import scripts.chess.table as table
from scripts.chess.looks import king_image

REASONS = {
    'checkmate': 'by checkmate',
    'stalemate': 'Stalemate: no legal move is left',
    'material': 'Neither side has enough pieces to win',
    'repetition': 'The same position came up three times',
    'fifty moves': 'Fifty moves without a capture or a pawn move',
}


class Result(Behaviour):
    def on_start(self):
        self.subscribe('game_over', lambda e: self.start(self.show()))
        self.subscribe('new_game', self.on_new_game)
        self.subscribe('votes_changed', self.refresh_votes)
        self.subscribe('clicked_Rematch', lambda e: table.rematch())

    def on_new_game(self, event):
        genie.ui.close(self.object)

    def show(self):
        round = table.round
        yield genie.wait_seconds(1.2)       # a last look at the board
        if table.round != round or table.result is None:
            return
        winner, reason = table.result
        loser = 'White' if winner == 'black' else 'Black'
        title = winner[0].upper() + winner[1:] + ' wins' if winner else 'Draw'
        if reason == 'resigned':
            reason = loser + ' resigned'
        elif reason == 'left':
            reason = 'Your opponent left the game'
        else:
            reason = REASONS[reason]
        moves = len(table.game.moves)
        genie.scene.find('Title').text.text = title
        genie.scene.find('ResultReason').text.text = reason
        genie.scene.find('ResultMoves').text.text = str((moves + 1) // 2) + (' moves' if moves > 2 else ' move')
        self.picture('Winner', 'K' if winner != 'black' else 'k')
        self.picture('Loser', 'k' if winner != 'black' else 'K')
        self.refresh_votes(None)
        genie.ui.open(genie.scene.find('ResultPanel'))
        genie.scene.find('ResultStage').animation.play('win' if winner else 'draw')

    def picture(self, name, letter):
        genie.scene.find(name).get_component('SpriteComponent').image = king_image(letter)

    def refresh_votes(self, event):
        text = ''
        if session.mode in ('host', 'join') and table.votes:
            if table.votes == 'left':
                text = 'Your opponent is gone'
            elif table.votes == table.mine:
                text = 'Waiting for your opponent...'
            else:
                text = 'Your opponent wants a rematch'
        genie.scene.find('RematchNote').text.text = text
        genie.scene.find('Rematch').get_component('UiButtonComponent').interactable = \
            table.votes not in ('left', table.mine)
