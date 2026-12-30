#!/usr/bin/env python3
"""Draws and synthesises the billiards example's placeholder art and sounds.

    python3 examples/billiards/tools/make_art.py [balls table ui cursors sounds music]

Needs Pillow and numpy, and ffmpeg for the music. Writes PNG, WAV and OGG files
under assets/, and docs/images/table_template.png to lay under new art;
docs/ART_GUIDE.md says what each one must look like. Files of the final art have the
same names: name the parts to draw, so that it is not overwritten."""
import math
import os
import subprocess
import sys
import wave

import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
ASSETS = os.path.join(HERE, '..', 'assets')
FONT = os.path.join(ASSETS, 'fonts', 'Karla-Regular.ttf')

IVORY = (246, 240, 224)
COLORS = {1: 'f2b61d', 2: '1f4fb5', 3: 'cf2a27', 4: '5a2d82', 5: 'ee6c1a', 6: '14733f', 7: '7a1f2b', 8: '17161a'}

# The table in pixels: 14 a world unit.
UNIT = 14
TABLE = (2240, 1232)
EDGE = 112                              # from the image's border to the playing area
CORNER, SIDE = 14, 42                   # how far the pockets' middles lie outside of it
CORNER_GAP, SIDE_GAP = 80, 64           # where the cushions end, from the corner and the middle
HOLE = 58                               # radius of a pocket's opening
SMOOTH = 4                              # everything is drawn this much larger, then reduced


def rgb(text, alpha=255):
    return tuple(int(text[i:i + 2], 16) for i in (0, 2, 4)) + (alpha,)


def save(image, *path):
    file = os.path.join(ASSETS, *path)
    os.makedirs(os.path.dirname(file), exist_ok=True)
    image.save(file)


def smooth(size, draw):
    """An image drawn large and reduced, for soft edges. `draw(d, s)`."""
    image = Image.new('RGBA', (size[0] * SMOOTH, size[1] * SMOOTH), (0, 0, 0, 0))
    draw(ImageDraw.Draw(image), SMOOTH)
    return unmultiplied(image, size)


def unmultiplied(image, size):
    """Reduced so that the colour of empty pixels does not bleed into the edge."""
    data = np.asarray(image, dtype=np.float32) / 255
    data = np.dstack([data[..., :3] * data[..., 3:], data[..., 3]])
    h, w = size[1], size[0]
    data = data.reshape(h, SMOOTH, w, SMOOTH, 4).mean(axis=(1, 3))
    color = data[..., :3] / np.maximum(data[..., 3:], 1e-6)
    return Image.fromarray((np.dstack([color, data[..., 3]]).clip(0, 1) * 255 + 0.5).astype(np.uint8), 'RGBA')


# -- The balls: flat pictures, 2:1, wrapped around the sphere by the shader --

def balls():
    for n in range(16):
        def draw(d, s, n=n):
            color = rgb(COLORS[(n - 1) % 8 + 1]) if n else IVORY + (255,)
            d.rectangle([0, 0, 256 * s, 128 * s], IVORY + (255,) if n > 8 else color)
            if n > 8:
                d.rectangle([0, 34 * s, 256 * s, 94 * s - 1], color)
            for x in (64, 192):
                if n == 0:
                    d.ellipse([(x - 9) * s, 55 * s, (x + 9) * s, 73 * s], rgb('cf2a27'))
                    continue
                d.ellipse([(x - 20) * s, 44 * s, (x + 20) * s, 84 * s], IVORY + (255,))
                font = ImageFont.truetype(FONT, (30 if n < 10 else 25) * s)
                d.text((x * s, 64 * s), str(n), rgb('17161a'), font, 'mm', stroke_width=s, stroke_fill=rgb('17161a'))
        save(smooth((256, 128), draw).convert('RGB'), 'textures', 'balls', 'ball_%d.png' % n)


# -- The table ---------------------------------------------------------------

def pockets():
    w, h = TABLE
    for y, away in ((EDGE, -1), (h - EDGE, 1)):
        yield EDGE - CORNER, y + away * CORNER
        yield w // 2, y + away * SIDE
        yield w - EDGE + CORNER, y + away * CORNER


