"""Enemies atlas: moss slime, cave bat, bone knight, spitter plant, fire
wisp and the stone golem (spec/26_genie_app_and_demos DESIGN.md 5.4).

All original designs. The bone knight reuses the characters' humanoid rig
(skeleton style); the golem is the same rig scaled up in a 128 px frame.
"""

import math

import numpy as np

from characters import ACTIONS, DIRS, Pose, Style, humanoid, pose_for, save_humanoid_set
from pixelkit import Canvas, atlas_dir, clear_dir, frame_name, value_noise, write_atlas_meta

ATLAS = "enemies"
WORLD_BUDGET = 0.10


def _shadow(c, cx, cy, rx):
    c.dome(cx, cy, rx, max(2, rx * 0.22), "foliage", shade=0.0, height=0.3, light=0)


# ── Moss slime ───────────────────────────────────────────────────────────────


def slime(action: str, frame: int, frames: int) -> Canvas:
    c = Canvas(48, 48, base_row=44)
    t = frame / frames
    squash, lift, alpha, flash, melt = 1.0, 0.0, 1.0, 0.0, 0.0
    if action == "idle":
        squash = 1 + 0.07 * math.sin(2 * math.pi * t)
    elif action == "move":
        hop = math.sin(math.pi * t)
        squash = 1.15 - 0.3 * hop if t < 0.15 or t > 0.85 else 0.85
        lift = 9 * hop
    elif action == "attack":
        squash = 1.25 - 0.5 * math.sin(math.pi * t)
        lift = 4 * math.sin(math.pi * t)
    elif action == "hurt":
        squash, flash = 1.2, 1.0 - frame / frames
    elif action == "death":
        melt = t
        squash = 1 + 1.2 * t
    w, h = 16 * squash, 13 / squash * (1 - 0.7 * melt)
    _shadow(c, 24, 44, 15 * (1 - 0.3 * lift / 9))
    cy = 44 - h - lift
    c.dome(24, cy, w, h, "slime", 0.55, strength=1.2)
    moss = value_noise(48, 48, 5, "moss") > 0.55
    top = (c.ramp == c._ramp_ids["slime"]) & (np.arange(48)[:, None] < cy - h * 0.2) & moss
    c.paint(top, "grass", 0.5, c.height + 1, 0.8)
    if melt < 0.6:
        for ex in (-5, 5):
            c.dome(24 + ex * squash, cy - h * 0.15, 2.6, 3.2 / squash, "ui", 0.95, height=h + 2, emit=True)
            c.pixel(24 + ex * squash, cy - h * 0.05, "ui", 0.0, height=h + 2)
    c.dome(24 - 7 * squash, cy - h * 0.55, 2.5, 1.6, "slime", 1.0, height=h + 1)  # glint
    if flash:
        m = c.ramp >= 0
        c.shade[m] = c.shade[m] * (1 - 0.6 * flash) + 0.6 * flash
    return c


# ── Cave bat ─────────────────────────────────────────────────────────────────


def bat(action: str, frame: int, frames: int) -> Canvas:
    c = Canvas(48, 48, base_row=46)
    t = frame / frames
    flap = math.sin(2 * math.pi * t * (2 if action == "attack" else 1))
    y = 18 + (6 * math.sin(math.pi * t) if action == "attack" else 1.5 * math.sin(2 * math.pi * t))
    flash = 1 - frame / frames if action == "hurt" else 0
    if action == "death":
        y = 18 + 24 * t
        flap = -0.6
    _shadow(c, 24, 46, 8)
    for side in (-1, 1):
        tip_y = y - 10 * flap
        pts = [(24 + side * 4, y - 2), (24 + side * 21, tip_y), (24 + side * 17, y + 4), (24 + side * 12, y + 1),
               (24 + side * 8, y + 6)]
        c.polygon(pts, "purple", 0.35, height=2, strength=1.2)
    c.dome(24, y, 6, 7, "purple", 0.5, strength=1.2)
    for side in (-1, 1):
        c.polygon([(24 + side * 2, y - 5), (24 + side * 5, y - 12), (24 + side * 6, y - 4)], "purple", 0.45,
                  height=3)
        c.rect(24 + side * 2.5 - 1, y - 2, 24 + side * 2.5 + 1, y, "red", 0.9, height=7, emit=True)
    c.pixel(23, y + 3, "ui", 0.95, height=7)
    c.pixel(25, y + 3, "ui", 0.95, height=7)
    if flash:
        m = c.ramp >= 0
        c.shade[m] = c.shade[m] * (1 - 0.6 * flash) + 0.6 * flash
    return c


# ── Spitter plant ────────────────────────────────────────────────────────────


