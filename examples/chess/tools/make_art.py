#!/usr/bin/env python3
"""Draws the chess example's own art and sounds: the interface, the mouse
cursors, the effects and the music. The board, the pieces and the markers come
from an art pack instead (import_art.py).

    python3 examples/chess/tools/make_art.py

Needs Pillow, and ffmpeg for the music. Writes PNG, WAV and OGG files under
assets/; docs/ART_GUIDE.md says what each one must look like."""
import math
import os
import random
import struct
import subprocess
import wave

from PIL import Image, ImageDraw

ASSETS = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'assets')


def rgb(text):
    return tuple(int(text[i:i + 2], 16) for i in (0, 2, 4)) + (255,)


def save(image, *path):
    file = os.path.join(ASSETS, *path)
    os.makedirs(os.path.dirname(file), exist_ok=True)
    image.save(file)


def shade(color, amount):
    return tuple(max(0, min(255, c + amount)) for c in color[:3]) + (255,)


# -- Interface ---------------------------------------------------------------

def frame(size, fill, edge, top, bottom):
    image = Image.new('RGBA', (size, size), rgb(fill))
    d = ImageDraw.Draw(image)
    d.rectangle([0, 0, size - 1, size - 1], None, rgb(edge))
    d.line([1, 1, size - 2, 1], rgb(top))
    d.line([1, size - 2, size - 2, size - 2], rgb(bottom))
    for corner in ((0, 0), (size - 1, 0), (0, size - 1), (size - 1, size - 1)):
        image.putpixel(corner, (0, 0, 0, 0))
    return image


def interface():
    for name, colors in {
        'panel': ('2a2233', '120d18', '4a3d57', '1c1623'),
        'button-normal': ('5a4260', '1a121f', '83668a', '3d2b43'),
        'button-hover': ('7a5a78', '1a121f', 'ab86a4', '523a55'),
        'button-pressed': ('3d2b43', '1a121f', '2c1e31', '5a4260'),
        'button-chosen': ('8a6a34', '1a121f', 'c49a4d', '63491f'),
        'button-disabled': ('38303d', '1a121f', '443b49', '2d2631'),
        'field': ('17111c', '6d5673', '0d0911', '251c2c'),
        'fill': ('e0a94a', '7a4f1a', 'f7d487', 'b67c2b'),
        'handle': ('f0dfc0', '4a3a2c', 'ffffff', 'b89a6c'),
        'white': ('ffffff', 'ffffff', 'ffffff', 'ffffff'),
    }.items():
        image = frame(12, *colors)
        if name == 'white':
            image = Image.new('RGBA', (12, 12), (255, 255, 255, 255))
        save(image, 'textures', 'ui', f'{name}_color.png')
    check = Image.new('RGBA', (12, 12))
    ImageDraw.Draw(check).line([2, 6, 4, 9, 9, 2], rgb('f7d487'), 2)
    save(check, 'textures', 'ui', 'check_color.png')
    crown = Image.new('RGBA', (32, 24))
    d = ImageDraw.Draw(crown)
    d.polygon([(4, 20), (2, 6), (9, 13), (16, 2), (23, 13), (30, 6), (28, 20)], rgb('f2b632'), rgb('5a3410'))
    d.rectangle([4, 17, 28, 21], rgb('d98f1f'), rgb('5a3410'))
    for x in (9, 16, 23):
        d.rectangle([x - 1, 18, x, 19], rgb('c23b3b'))
    save(crown, 'textures', 'ui', 'crown_color.png')
    # The menu's background: a dark checkered floor.
    back = Image.new('RGBA', (320, 180), rgb('1d1726'))
    d = ImageDraw.Draw(back)
    for row in range(12):
        near = row / 11
        y0, y1 = 90 + 90 * near ** 1.6, 90 + 90 * ((row + 1) / 11) ** 1.6
        width = 18 + 44 * near
        for col in range(-12, 12):
            if (row + col) % 2:
                d.rectangle([160 + col * width, y0, 160 + (col + 1) * width - 1, y1], shade(rgb('2c2238'), int(14 * near)))
    save(back, 'textures', 'ui', 'background_color.png')


# -- Mouse cursors: 16 x 16, shown twice as large ---------------------------

