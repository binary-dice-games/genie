"""The ten best heroes, kept between sessions. Import it; it is no component."""
import genie

MOST = 10


def table():
    """The best first: [{'name': 'ABC', 'kind': 'knight', 'level': 3, 'points': 1250}, ...]"""
    return genie.storage.get('scores', [])


def who_enters(points):
    """Of {player: points}, the players who are among the best."""
    rest = [score['points'] for score in table()]
    enters = []
    for player in sorted(points.keys(), key=lambda player: -points[player]):
        better = len([other for other in rest if other >= points[player]])
        if points[player] > 0 and better < MOST:
            enters.append(player)
            rest.append(points[player])
    return enters


def enter(name, kind, level, points):
    best = table()
    place = len([score for score in best if score['points'] >= points])
    best.insert(place, {'name': name, 'kind': kind, 'level': level, 'points': points})
    genie.storage.set('scores', best[:MOST])
    genie.storage.save()
