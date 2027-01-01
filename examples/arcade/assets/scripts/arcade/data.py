"""The numbers of the game design document, section 5: one place to change them."""

# Speeds are cells a second. `air`: how many weapons may fly at once.
HEROES = {
    'knight':    {'weapon': 'sword',    'speed': 5.0, 'strength': 2, 'armor': 3, 'magic': 1, 'air': 2},
    'barbarian': {'weapon': 'axe',      'speed': 4.6, 'strength': 3, 'armor': 1, 'magic': 1, 'air': 2},
    'mage':      {'weapon': 'fireball', 'speed': 5.0, 'strength': 2, 'armor': 0, 'magic': 3, 'air': 2},
    'archer':    {'weapon': 'arrow',    'speed': 5.8, 'strength': 1, 'armor': 1, 'magic': 2, 'air': 3},
}

MONSTERS = {
    'rat':    {'health': 1, 'strength': 4,  'speed': 5.5, 'points': 10},
    'goblin': {'health': 2, 'strength': 6,  'speed': 3.5, 'points': 20},
    'orc':    {'health': 4, 'strength': 10, 'speed': 3.0, 'points': 40},
    'shaman': {'health': 3, 'strength': 8,  'speed': 2.5, 'points': 50},
}

BUILDINGS = {
    'burrow':   {'makes': 'rat',    'health': 10, 'points': 100},
    'hut':      {'makes': 'goblin', 'health': 10, 'points': 100},
    'barracks': {'makes': 'orc',    'health': 10, 'points': 100},
    'shrine':   {'makes': 'shaman', 'health': 10, 'points': 100},
}
