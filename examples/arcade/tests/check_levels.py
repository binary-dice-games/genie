"""Checks the plans of the levels (art/levels/level_*.txt) without the engine.

    python3 check_levels.py [name ...]

- Nobody can get stuck: whatever the heroes do first, which doors they open with their keys and which edges
  they drop off, the stairs can still be reached. So can every key, lever and thing to pick up.
- Ways are two cells wide or more, so that giants get through. Doors of one cell are the exception.
- At most 8 torches are in any picture, as the engine draws 16 lights, and the heroes have 4 of them.
- From a platform nobody sees over a wall into the next room: there it is higher (H, or W for the upper ones). To the
  south of a room low walls are better, as a wall hides as many rows behind it as it has floors.
"""
import glob
import math
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '..', 'tools'))
from paint_level import BUILDINGS, Plan # noqa: E402

PICTURE = 27, 15                        # cells
SIGHT = 9                               # how far a hero sees
SIDES = (1, 0), (-1, 0), (0, 1), (0, -1)
DOORS, GATES = '-=|$', '+!'
SOLID = '#HWo' + 'xucC' + '1234'        # crates break, but must not be needed to
RAMPS = {'>': 1, '<': -1, '}': 1, '{': -1}  # where up is
BEHIND = ['#HWPQ', 'HWQ', 'W']          # what a torch can hang on, on the ground and on each platform