INK = {'#': '1a121f', 'o': 'f7e8c8', 's': 'd2ab74', 'g': 'e0a94a', 'w': 'ffffff', 'b': '7a4f1a'}
ARROW = '''
#...............
##..............
#o#.............
#oo#............
#ooo#...........
#oooo#..........
#ooooo#.........
#oooooo#........
#ooooooo#.......
#oooooooo#......
#ooooos###......
#oo#oos#........
#s#.#oos#.......
##..#oos#.......
.....#oos#......
......###.......
'''
HAND = '''
.....##.........
....#oo#........
....#oo#........
....#oo#........
....#oo###......
....#oo#oo##....
....#oo#oo#o#...
.##.#ooooo#oo#..
#oo##oooooooo#..
#soo#oooooooo#..
.#sooooooooos#..
..#soooooooos#..
..#sooooooos#...
...#sooooos#....
...#ggggggb#....
...#########....
'''
GLASS = '''
...##########...
...#gggggggb#...
...##########...
....#wwwwww#....
....#wwwwww#....
....#wwwwww#....
.....#wwww#.....
......#ww#......
......#ww#......
.....#wwww#.....
....#wwwwww#....
....#wwwwww#....
....#wwwwww#....
...##########...
...#gggggggb#...
...##########...
'''


def drawing(text):
    image = Image.new('RGBA', (16, 16))
    for y, line in enumerate(text.split()):
        for x, c in enumerate(line):
            if c != '.':
                image.putpixel((x, y), rgb(INK[c]))
    return image


