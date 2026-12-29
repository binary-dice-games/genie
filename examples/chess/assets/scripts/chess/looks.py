"""What the player can choose the look of, and the pictures that follow from it.
The names are those of the images tools/import_art.py makes."""
import genie

# what -> (its setting, the names to choose from; the first one is the default)
CHOICES = {
    'Board': ('chess.board', [
        'maple_burl', 'cedar_herringbone', 'alabaster_etching', 'bonsai_paper', 'obsidian_veins',
        'porcelain_kintsugi', 'sakura_lacquer', 'snowfield_linen']),
    'Pieces': ('chess.pieces', [
        'classic_wood', 'stone', 'jade_temple', 'fantasy_gems', 'steampunk_brass', 'gothic_bone',
        'infernal_obsidian', 'frost_crystal', 'cyber_neon', 'celestial_orbit', 'delft_porcelain', 'koi_lacquer',
        'copper_patina', 'necro_crown', 'toxic_slime', 'raspberry_sorbet']),
    'Markers': ('chess.markers', ['thin', 'bold']),
}


def chosen(what):
    key, names = CHOICES[what]
    name = genie.settings.get(key, names[0])
    return name if name in names else names[0]      # one that an update took away


def choose(what, name):
    genie.settings.set(CHOICES[what][0], name)


def title(name):
    """'maple_burl' -> 'Maple Burl'"""
    return ' '.join([word[0].upper() + word[1:] for word in name.split('_')])


def preview(what, name):
    return 'textures/previews.atlas#' + what.lower() + '-' + name


def tileset():
    """The tiles of the chosen board."""
    return 'tilesets/' + chosen('Board') + '.tileset'


def _side(letter):
    return '-w' if letter < 'a' else '-b'


def piece_image(letter):
    """'K' (white king) -> its picture in the chosen set."""
    return 'textures/pieces.atlas#' + chosen('Pieces') + _side(letter) + letter.lower()


def king_image(letter):
    """The large picture of a king, for the result screen."""
    return 'textures/kings.atlas#' + chosen('Pieces') + _side(letter) + 'k'


def marker_image(kind):
    """`kind` is 'selected', 'legal_move', 'capture' or 'last_move'."""
    return 'textures/markers.atlas#' + chosen('Markers') + '-' + kind