class Map:
    def __init__(self, plan):
        self.plan, self.wrong = plan, []
        self.taken = {}                 # cell of a door or building: the whole of it
        for kind in DOORS + GATES:
            left = {tuple(c) for c in plan.cells(kind)}
            while left:
                whole = [left.pop()]
                for x, y in whole:
                    for dx, dy in SIDES:
                        if (x + dx, y + dy) in left:
                            left.remove((x + dx, y + dy))
                            whole.append((x + dx, y + dy))
                for cell in whole:
                    self.taken[cell] = frozenset(whole)
        above = [cell for cell, word in plan.words.items() if word.split(':')[0] in BUILDINGS.values()]
        self.buildings = {(x + i, y + j) for x, y in plan.cells('1234') + above for i in (0, 1) for j in (0, 1)}
        for x, y in self.buildings:
            if plan.at(x, y) not in '1234.PQ':
                self.say('a building at %d,%d stands on something' % (x, y))
        self.gates = sorted({self.taken[tuple(c)] for c in plan.cells(GATES)}, key=lambda g: min((y, x) for x, y in g))

    def say(self, text):
        self.wrong.append(text)

    def at(self, cell):
        x, y = cell
        return self.plan.at(x, y) if 0 <= x < self.plan.width and 0 <= y < self.plan.height else '#'

    def height(self, cell):
        """The floor of a cell, in halves of a level; None where nobody walks."""
        sign = self.at(cell)
        if sign in SOLID or cell in self.buildings:
            return None
        if sign in RAMPS:
            x, y = cell
            low = 0 if sign in '<>' else 2
            return low + (0.5 if self.at((x + RAMPS[sign], y)) == sign else 1.0)  # the middle of each cell, rounded up
        return {'P': 2, 'Q': 4}.get(sign, 0)

    def steps(self, cell, opened):
        """Where a hero can go from a cell: level, along a ramp, or off an edge."""
        here = self.height(cell)
        for dx, dy in SIDES:
            to = cell[0] + dx, cell[1] + dy
            there = self.height(to)
            if there is None or to in self.taken and self.taken[to] not in opened:
                continue
            ramp = {self.at(cell), self.at(to)} & set(RAMPS)
            if there <= here or (ramp and dy == 0 and there - here <= 1):
                yield to

    def reach(self, start, opened):
        """All cells from a start, with every gate open whose lever is among them."""
        opened = set(opened)
        while True:
            seen, todo = {start}, [start]
            for cell in todo:
                for to in self.steps(cell, opened):
                    if to not in seen:
                        seen.add(to)
                        todo.append(to)
            more = set()
            for i, lever in enumerate(self.plan.cells('l'), 1):
                if tuple(lever) in seen:
                    gate = int(self.plan.words.get(tuple(lever), 'Gate%d' % i)[4:])
                    more.add(self.gates[gate - 1])
            if more <= opened:
                return seen, opened
            opened |= more

    def holds_key(self, cell):
        return self.at(cell) == 'Y' or self.plan.words.get(cell) in ('key', 'king')

    def near(self, cell, seen):
        """A chest or crate is taken from beside it."""
        return any((cell[0] + dx, cell[1] + dy) in seen for dx, dy in SIDES)

    def check_ways(self):
        plan = self.plan
        start = tuple(plan.cells('@')[0])
        keys = [tuple(c) for c in plan.cells('Y')] + [c for c, word in plan.words.items() if word in ('key', 'king')]
        doors = {self.taken[tuple(c)] for c in plan.cells(DOORS)}
        stairs = [tuple(c) for c in plan.cells('%')]
        if not stairs:
            self.say('no stairs')
            return
        done, todo = set(), [frozenset()]
        while todo:                     # every set of doors the heroes may have opened
            state = todo.pop()
            if state in done:
                continue
            done.add(state)
            seen, opened = self.reach(start, state)
            found = sum(self.near(k, seen) or k in seen for k in keys)
            if found > len(state):
                beside = [d for d in doors - state if any(self.near(c, seen) for c in d)]
                todo += [state | {d} for d in beside]
                if beside:
                    continue
            # No door can be opened any more: now everything must be open to them, from wherever they are.
            if not any(s in seen for s in stairs):
                self.say('stuck after opening %s' % sorted(min(d) for d in state))
                return
            trapped = [c for c in seen if not any(s in self.reach(c, opened)[0] for s in stairs)]
            if trapped:
                self.say('no way back to the stairs from %s' % trapped[:5])
                return
        everywhere, _ = self.reach(start, doors)
        for sign in 'Y*xucCltPQ':
            for x, y in plan.cells(sign):
                if sign in 'PQ' and (x, y) not in plan.words:
                    continue
                if (x, y) not in everywhere and not self.near((x, y), everywhere):
                    self.say('nobody reaches the %s at %d,%d' % (sign, x, y))

    def check_width(self):
        """Each cell one can walk on belongs to a square of 2 x 2 such cells."""
        def free(cell):
            return self.height(cell) is not None or cell in self.buildings or self.at(cell) in 'xucC'
        for y in range(self.plan.height):
            for x in range(self.plan.width):
                if free((x, y)) and self.at((x, y)) not in DOORS and not any(
                        all(free((x + i - a, y + j - b)) for i in (0, 1) for j in (0, 1))
                        for a in (0, 1) for b in (0, 1)):
                    self.say('only one cell wide at %d,%d' % (x, y))

    def check_lights(self):
        torches = self.plan.cells('Tt') + [list(cell) for cell, word in self.plan.words.items() if word == 'torch']
        wide, high = PICTURE
        for left, _ in torches:
            for _, top in torches:
                seen = [t for t in torches if left <= t[0] < left + wide and top <= t[1] < top + high]
                if len(seen) > 8:
                    self.say('%d torches in the picture from %d,%d' % (len(seen), left, top))
        for x, y in torches:
            if self.at((x, y - 1)) not in BEHIND[' PQ'.find(self.at((x, y))) if self.at((x, y)) in 'PQ' else 0]:
                self.say('no wall behind the torch at %d,%d' % (x, y))

    def check_tall_walls(self):
        """From a platform nobody sees over a wall into a room that is not open to him."""
        for sign, tall in (('P', 'HW'), ('Q', 'W')):
            up = [tuple(c) for c in self.plan.cells(sign)]
            near = self.around(up, lambda cell: self.at(cell) not in '#HW', SIGHT + 3)
            over = self.around(up, lambda cell: self.at(cell) not in tall, SIGHT + 3)
            for x, y in sorted(over - near):
                if self.at((x, y)) not in '#HW' and any(math.hypot(x - a, y - b) <= SIGHT for a, b in up):
                    self.say('from a platform %s one sees over a low wall, to %d,%d' % (sign, x, y))
                    return

    def around(self, cells, passes, steps):
        """What is at most so many steps away from the cells, by cells that pass."""
        seen = last = set(cells)
        while last and steps:
            last = {(x + dx, y + dy) for x, y in last for dx, dy in SIDES} - seen
            last = {(x, y) for x, y in last
                    if 0 <= x < self.plan.width and 0 <= y < self.plan.height and passes((x, y))}
            seen = seen | last
            steps -= 1
        return seen

    def check(self):
        self.check_ways()
        self.check_width()
        self.check_lights()
        self.check_tall_walls()
        return self.wrong


def main():
    names = sys.argv[1:] or sorted(os.path.basename(path)[:-4] for path in
                                   glob.glob(os.path.join(HERE, '..', 'art', 'levels', 'level_*.txt')))
    failed = not names
    for name in names:
        wrong = Map(Plan(name)).check()
        print('%s: %s' % (name, '; '.join(wrong) or 'ok'))
        failed = failed or bool(wrong)
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