def circle(d, x, y, r, fill, s=1):
    d.ellipse([(x - r) * s, (y - r) * s, (x + r) * s, (y + r) * s], fill)


def cushions():
    """The six cushions, each as the four corners of its shape."""
    w, h = TABLE
    back = 44                           # how deep a cushion is
    corner, side = back, round(back * math.tan(math.radians(20)))
    left, right, top, bottom, middle = EDGE, w - EDGE, EDGE, h - EDGE, w // 2
    for y, out in ((top, -1), (bottom, 1)):
        for x0, x1, d0, d1 in ((left + CORNER_GAP, middle - SIDE_GAP, -corner, side),
                               (middle + SIDE_GAP, right - CORNER_GAP, -side, corner)):
            yield [(x0, y), (x1, y), (x1 + d1, y + out * back), (x0 + d0, y + out * back)]
    for x, out in ((left, -1), (right, 1)):
        yield [(x, top + CORNER_GAP), (x, bottom - CORNER_GAP),
               (x + out * back, bottom - CORNER_GAP + corner), (x + out * back, top + CORNER_GAP - corner)]


def grain(size, seed, strength):
    rng = np.random.default_rng(seed)
    noise = Image.fromarray((rng.random((size[1], size[0])) * 255).astype(np.uint8))
    return np.asarray(noise.filter(ImageFilter.GaussianBlur(1.2)), dtype=np.float32) / 255 * strength - strength / 2


