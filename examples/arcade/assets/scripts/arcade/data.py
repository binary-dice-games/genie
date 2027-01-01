"""The numbers of the game design document, section 5: one place to change them."""

# The colors of players 1 to 4: the ring under their hero and their line at the top.
COLORS = {1: [0.894, 0.231, 0.267, 1.0], 2: [0.0, 0.6, 0.859, 1.0], 3: [0.996, 0.906, 0.38, 1.0],
          4: [0.388, 0.78, 0.302, 1.0]}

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
