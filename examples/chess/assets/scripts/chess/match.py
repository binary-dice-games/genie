"""The match: who may move, and what has been played.

`Match` runs on the host only (or offline) and decides. `MatchView` runs on
every app: it follows Match's network variables, keeps table.py up to date and
announces what happened, so the rest of the game never thinks about networks."""
import genie
from genie import Behaviour, NetVar, ServerBehaviour
import scripts.chess.session as session
import scripts.chess.table as table
from scripts.chess.rules import *


def host_colour(round):
    """The host plays white first; every rematch swaps."""
    return 'white' if round % 2 else 'black'


def other(colour):
    return 'black' if colour == 'white' else 'white'


class Match(ServerBehaviour):
    # The round, then every move: '1 e2e4 e7e5'. This is the whole state.
    moves: str = NetVar('')
    # A game that ended off the board: '1 white resigned' or '1 black left'.
    ended: str = NetVar('')
    votes: str = NetVar('')

    def on_start(self):
        self.game = None
        if session.mode == 'join':
            return      # the session just ended here; MatchView goes to the menu
        if session.mode == 'host':
            self.subscribe('peer_left', self.on_peer_left)
            try:
                genie.multiplayer.host(session.PORT)
            except RuntimeError:
                session.notice = 'Cannot host: port ' + str(session.PORT) + ' is in use.'
                genie.scene.load('scenes/menu.scene')
                return
        self.new_game(1)

    def new_game(self, round):
        self.round = round
        self.over = False
        self.game = Game()
        self.net.votes = ''
        self.net.ended = ''
        self.net.moves = str(round)

    def caller(self):
        """The colour of the player whose request is running."""
        if session.mode in ('local', 'cpu'):
            return 'white' if self.game.position.white else 'black'
        host = host_colour(self.round)
        return host if genie.multiplayer.sender == genie.multiplayer.local_peer else other(host)

    def playing(self):
        return self.game is not None and not self.over and \
            (session.mode in ('local', 'cpu') or len(genie.multiplayer.peers()) == 2)

    @genie.rpc
    def propose(self, move='', ply=0):
        # Never trust the other app: anything but a legal move is ignored.
        if not self.playing() or ply != len(self.game.moves):
            return
        position = self.game.position
        if self.caller() != ('white' if position.white else 'black'):
            return
        for square in range(64):
            if move.startswith(square_name(square)):
                for legal in legal_moves(position, square):
                    if move_name(legal) == move:
                        self.game.play(legal)
                        self.over = self.game.result(True) is not None
                        self.net.moves = self.net.moves + ' ' + move
                        return

    @genie.rpc
    def resign(self):
        if self.playing():
            # Against the computer only the player resigns, whoever's turn it is.
            self.end((session.colour if session.mode == 'cpu' else self.caller()) + ' resigned')

    @genie.rpc
    def rematch(self):
        if session.mode in ('local', 'cpu'):
            self.new_game(self.round + 1)
        elif len(genie.multiplayer.peers()) == 2 and self.caller() not in self.net.votes:
            self.net.votes = self.net.votes + self.caller()
            if len(self.net.votes) == len('whiteblack'):
                self.new_game(self.round + 1)

    def on_peer_left(self, event):
        self.net.votes = 'left'
        if self.game is not None and not self.over:
            self.end(other(host_colour(self.round)) + ' left')

    def end(self, how):
        self.over = True
        self.net.ended = str(self.round) + ' ' + how


class MatchView(Behaviour):
    def on_start(self):
        self.text = ''
        self.search = None
        self.leaving = False
        table.game = None
        table.result = None
        table.legal = {}
        table.votes = ''
        table.waiting = session.mode == 'host'
        self.subscribe('session_ended', self.on_session_ended)

    def on_session_ended(self, event):
        if session.mode == 'join' and not self.leaving:
            self.leaving = True
            left = event['params']['reason'] == 'host_left'
            session.notice = 'Your opponent left the game.' if left else 'The connection was lost.'
            genie.scene.load('scenes/menu.scene')

    def on_tick(self, dt):
        if session.mode == 'host':
            waiting = table.game is None or len(genie.multiplayer.peers()) < 2 and self.object.net.votes != 'left'
            if waiting != table.waiting:
                table.waiting = waiting
                genie.publish('turn_changed')
        if self.object.net.votes != table.votes:
            table.votes = self.object.net.votes
            genie.publish('votes_changed')
        if self.object.net.moves != self.text:
            self.text = self.object.net.moves
            self.follow(self.text.split(' '))
        ended = self.object.net.ended.split(' ')
        if len(ended) == 3 and int(ended[0]) == table.round and table.result is None:
            self.finish((other(ended[1]), ended[2]))

    def follow(self, words):
        """Bring the table to the round and moves in the network variable."""
        round, names = int(words[0]), words[1:]
        if table.game is None or round != table.round:
            table.game = Game()
            table.round = round
            table.result = None
            host = host_colour(round)
            table.mine = {'local': 'both', 'cpu': session.colour, 'host': host, 'join': other(host)}[session.mode]
            genie.publish('new_game')
        for name in names[len(table.game.moves):]:
            captured = table.game.play(parse_move(name))
            genie.publish('move_played', move=name, captured=captured)
        table.legal = {}
        if self.search:
            self.search.stop()
        self.search = self.start(self.find_moves(table.game))
        genie.publish('turn_changed')

    def find_moves(self, game):
        """Legal moves of the side to move, one piece a frame: a whole position
        at once could be too much for one frame on a slow computer."""
        position = game.position
        for square in range(64):
            piece = position.board[square]
            if piece != '.' and is_white(piece) == position.white:
                table.moves_from(square)
                yield genie.next_frame()
        genie.publish('moves_found')
        result = game.result(len(table.legal) > 0)
        if result and table.result is None:
            self.finish(result)

    def finish(self, result):
        table.result = result
        genie.publish('game_over')
