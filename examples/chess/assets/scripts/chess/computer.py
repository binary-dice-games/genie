"""The computer's moves in a single player game. The chess engine is Sunfish
(scripts/sunfish); this gives it the position, lets it think a little every
frame and asks for the move it finds, as a player would."""
import random
import genie
from genie import Behaviour
import scripts.chess.session as session
import scripts.chess.table as table
from scripts.chess.rules import move_name, parse_move
import scripts.sunfish.sunfish as sunfish

# level -> (moves it looks ahead, seconds it may take, how often it plays any move)
LEVELS = {'Easy': (1, 1.0, 0.25), 'Normal': (2, 4.0, 0.0), 'Hard': (5, 10.0, 0.0)}
PATIENCE = 0.7      # seconds before it moves at least, for the last move to be seen


def to_sunfish(square, white):
    """Our square 0-63 as Sunfish counts them, seen by the side to move."""
    index = sunfish.A8 + square // 8 * 10 + square % 8
    return index if white else 119 - index


def from_sunfish(index, white):
    index = (index if white else 119 - index) - sunfish.A8
    return index // 10 * 8 + index % 10


class Computer(Behaviour):
    def on_start(self):
        self.thinking = None
        self.subscribe('new_game', self.on_new_game)
        self.subscribe('moves_found', self.on_moves_found)
        self.subscribe('game_over', self.stop)
        self.on_new_game(None)

    def on_new_game(self, event):
        self.stop(event)
        self.positions = [sunfish.start]    # of the game so far, as Sunfish sees them
        self.searcher = sunfish.Searcher()

    def stop(self, event):
        if self.thinking:
            self.thinking.stop()
            self.thinking = None
        table.computer_thinks = False

    def on_moves_found(self, event):
        # The rules have found every legal move: now they have time for us.
        if session.mode == 'cpu' and table.result is None and table.turn() != table.mine:
            self.stop(None)
            table.computer_thinks = True
            self.thinking = self.start(self.think())

    def think(self):
        depth, seconds, luck = LEVELS[session.level]
        start = genie.time.time
        self.follow()
        choice = None
        if random.random() >= luck:
            steps = 2       # how much of the search fits in a frame
            search = self.searcher.search(self.positions)
            while choice is None or genie.time.time - start < seconds:
                for _ in range(steps):
                    found = next(search)
                    if found:
                        break
                if found and found[2]:
                    if found[0] > depth:
                        break
                    choice = found[2]
                if genie.time.unscaled_dt < 0.018:
                    steps = min(steps + 1, 4)
                elif genie.time.unscaled_dt > 0.022:
                    steps = max(steps - 1, 1)
                yield genie.next_frame()
        name = self.name_of(choice) if choice else random.choice(self.legal_names())
        yield genie.wait_seconds(max(0.0, PATIENCE - (genie.time.time - start)))
        self.stop(None)
        table.propose(name)

    def follow(self):
        """Play what was played since the last time in Sunfish's own positions."""
        for name in table.game.moves[len(self.positions) - 1:]:
            white = len(self.positions) % 2 == 1
            start, target, promotion = parse_move(name)
            move = (to_sunfish(start, white), to_sunfish(target, white), promotion.upper())
            self.positions.append(sunfish.move(self.positions[-1], move))

    def name_of(self, move):
        white = table.game.position.white
        return move_name((from_sunfish(move[0], white), from_sunfish(move[1], white), move[2].lower()))

    def legal_names(self):
        names = []
        for square in table.legal:
            names += [move_name(m) for m in table.legal[square]]
        return names