def plant(action: str, frame: int, frames: int) -> Canvas:
    c = Canvas(48, 64, base_row=60)
    t = frame / frames
    sway = 2 * math.sin(2 * math.pi * t)
    gape = 0.0
    if action == "attack":
        gape = max(0.0, math.sin(math.pi * min(1, t * 1.4)))
        sway = -3 * gape
    flash = 1 - frame / frames if action == "hurt" else 0
    wilt = t if action == "death" else 0
    _shadow(c, 24, 60, 14)
    for side in (-1, 1):
        c.polygon([(24, 58), (24 + side * 16, 50), (24 + side * 12, 60)], "foliage", 0.5, height=3)
    hx, hy = 24 + sway + wilt * 10, 26 + wilt * 22
    c.capsule(24, 58, hx, hy + 8, 3, "foliage", 0.45, strength=1.2)
    c.dome(hx, hy, 11, 10, "red", 0.55, strength=1.1)
    for k in range(5):
        a = k / 5 * 2 * math.pi
        c.dome(hx + math.cos(a) * 9, hy + math.sin(a) * 8, 2.2, 2.2, "gold", 0.75, height=11)
    c.dome(hx, hy + 2, 6, 2 + 4 * gape, "red", 0.1, height=4)
    if gape > 0.5:
        c.dome(hx + 0, hy + 2, 2.5, 2.5, "slime", 0.8, height=6)
    if flash:
        m = c.ramp >= 0
        c.shade[m] = c.shade[m] * (1 - 0.6 * flash) + 0.6 * flash
    return c


# ── Fire wisp (emissive) ─────────────────────────────────────────────────────


def wisp(action: str, frame: int, frames: int) -> Canvas:
    c = Canvas(32, 48, base_row=46)
    t = frame / frames
    ph = 2 * math.pi * t
    size = 1.0 + (0.3 * math.sin(math.pi * t) if action == "attack" else 0.0)
    if action == "death":
        size = 1 - t
    if size <= 0.05:
        return c
    cy = 26 + 1.5 * math.sin(ph)
    for ramp, sh, k in (("lava", 0.55, 1.0), ("flame", 0.7, 0.75), ("flame", 0.98, 0.45)):
        r = 9 * size * k
        pts = [(16 - r, cy + r * 0.3), (16 - r * 0.6, cy - r * 0.6), (16 + math.sin(ph) * 2, cy - r * 2.0),
               (16 + r * 0.6, cy - r * 0.6), (16 + r, cy + r * 0.3), (16, cy + r * 1.1)]
        c.polygon(pts, ramp, sh, height=1, bulge=False, emit=True)
    for ex in (-3, 3):
        c.rect(16 + ex * size - 1, cy - 1, 16 + ex * size + 1, cy + 2, "lava", 0.1, height=2, emit=True)
    return c


# ── Build ────────────────────────────────────────────────────────────────────

BONE_KNIGHT = Style(skin="bone", hair="steel", tunic="steel", trim="red", legs="bone", boots="steel",
                    hair_style="helm", weapon="sword", shield=True, skeleton=True)
GOLEM = Style(skin="stone", hair="stone", tunic="stone", trim="crystal", legs="stone", boots="stone",
              hair_style="bald", bulk=1.6, scale=1.85)


def _golem(direction, pose) -> Canvas:
    """The golem: the humanoid rig at 1.85x in a 128 px frame."""
    import characters
    old = (characters.SIZE, characters.FEET)
    characters.SIZE, characters.FEET = 128, 122
    try:
        c = humanoid(GOLEM, direction, pose)
    finally:
        characters.SIZE, characters.FEET = old
    # Glowing crystal core on the chest, cracks across the stone.
    n = value_noise(c.w, c.h, 9, "golem")
    stone = c.ramp == c._ramp_ids["stone"]
    c.shade[stone & (n > 0.72)] -= 0.25
    return c


def build() -> None:
    out = atlas_dir(ATLAS)
    clear_dir(out)

    def save(c, name):
        c.save(out, name, depth_budget=WORLD_BUDGET)

    simple = {"slime": (slime, {"idle": 6, "move": 8, "attack": 8, "hurt": 3, "death": 8}),
              "bat": (bat, {"fly": 6, "attack": 8, "hurt": 3, "death": 8}),
              "plant": (plant, {"idle": 6, "attack": 8, "hurt": 3, "death": 8}),
              "wisp": (wisp, {"idle": 6, "attack": 8, "death": 8})}
    for name, (fn, actions) in simple.items():
        for action, frames in actions.items():
            for f in range(frames):
                save(fn("idle" if action == "fly" else action, f, frames), frame_name(name, action, f + 1))
        save(fn("idle", 0, 6), name)
    save_humanoid_set(out, "knight", BONE_KNIGHT, {"idle": 6, "walk": 8, "attack": 8, "hurt": 3}, death_frames=10)
    for action, frames in {"idle": 6, "walk": 8, "attack": 8}.items():
        for f in range(frames):
            # No weapon: the golem attacks with a two-armed slam (the cast pose).
            pose = pose_for("cast" if action == "attack" else action, f % 6 if action == "attack" else f,
                            6 if action == "attack" else frames)
            save(_golem("down", pose), frame_name("golem", action, f + 1))
    for f in range(3):
        save(_golem("down", pose_for("hurt", f, 3)), frame_name("golem", "hurt", f + 1))
    for f in range(12):
        # Crumples to ~50 degrees: a full fall would leave its 128 px frame.
        save(_golem("down", Pose(fall=min(0.55, (f + 1) / 14))), frame_name("golem", "death", f + 1))
    save(_golem("down", Pose()), "golem")
    write_atlas_meta(ATLAS, feet=("bat", "golem", "knight", "plant", "slime", "wisp"))  # sort by their feet