def cursors():
    save(drawing(ARROW), 'cursors', 'arrow.png')
    save(drawing(HAND), 'cursors', 'hand.png')
    # The hourglass runs out in six frames and turns over in two.
    glass, sand = drawing(GLASS), rgb('e0a94a')
    inside = [(x, y) for y in range(3, 13) for x in range(4, 12) if glass.getpixel((x, y)) == rgb(INK['w'])]
    top = [p for p in inside if p[1] < 8]
    bottom = sorted((p for p in inside if p[1] >= 8), key=lambda p: (-p[1], abs(p[0] - 7.5)))
    frames = []
    for i in range(6):
        image = glass.copy()
        for x, y in top[len(top) * i // 5:]:
            image.putpixel((x, y), sand)
        for x, y in bottom[:len(top) * i // 5]:
            image.putpixel((x, y), sand)
        if i < 5:                           # the falling grain
            image.putpixel((7, 8 + i % 2), sand)
        frames.append(image)
    for angle in (45, 90):
        frames.append(frames[5].rotate(-angle, Image.NEAREST))
    for i, image in enumerate(frames):
        save(image, 'cursors', 'wait', f'wait_{i + 1:02}.png')


# -- Sound -------------------------------------------------------------------

RATE = 22050


def note(name):
    step = {'C': -9, 'D': -7, 'E': -5, 'F': -4, 'G': -2, 'A': 0, 'B': 2}[name[0]]
    step += name.count('#') - name.count('b')
    return 440.0 * 2 ** (step / 12 + int(name[-1]) - 4)


def tone(buffer, start, seconds, frequency, volume, shape='sine', decay=6.0, attack=0.004):
    first = int(start * RATE)
    for i in range(int(seconds * RATE)):
        if first + i >= len(buffer):
            break
        t = i / RATE
        phase = frequency * t % 1
        if shape == 'sine':
            v = math.sin(2 * math.pi * phase)
        elif shape == 'triangle':
            v = 4 * abs(phase - 0.5) - 1
        else:               # a plucked string: overtones that die sooner
            v = sum(math.sin(2 * math.pi * phase * k) / k * math.exp(-t * decay * k * 0.4) for k in (1, 2, 3, 4))
        fade = min(1.0, t / attack) * min(1.0, (seconds - t) / 0.02)
        buffer[first + i] += volume * v * fade * math.exp(-t * decay)


def knock(buffer, start, pitch, volume, seed=1):
    rnd = random.Random(seed)
    tone(buffer, start, 0.12, pitch, volume, 'sine', 38, 0.001)
    tone(buffer, start, 0.08, pitch * 2.7, volume * 0.5, 'sine', 60, 0.001)
    first, last = int(start * RATE), 0.0
    for i in range(int(0.03 * RATE)):
        last = 0.6 * last + 0.4 * rnd.uniform(-1, 1)
        buffer[first + i] += volume * 0.8 * last * math.exp(-i / RATE * 120)


def write(buffer, name, folder='sfx', peak=0.7):
    top = max(abs(v) for v in buffer) or 1
    data = b''.join(struct.pack('<h', int(v / top * peak * 32767)) for v in buffer)
    file = os.path.join(ASSETS, 'audio', folder, name + '.wav')
    os.makedirs(os.path.dirname(file), exist_ok=True)
    with wave.open(file, 'wb') as out:
        out.setnchannels(1)
        out.setsampwidth(2)
        out.setframerate(RATE)
        out.writeframes(data)
    return file


def sounds():
    def new(seconds):
        return [0.0] * int(seconds * RATE)
    b = new(0.10); knock(b, 0, 900, 0.5); write(b, 'select', peak=0.35)
    b = new(0.18); knock(b, 0, 320, 1); write(b, 'move', peak=0.7)
    b = new(0.25); knock(b, 0, 200, 1, 2); knock(b, 0.05, 420, 0.6, 3); write(b, 'capture', peak=0.85)
    b = new(0.35); knock(b, 0, 320, 1); knock(b, 0.13, 280, 1, 4); write(b, 'castle', peak=0.7)
    b = new(0.05); tone(b, 0, 0.04, 1800, 1, 'sine', 90, 0.001); write(b, 'hover', peak=0.15)
    b = new(0.10); knock(b, 0, 1200, 1, 5); write(b, 'click', peak=0.45)
    for name, melody, step, peak in (
        ('promote', 'E5 G5 C6', 0.09, 0.5), ('check', 'A4 D5', 0.10, 0.6), ('join', 'G4 C5 E5', 0.09, 0.5),
        ('leave', 'E5 C5 G4', 0.09, 0.5), ('win', 'C5 E5 G5 G5 C6', 0.15, 0.7), ('draw', 'E4 A4 C5', 0.02, 0.5)):
        names = melody.split()
        b = new(step * len(names) + 0.9)
        for i, n in enumerate(names):
            tone(b, i * step, 0.9, note(n), 0.6, 'pluck', 4)
            if name == 'win':
                tone(b, i * step, 0.5, note(n) / 2, 0.3, 'triangle', 5)
        write(b, name, peak=peak)


def music(name, chords, melody, beat):
    """A loop: one bar of four beats for each chord, the ends joined."""
    length = len(chords) * 4 * beat
    b = [0.0] * int((length + 2) * RATE)
    for bar, chord in enumerate(chords):
        notes = chord.split()
        start = bar * 4 * beat
        tone(b, start, 3.5 * beat, note(notes[0]) / 2, 0.35, 'triangle', 0.8, 0.02)
        for i in range(8):
            tone(b, start + i * beat / 2, 1.6 * beat, note(notes[(0, 1, 2, 1, 2, 1, 2, 1)[i] % len(notes)]), 0.16, 'pluck', 2.2)
    time = 0
    for item in melody.split():
        n, beats = item.split(':')
        if n != '-':
            tone(b, time, float(beats) * beat + 0.5, note(n), 0.3, 'pluck', 1.6, 0.01)
        time += float(beats) * beat
    size = int(length * RATE)
    for i in range(size, len(b)):   # what still sounds at the end starts the loop
        b[i - size] += b[i]
    file = write(b[:size], name, 'music', 0.55)
    subprocess.run(['ffmpeg', '-y', '-loglevel', 'error', '-i', file, '-c:a', 'libvorbis', '-q:a', '3',
                    file[:-4] + '.ogg'], check=True)
    os.remove(file)


def main():
    interface()
    cursors()
    sounds()
    music('menu', ['A3 C4 E4', 'F3 A3 C4', 'C4 E4 G4', 'G3 B3 D4'] * 2,
          'E5:2 A5:1 G5:1 F5:3 -:1 E5:2 G5:1 E5:1 D5:4 C5:2 E5:1 A4:1 C5:3 -:1 E5:1 D5:1 C5:1 D5:1 B4:4', 0.62)
    music('game', ['D3 A3 F4', 'Bb2 F3 D4', 'F3 C4 A4', 'C3 G3 E4', 'G3 Bb3 D4', 'D3 A3 F4', 'A2 E3 C#4', 'D3 A3 F4'],
          'A4:3 F4:1 D4:4 C5:2 A4:2 G4:4 Bb4:2 A4:1 G4:1 F4:4 E4:2 G4:2 D4:4', 0.8)


if __name__ == '__main__':
    main()
