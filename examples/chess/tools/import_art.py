"""Copies the images the game uses out of the art pack (assets/ holds the
result, so this only runs again to choose other sets).

    python3 tools/import_art.py <pack folder>       # needs Pillow

The pack is "Chess" by PulsarCP, https://pulsarcp.itch.io/chess: the folder
with Chess_Boards, Chess_Pieces and Board_Utilities in it. The names chosen
here are those of assets/scripts/chess/looks.py.
"""
import json
import pathlib
import shutil
import sys

from PIL import Image

TEXTURES = pathlib.Path(__file__).resolve().parent.parent / 'assets' / 'textures'
TILESETS = TEXTURES.parent / 'tilesets'

# board -> the frame that goes with it
BOARDS = {
    'maple_burl': 'maple_gold', 'cedar_herringbone': 'copper_rose', 'alabaster_etching': 'cool_silver',
    'bonsai_paper': 'antique_ivory', 'obsidian_veins': 'pewter_moon', 'porcelain_kintsugi': 'ocean_slate',
    'sakura_lacquer': 'antique_brass', 'snowfield_linen': 'ocean_slate',
}
PIECES = ['classic_wood', 'stone', 'jade_temple', 'fantasy_gems', 'steampunk_brass', 'gothic_bone',
          'infernal_obsidian', 'frost_crystal', 'cyber_neon', 'celestial_orbit', 'delft_porcelain', 'koi_lacquer',
          'copper_patina', 'necro_crown', 'toxic_slime', 'raspberry_sorbet']
# The pack has the same highlights in every folder but one.
MARKS = {'thin': 'maple_burl', 'bold': 'arctic'}
KINDS = {'king': 'k', 'queen': 'q', 'rook': 'r', 'bishop': 'b', 'knight': 'n', 'pawn': 'p'}

# The frame goes around the squares, one tile outside them, with its band along
# the inner side of each tile: from pixel 15 on at the top and the left, up to
# pixel 17 at the bottom and the right.
SIDES = ['top_left', 'top', 'top_right', 'left', 'right', 'bottom_left', 'bottom', 'bottom_right']


class Atlas:
    """A folder of images and the .meta that makes one .atlas of them."""

    def __init__(self, name, **settings):
        self.folder = TEXTURES / name
        shutil.rmtree(self.folder, ignore_errors=True)
        self.folder.mkdir(parents=True)
        self.settings = settings

    def add(self, name, image):
        image.save(self.folder / (name + '_color.png'), optimize=True)

    def close(self):
        name = self.folder.name
        meta = {'toolchain': 'texture_atlas', 'sources': [{'role': 'images', 'path': name}], 'output_name': name,
                'filter': 'nearest', 'padding': 2}
        meta.update(self.settings)
        write(TEXTURES / (name + '.meta'), meta)


def write(path, value):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(value, indent=2) + '\n')


def boards(pack, previews):
    for name, frame in BOARDS.items():
        tiles = {'light': pack / 'Chess_Boards' / name / 'Tiles_32x32' / 'light.png',
                 'dark': pack / 'Chess_Boards' / name / 'Tiles_32x32' / 'dark.png'}
        for side in SIDES:
            tiles['frame_' + side] = pack / 'Board_Utilities' / 'Frame_Styles' / name / frame / (side + '.png')
        for letter in 'ABCDEFGH12345678':
            tiles['mark-' + letter.lower()] = pack / 'Board_Utilities' / 'Coordinate_Styles' / name / (letter + '.png')
        images = {key: Image.open(path).convert('RGBA') for key, path in tiles.items()}
        for key, image in images.items():
            if key.startswith('frame_') and key.count('_') == 2:
                images[key] = outer_corner(image, key)
            elif key.startswith('mark-'):
                # From the middle of the tile to the middle of the band.
                images[key] = moved(image, 0, -8) if key[-1] in 'abcdefgh' else moved(image, 7, 0)
        atlas = Atlas('board-' + name, page_size=256)
        for key, image in images.items():
            atlas.add(key, image)
        atlas.close()
        write(TILESETS / (name + '.meta'), {
            'toolchain': 'tileset', 'sources': [
                {'role': 'images', 'path': '../textures/board-' + name},
                {'role': 'atlas', 'path': '../textures/board-' + name + '.meta'}],
            'output_name': name, 'atlas': 'textures/board-' + name + '.atlas',
            'grid': {'tile_size': [32, 32]}, 'stamps': [{'name': key} for key in images]})
        previews.add('board-' + name, corner(images))