def table():
    w, h = TABLE
    # The cloth and the cushions, in grey: the game multiplies the setting's color with it.
    y, x = np.mgrid[0:h, 0:w].astype(np.float32)
    lamp = 1 - 0.30 * np.sqrt(((x - w / 2) / (w / 2)) ** 2 + ((y - h / 2) / (h / 2)) ** 2) ** 2
    value = (0.86 * lamp + grain((w, h), 7, 0.16)).clip(0, 1) * 255
    cloth = Image.fromarray(np.dstack([value] * 3).astype(np.uint8)).convert('RGBA')
    marks = Image.new('RGBA', TABLE, (0, 0, 0, 0))
    d = ImageDraw.Draw(marks)
    head = EDGE + (w - 2 * EDGE) // 4
    d.line([head, EDGE, head, h - EDGE], (255, 255, 255, 170), 3)
    circle(d, w - EDGE - (w - 2 * EDGE) // 4, h // 2, 7, (255, 255, 255, 210))
    shade = Image.new('L', TABLE, 0)
    ds = ImageDraw.Draw(shade)
    for shape in cushions():
        ds.polygon([(px + 10, py + 12) for px, py in shape], 150)
    marks.alpha_composite(Image.merge('RGBA', [Image.new('L', TABLE, 0)] * 3 + [shade.filter(ImageFilter.GaussianBlur(9))]))
    cloth.alpha_composite(marks)
    top = Image.new('RGBA', TABLE, (0, 0, 0, 0))
    d = ImageDraw.Draw(top)
    for shape in cushions():
        d.polygon(shape, (206, 206, 206, 255))
        d.line([shape[0], shape[1]], (252, 252, 252, 255), 5)
    cloth.alpha_composite(top)
    inside = Image.new('L', TABLE, 0)       # nothing beyond the frame's round corners
    ImageDraw.Draw(inside).rectangle([30, 30, w - 30, h - 30], 255)
    cloth.putalpha(inside)
    save(cloth, 'textures', 'table', 'cloth_color.png')

    # The wooden frame, open over the cloth, the cushions and the pockets.
    rows = np.sin(y / 9 + 3 * np.sin(x / 260)) * 0.05 + grain((w, h), 9, 0.10)
    wood = np.dstack([(c / 255 * (0.9 + rows)).clip(0, 1) * 255 for c in (110, 65, 36)]).astype(np.uint8)
    wood = Image.fromarray(wood).convert('RGBA')
    inner = EDGE - 44

    def holes(d, s):
        d.rounded_rectangle([0, 0, w * s, h * s], 70 * s, 255)
        d.rectangle([inner * s, inner * s, (w - inner) * s, (h - inner) * s], 0)
        for px, py in pockets():
            circle(d, px, py, HOLE, 0, s)
    mask = Image.new('L', (w * 2, h * 2), 0)
    holes(ImageDraw.Draw(mask), 2)
    mask = mask.resize(TABLE, Image.LANCZOS)
    rail = Image.new('RGBA', TABLE, (0, 0, 0, 0))
    metal = Image.new('RGBA', (w * 2, h * 2), (0, 0, 0, 0))
    dm = ImageDraw.Draw(metal)
    for px, py in pockets():
        circle(dm, px, py, HOLE + 14, rgb('b98a35'), 2)
        circle(dm, px, py, HOLE + 9, rgb('e6bd62'), 2)
    for i in range(1, 8):               # the diamonds
        if i != 4:
            for py in (30, h - 30):
                circle(dm, EDGE + (w - 2 * EDGE) * i // 8, py, 6, rgb('f4d58a'), 2)
    for i in (1, 2, 3):
        for px in (30, w - 30):
            circle(dm, px, EDGE + (h - 2 * EDGE) * i // 4, 6, rgb('f4d58a'), 2)
    wood.alpha_composite(metal.resize(TABLE, Image.LANCZOS))
    d = ImageDraw.Draw(wood)
    d.rectangle([inner - 5, inner - 5, w - inner + 5, h - inner + 5], None, rgb('2c180d'), 5)
    d.rounded_rectangle([0, 0, w - 1, h - 1], 70, None, rgb('2c180d'), 6)
    rail.paste(wood, (0, 0), mask)
    save(rail, 'textures', 'table', 'rail_color.png')

    template = Image.new('RGB', TABLE, (255, 255, 255))
    d = ImageDraw.Draw(template)
    d.rectangle([EDGE, EDGE, w - EDGE, h - EDGE], None, (220, 30, 30), 2)
    for shape in cushions():
        d.polygon(shape, None, (30, 90, 220), 2)
    for px, py in pockets():
        d.ellipse([px - HOLE, py - HOLE, px + HOLE, py + HOLE], None, (0, 0, 0), 2)
    os.makedirs(os.path.join(HERE, '..', 'docs', 'images'), exist_ok=True)
    template.convert('P', palette=Image.ADAPTIVE, colors=8).save(
        os.path.join(HERE, '..', 'docs', 'images', 'table_template.png'), optimize=True)

    def pocket(d, s):
        circle(d, 64, 64, 62, rgb('0c0a09'), s)
        circle(d, 66, 67, 52, rgb('030303'), s)
    save(smooth((128, 128), pocket), 'textures', 'table', 'pocket_color.png')

    def cue(d, s):
        parts = ((0, 300, '2b1a12'), (300, 312, 'd9a441'), (312, 800, 'c99a5b'), (800, 832, 'f0e8d8'), (832, 840, '3f7fbf'))
        for x0, x1, color in parts:
            def half(x):
                return 14 - 8 * x / 840
            d.polygon([(x0 * s, (16 - half(x0)) * s), (x1 * s, (16 - half(x1)) * s),
                       (x1 * s, (16 + half(x1)) * s), (x0 * s, (16 + half(x0)) * s)], rgb(color))
            d.polygon([(x0 * s, (16 - half(x0) * 0.6) * s), (x1 * s, (16 - half(x1) * 0.6) * s),
                       (x1 * s, (16 - half(x1) * 0.2) * s), (x0 * s, (16 - half(x0) * 0.2) * s)], 
                      tuple(min(255, c + 34) for c in rgb(color)[:3]) + (255,))
    save(smooth((840, 32), cue), 'textures', 'table', 'cue_color.png')

    yy, xx = np.mgrid[0:80, 0:80] - 39.5
    away = np.sqrt(xx ** 2 + yy ** 2)
    alpha = (np.clip((38 - away) / 20, 0, 1) ** 1.3 * 150).astype(np.uint8)
    zero = np.zeros_like(alpha)
    save(Image.fromarray(np.dstack([zero, zero, zero, alpha]), 'RGBA'), 'textures', 'table', 'shadow_color.png')

    def ring(r, thick, size, color):
        def draw(d, s):
            c = size / 2
            d.ellipse([(c - r) * s, (c - r) * s, (c + r) * s, (c + r) * s], None, color, thick * s)
        return smooth((size, size), draw)
    # The shader draws the ball; its sprite only needs an image.
    save(Image.new('RGBA', (64, 64), (255, 255, 255, 255)), 'textures', 'table', 'ball_color.png')
    save(ring(28, 4, 64, (255, 255, 255, 255)), 'textures', 'table', 'ghost_color.png')
    save(ring(72, 7, 160, rgb('f4d58a')), 'textures', 'table', 'called_color.png')
    save(smooth((32, 8), lambda d, s: d.rounded_rectangle([0, 1 * s, 32 * s, 7 * s], 3 * s, (255, 255, 255, 255))),
         'textures', 'table', 'dash_color.png')
    save(smooth((20, 20), lambda d, s: circle(d, 10, 10, 9, rgb('e5484d'), s)), 'textures', 'table', 'dot_color.png')
    save(smooth((24, 24), lambda d, s: (circle(d, 12, 12, 11, rgb('4a2a18'), s), circle(d, 12, 12, 9, rgb('f4d58a'), s))),
         'textures', 'table', 'handle_color.png')

    def arc(d, s):                      # a quarter circle around the lower left corner
        d.arc([(8 - 112) * s, 8 * s, 120 * s, 232 * s], -90, 0, rgb('9aa7b3'), 5 * s)
        for angle in range(0, 91, 15):
            a = math.radians(angle)
            d.line([(8 + 100 * math.cos(a)) * s, (120 - 100 * math.sin(a)) * s,
                    (8 + 112 * math.cos(a)) * s, (120 - 112 * math.sin(a)) * s], rgb('9aa7b3'), 3 * s)
    save(smooth((128, 128), arc), 'textures', 'table', 'arc_color.png')


# -- Interface ---------------------------------------------------------------

def interface():
    def box(fill, edge, radius=14, alpha=255, thick=2):
        return smooth((48, 48), lambda d, s: d.rounded_rectangle(
            [0, 0, 48 * s - 1, 48 * s - 1], radius * s, rgb(fill, alpha), rgb(edge), thick * s))
    for name, image in {
        'panel': box('1a1f26', 'd9a441', alpha=244),
        'button-normal': box('28303a', '4a5663'),
        'button-hover': box('36414e', 'd9a441'),
        'button-pressed': box('171c22', 'd9a441'),
        'button-chosen': box('6b4f1e', 'f4d58a'),
        'button-disabled': box('1d2228', '2d343c'),
        'field': box('0f1216', '39434e', 10),
        'fill': box('d9a441', 'f4d58a', 10),
        'handle': box('eef2f5', '4a5663', 23),
        'white': Image.new('RGBA', (48, 48), (255, 255, 255, 255)),
    }.items():
        save(image, 'textures', 'ui', name + '_color.png')
    save(smooth((48, 48), lambda d, s: d.line([(10 * s, 25 * s), (20 * s, 35 * s), (38 * s, 13 * s)], rgb('f4d58a'), 6 * s)),
         'textures', 'ui', 'check_color.png')
    save(smooth((16, 16), lambda d, s: d.rounded_rectangle([1 * s, 3 * s, 15 * s, 13 * s], 2 * s, (255, 255, 255, 255))),
         'textures', 'ui', 'confetti_color.png')

    def trophy(d, s):
        gold, light, dark = rgb('d9a441'), rgb('f4d58a'), rgb('7a5418')
        for x0, x1 in ((22, 98), (158, 234)):
            d.ellipse([x0 * s, 44 * s, x1 * s, 120 * s], None, gold, 13 * s)
        d.polygon([(66 * s, 26 * s), (190 * s, 26 * s), (178 * s, 104 * s), (142 * s, 146 * s),
                   (114 * s, 146 * s), (78 * s, 104 * s)], gold)
        d.polygon([(80 * s, 34 * s), (102 * s, 34 * s), (108 * s, 130 * s), (90 * s, 100 * s)], light)
        d.rounded_rectangle([58 * s, 18 * s, 198 * s, 34 * s], 7 * s, light)
        d.rectangle([116 * s, 146 * s, 140 * s, 190 * s], gold)
        d.rounded_rectangle([88 * s, 186 * s, 168 * s, 204 * s], 6 * s, light)
        d.rounded_rectangle([72 * s, 204 * s, 184 * s, 240 * s], 8 * s, dark)
    save(smooth((256, 256), trophy), 'textures', 'ui', 'trophy_color.png')


def cursors():
    arrow = [(2, 1), (2, 25), (8, 19), (12, 29), (17, 27), (13, 17), (22, 17)]
    hand = [(11, 2), (15, 2), (16, 13), (27, 16), (27, 23), (23, 31), (11, 31), (4, 21), (6, 18), (11, 21)]
    for name, points in (('arrow', arrow), ('hand', hand)):
        def draw(d, s, points=points):
            shape = [(x * s, y * s) for x, y in points]
            d.polygon(shape, rgb('eef2f5'))
            d.line(shape + shape[:2], rgb('0f1216'), 2 * s, 'curve')
        save(smooth((32, 32), draw), 'cursors', name + '.png')


# -- Sounds ------------------------------------------------------------------

RATE = 44100
rng = np.random.default_rng(3)


def seconds(length):
    return np.arange(int(RATE * length)) / RATE


def tone(freq, length, decay, harmonics=(1,)):
    t = seconds(length)
    return sum(a * np.sin(2 * np.pi * freq * (i + 1) * t) for i, a in enumerate(harmonics)) * np.exp(-t * decay)


def noise(length, decay, low):
    """Noise that dies away; `low` from 0 (bright) to 1 (dull)."""
    x = rng.standard_normal(int(RATE * length))
    if low:
        keep = np.exp(-np.arange(400) * (1 - low) * 0.6)
        x = np.convolve(x, keep / np.sqrt((keep ** 2).sum()))[:len(x)]
    return x * np.exp(-seconds(length) * decay) * 0.3


def mix(*parts):
    """Parts are (start in seconds, samples)."""
    out = np.zeros(max(int(at * RATE) + len(x) for at, x in parts))
    for at, x in parts:
        out[int(at * RATE):int(at * RATE) + len(x)] += x
    return out


def write(samples, peak_db, *path):
    file = os.path.join(ASSETS, *path)
    os.makedirs(os.path.dirname(file), exist_ok=True)
    samples = samples / np.abs(samples).max() * 10 ** (peak_db / 20)
    fade = min(len(samples) // 8, 400)
    samples[-fade:] *= np.linspace(1, 0, fade)
    with wave.open(file, 'wb') as f:
        f.setnchannels(1)
        f.setsampwidth(2)
        f.setframerate(RATE)
        f.writeframes((samples * 32767).astype('<i2').tobytes())
    return file


def sounds():
    def sfx(name, peak, *parts):
        write(mix(*parts), peak, 'audio', 'sfx', name + '.wav')
    sfx('cue', -3, (0, tone(620, 0.12, 60, (1, 0.5, 0.2))), (0, noise(0.05, 120, 0.5)))
    sfx('ball', -3, (0, tone(2350, 0.09, 90, (1, 0.35, 0.3))), (0, tone(3900, 0.05, 140) * 0.5), (0, noise(0.01, 500, 0)))
    sfx('cushion', -3, (0, tone(95, 0.2, 26, (1, 0.4))), (0, noise(0.08, 60, 0.92)))
    sfx('pocket', -3, (0, tone(150, 0.2, 24, (1, 0.5))), (0, noise(0.07, 60, 0.9)),
        (0.13, tone(180, 0.12, 40)), (0.2, noise(0.6, 5, 0.95) * 0.5))
    sfx('foul', -6, (0, tone(196, 0.22, 9, (1, 0.5, 0.3))), (0.2, tone(147, 0.45, 7, (1, 0.5, 0.3))))
    sfx('chime', -8, (0, tone(784, 0.6, 7, (1, 0.2))), (0.1, tone(1175, 0.8, 6, (1, 0.2))))
    sfx('win', -4, *[(at, tone(f, 1.1 if at > 0.4 else 0.3, 3 if at > 0.4 else 7, (1, 0.5, 0.33, 0.2)))
                     for at, f in ((0, 523), (0.15, 659), (0.3, 784), (0.45, 1047), (0.45, 784), (0.45, 659))])
    sfx('hover', -14, (0, tone(1500, 0.04, 120)))
    sfx('click', -10, (0, tone(700, 0.07, 60, (1, 0.3))), (0, noise(0.02, 250, 0.3)))


def music():
    """A slow loop of soft chords, a walking bass and a brushed beat."""
    chords = [(146.8, (349.2, 440, 523.3, 659.3)), (98.0, (349.2, 440, 493.9, 587.3)),
              (130.8, (329.6, 392, 493.9, 587.3)), (110.0, (329.6, 392, 466.2, 554.4))]

    def pad(freq, length):
        t = seconds(length)
        wobble = 1 + 0.15 * np.sin(2 * np.pi * 4.5 * t)
        return (np.sin(2 * np.pi * freq * t) + 0.25 * np.sin(4 * np.pi * freq * t)) * wobble * np.exp(-t * 0.9) \
            * np.minimum(1, t * 60)
    for name, beat, brushes, loud in (('menu', 60 / 76, 1.0, -8), ('game', 60 / 62, 0.0, -14)):
        bars, total = 16, 16 * 4 * beat
        track = np.zeros(int(total * RATE))

        def put(at, x, track=track):
            """Tails run over the end into the beginning, so that the loop has no gap."""
            i = (int(at * RATE) + np.arange(len(x))) % len(track)
            np.add.at(track, i, x)
        for bar in range(bars):
            root, notes = chords[bar % 4]
            start = bar * 4 * beat
            for i, f in enumerate(notes):
                put(start + 0.02 * i, pad(f, 4 * beat) * 0.16)
                if brushes and bar % 2:
                    put(start + 2.5 * beat + 0.02 * i, pad(f, 2 * beat) * 0.09)
            for step, factor in enumerate((1, 1.25, 1.5, 1.122)):
                if brushes or step in (0, 2):
                    put(start + step * beat, tone(root * factor / 2, beat * 1.2, 3.2, (1, 0.4, 0.1)) * 0.5)
            melody = [notes[(bar * 3 + k) % 4] * 2 for k in range(3)]
            for k, f in enumerate(melody):
                if (bar + k) % 3:
                    put(start + (0.5 + 1.17 * k) * beat, tone(f, 1.6, 3, (1, 0.12)) * 0.07)
            for step in range(4):
                put(start + step * beat, noise(0.12, 40, 0.2) * 0.05 * brushes)
                if step % 2:
                    put(start + (step + 0.66) * beat, noise(0.08, 60, 0.1) * 0.035 * brushes)
        track = track / np.abs(track).max() * 10 ** (loud / 20)
        file = os.path.join(ASSETS, 'audio', 'music', name)
        os.makedirs(os.path.dirname(file), exist_ok=True)
        with wave.open(file + '.wav', 'wb') as f:
            f.setnchannels(1)
            f.setsampwidth(2)
            f.setframerate(RATE)
            f.writeframes((track * 32767).astype('<i2').tobytes())
        subprocess.run(['ffmpeg', '-y', '-loglevel', 'error', '-i', file + '.wav', '-c:a', 'libvorbis', '-q:a', '3',
                        '-fflags', '+bitexact', file + '.ogg'], check=True)
        os.remove(file + '.wav')


PARTS = {'balls': balls, 'table': table, 'ui': interface, 'cursors': cursors, 'sounds': sounds, 'music': music}
if __name__ == '__main__':
    for part in sys.argv[1:] or PARTS:
        PARTS[part]()
