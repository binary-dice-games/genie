"""The line at the top: whose turn it is, or what the game waits for."""
import genie
from genie import Behaviour
import scripts.chess.session as session
import scripts.chess.table as table


class Status(Behaviour):
    def on_start(self):
        for event in ('new_game', 'turn_changed', 'moves_found', 'game_over'):
            self.subscribe(event, self.refresh)

    def refresh(self, event):
        host_help = genie.scene.find('HostHelp')
        host_help.visible = table.waiting
        if table.waiting:
            text = 'Waiting for your opponent'
        elif table.game is None:
            text = ''
        elif table.result:
            text = 'Game over'
        else:
            turn = table.turn()
            if table.mine == 'both':
                text = turn[0].upper() + turn[1:] + ' to move'
            else:
                text = 'Your move' if turn == table.mine else "Your opponent's move"
                if session.mode == 'cpu' and turn != table.mine:
                    text = 'The computer is thinking'
            if table.game.position.in_check():
                text = 'Check! ' + text
        self.object.text.text = text