def outer_corner(image, side):
    """The pack's corners have two more arms, for frames that meet: without them
    they close a single frame."""
    box = (0 if 'right' in side else 15, 0 if 'bottom' in side else 15,
           17 if 'right' in side else 32, 17 if 'bottom' in side else 32)
    result = Image.new('RGBA', image.size)
    result.paste(image.crop(box), box)
    return result


def moved(image, x, y):
    result = Image.new('RGBA', image.size)
    result.paste(image, (x, y))
    return result


def corner(images):
    """The top left corner of the board, for the settings."""
    picture = Image.new('RGBA', (96, 96))
    for y in range(3):
        for x in range(3):
            key = 'light' if (x + y) % 2 == 0 else 'dark'
            if x == 0 or y == 0:
                key = 'frame_top_left' if x == y else 'frame_top' if y == 0 else 'frame_left'
            picture.paste(images[key], (x * 32, y * 32))
    return picture.crop((15, 15, 95, 95))


def pieces(pack, previews):
    names = [f'{name}-{side}{kind}' for name in PIECES for side in 'wb' for kind in KINDS.values()]
    small = Atlas('pieces', page_size=1024, pivots=[{'image': name, 'pivot_px': [32, 58]} for name in names])
    large = Atlas('kings', page_size=2048, pivots=[
        {'image': f'{name}-{side}k', 'pivot_px': [90, 172]} for name in PIECES for side in 'wb'])
    for name in PIECES:
        for colour in ('white', 'black'):
            for kind, letter in KINDS.items():
                image = Image.open(pack / 'Chess_Pieces' / name / '64x64' / colour / (kind + '.png'))
                small.add(f'{name}-{colour[0]}{letter}', image.convert('RGBA'))
            image = Image.open(pack / 'Chess_Pieces' / name / '181x181' / colour / 'king.png')
            large.add(f'{name}-{colour[0]}k', image.convert('RGBA'))
        previews.add('pieces-' + name, pair(pack / 'Chess_Pieces' / name / '64x64'))
    small.close()
    large.close()


def pair(folder):
    """A white king and a black knight, for the settings."""
    picture = Image.new('RGBA', (90, 80))
    picture.alpha_composite(Image.open(folder / 'white' / 'king.png').convert('RGBA'), (0, 10))
    picture.alpha_composite(Image.open(folder / 'black' / 'knight.png').convert('RGBA').crop((11, 0, 64, 64)), (42, 10))
    return picture.crop((7, 0, 87, 80))


def marks(pack, previews):
    atlas = Atlas('markers', page_size=256)
    for name, folder in MARKS.items():
        for kind in ('selected', 'legal_move', 'capture', 'last_move'):
            image = Image.open(pack / 'Board_Utilities' / 'Highlight_Styles' / folder / (kind + '.png'))
            atlas.add(name + '-' + kind, image.convert('RGBA'))
        previews.add('markers-' + name, sample(pack, folder))
    atlas.close()


def sample(pack, folder):
    """The four highlights of a style on four squares, for the settings."""
    picture = Image.new('RGBA', (80, 80))
    for i, kind in enumerate(('selected', 'legal_move', 'last_move', 'capture')):
        square = 'light' if i in (0, 3) else 'dark'
        for image in (pack / 'Chess_Boards' / next(iter(BOARDS)) / 'Tiles_32x32' / (square + '.png'),
                      pack / 'Board_Utilities' / 'Highlight_Styles' / folder / (kind + '.png')):
            picture.alpha_composite(Image.open(image).convert('RGBA'), (8 + i % 2 * 32, 8 + i // 2 * 32))
    return picture


if __name__ == '__main__':
    if len(sys.argv) != 2 or not (pathlib.Path(sys.argv[1]) / 'Chess_Boards').is_dir():
        sys.exit(__doc__)
    source = pathlib.Path(sys.argv[1])
    pictures = Atlas('previews', page_size=512)
    boards(source, pictures)
    pieces(source, pictures)
    marks(source, pictures)
    pictures.close()
