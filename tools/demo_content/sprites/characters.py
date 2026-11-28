"""Characters atlas: the hero and three villagers, from one parametric
humanoid rig (spec/26_genie_app_and_demos DESIGN.md 5.4).

Every frame is 64x64 with the feet on row 60. Directions are drawn
explicitly (down/up/left/right) -- never mirrored at runtime, since a
mirrored normal map would light the wrong side.
"""

import math
from dataclasses import dataclass, field
from typing import Dict, List, Optional, Tuple

from pixelkit import Canvas, atlas_dir, clear_dir, frame_name, write_atlas_meta

ATLAS = "characters"
SIZE = 64
FEET = 60
WORLD_BUDGET = 0.10
DIRS = ["down", "up", "left", "right"]


@dataclass
class Style:
    """What a humanoid looks like (palette ramps and proportions)."""
    skin: str = "skin"
    hair: str = "wood"
    tunic: str = "blue"
    trim: str = "red"
    legs: str = "wood"
    boots: str = "dirt"
    hair_style: str = "short"   # short | long | bald | hood | helm | skull
    beard: bool = False
    weapon: Optional[str] = None  # sword | staff | None
    shield: bool = False
    scale: float = 1.0           # body scale around the feet
    bulk: float = 1.0            # torso/limb thickness
    skeleton: bool = False       # bone limbs (bone knight)


@dataclass
class Pose:
    """Limb offsets for one frame (pixels, before scale)."""
    bob: float = 0.0
    lean: float = 0.0             # +: toward facing
    leg: float = 0.0              # -1..1 stride phase
    arm_l: Tuple[float, float] = (0.0, 0.0)
    arm_r: Tuple[float, float] = (0.0, 0.0)
    weapon_angle: Optional[float] = None  # radians, 0 = facing direction
    arms_up: float = 0.0          # 0..1 (cast)
    flash: float = 0.0            # hurt tint
    fall: float = 0.0             # death 0..1
    mouth: bool = False           # talking


# ── Animation library ────────────────────────────────────────────────────────

ACTIONS: Dict[str, int] = {"idle": 6, "walk": 8, "run": 8, "attack": 8, "cast": 6, "hurt": 3}


def pose_for(action: str, frame: int, frames: int) -> Pose:
    t = frame / frames
    ph = 2 * math.pi * t
    if action == "idle":
        return Pose(bob=round(math.sin(ph) * 0.8), arm_l=(0, math.sin(ph) * 0.5), arm_r=(0, math.sin(ph) * 0.5))
    if action in ("walk", "run"):
        amp = 1.0 if action == "walk" else 1.5
        s = math.sin(ph)
        return Pose(bob=-abs(math.cos(ph)) * (1 if action == "walk" else 2), leg=s * amp,
                    arm_l=(s * 3 * amp, 0), arm_r=(-s * 3 * amp, 0), lean=1.5 if action == "run" else 0)
    if action == "attack":
        # wind-up (0..0.3), swing (0.3..0.6), recover.
        if t < 0.3:
            a = -1.9 + t / 0.3 * 0.3
        elif t < 0.6:
            a = -1.6 + (t - 0.3) / 0.3 * 3.2
        else:
            a = 1.6 - (t - 0.6) / 0.4 * 1.2
        return Pose(weapon_angle=a, lean=1.5 if 0.3 <= t < 0.7 else 0, leg=0.4 if t > 0.3 else 0)
    if action == "cast":
        up = math.sin(min(1.0, t * 1.6) * math.pi / 2)
        return Pose(arms_up=up, bob=-up)
    if action == "hurt":
        return Pose(lean=-2.5, flash=1.0 if frame == 0 else 0.5, bob=0)
    if action == "talk":
        return Pose(mouth=frame % 2 == 0, bob=round(math.sin(ph) * 0.5), arm_r=(1.5 * math.sin(ph), -2))
    raise ValueError(action)


# ── Rig ──────────────────────────────────────────────────────────────────────


def _xy(direction: str, forward: float, side: float) -> Tuple[float, float]:
    """Screen offset of a (forward, side) step for a facing direction."""
    return {"down": (side, forward), "up": (-side, -forward), "left": (-forward, side),
            "right": (forward, -side)}[direction]


def humanoid(style: Style, direction: str, pose: Pose) -> Canvas:
    c = Canvas(SIZE, SIZE, base_row=FEET)
    s = style.scale
    cx = SIZE / 2
    side_view = direction in ("left", "right")
    fdx, fdy = _xy(direction, 1, 0)

    def P(x, y):
        """Rig coordinates (feet-origin, y up negative) -> canvas."""
        return cx + x * s, FEET + y * s

    if pose.fall > 0:
        return _fallen(style, direction, pose.fall)

    c.dome(cx, FEET, 11 * s, 3 * s, "foliage", shade=0.0, height=0.3, light=0)  # shadow
    lean_x, lean_y = fdx * pose.lean, fdy * pose.lean * 0.5
    hip_y = -16 + pose.bob
    torso_top = -32 + pose.bob
    limb = (2.6 if not style.skeleton else 1.6) * style.bulk

    # Legs: stride along the facing axis.
    for sign, phase in ((-1, pose.leg), (1, -pose.leg)):
        if side_view:
            foot = (fdx * phase * 5 + sign * 1.0, 0)
            hip = (sign * 1.5 + lean_x * 0.3, hip_y)
        else:
            foot = (sign * 4, -abs(phase) * 2 if phase * fdy < 0 else 0)
            hip = (sign * 3.5, hip_y)
        x0, y0 = P(*hip)
        x1, y1 = P(foot[0], foot[1] - 2)
        c.capsule(x0, y0, x1, y1, limb * s, "bone" if style.skeleton else style.legs, 0.45)
        bx, by = P(foot[0] + fdx * 1, foot[1] - 1)
        c.dome(bx, by, 3.2 * s, 2.2 * s, style.boots, 0.4, height=2)

    def arm(which: int, offset: Tuple[float, float], behind: bool):
        side_x = which * (7.5 * style.bulk if not side_view else 2)
        sh = (side_x + lean_x, torso_top + 3 + lean_y)
        if pose.arms_up > 0:
            hand = (side_x * 0.8 + fdx * 6 * pose.arms_up, torso_top + 6 - 14 * pose.arms_up)
        else:
            hand = (side_x + offset[0] * (fdx if side_view else 0.3) + lean_x,
                    torso_top + 15 + offset[1] + (offset[0] * fdy * 0.3 if not side_view else 0))
        x0, y0 = P(*sh)
        x1, y1 = P(*hand)
        c.capsule(x0, y0, x1, y1, limb * 0.9 * s, "bone" if style.skeleton else style.tunic, 0.5)
        hx, hy = P(*hand)
        c.dome(hx, hy, 2.2 * s, 2.2 * s, "bone" if style.skeleton else style.skin, 0.6, height=2)
        return hand

    back_arm, front_arm = (-1, 1)
    if direction == "up":
        hand_r = arm(1, pose.arm_r, False)
        arm(-1, pose.arm_l, False)
    elif side_view:
        arm(-1 if direction == "right" else 1, pose.arm_l, True)

    # Torso.
    tx0, ty0 = P(lean_x, torso_top + lean_y)
    tx1, ty1 = P(lean_x * 0.5, hip_y + 1)
    tw = (8 if not side_view else 5.5) * style.bulk
    if style.skeleton:
        c.capsule(tx0, ty0, tx1, ty1, 2.0 * s, "bone", 0.55)
        for k in range(3):
            ry = ty0 + (3 + 4 * k) * s
            c.capsule(tx0 - tw * 0.8 * s, ry, tx0 + tw * 0.8 * s, ry, 1.2 * s, "bone", 0.6)
        c.box(tx0 - tw * s, ty0 - 2 * s, tx0 + tw * s, ty0 + 8 * s, "steel", 0.55, bevel=2, height=4)
    else:
        c.capsule(tx0, ty0 + tw * 0.4 * s, tx1, ty1 - 2 * s, tw * s, style.tunic, 0.55, strength=0.8)
        c.rect(tx1 - tw * s, ty1 - 3 * s, tx1 + tw * s, ty1 - 1 * s, style.trim, 0.5, height=tw * 0.9)

    if direction == "down":
        arm(-1, pose.arm_l, False)
        hand_r = arm(1, pose.arm_r, False)
    elif side_view:
        hand_r = arm(1 if direction == "right" else -1, pose.arm_r, False)
    elif direction == "up":
        pass

    # Head.
    head_y = torso_top - 8 + lean_y * 0.5
    hx, hy = P(lean_x * 1.2, head_y)
    hr = 8.5 * s
    face = "bone" if style.hair_style == "skull" or style.skeleton else style.skin
    c.dome(hx, hy, hr, hr * 0.95, face, 0.6, strength=1.2)
    _hair(c, style, direction, hx, hy, hr, s)
    if direction != "up":
        ex = [-3, 3] if direction == "down" else [3 * fdx]
        for e in ex:
            eye = style.hair_style == "skull" or style.skeleton
            c.rect(hx + (e - 1) * s, hy, hx + (e + 1) * s, hy + 2 * s, "crystal" if eye else "ui",
                   0.95 if eye else 0.0, height=hr)
        if pose.mouth:
            mx = hx + (2.5 * fdx if side_view else 0)
            c.rect(mx - 1 * s, hy + 4 * s, mx + 1 * s, hy + 5 * s, "red", 0.2, height=hr)
        if style.beard:
            c.dome(hx + (2 * fdx if side_view else 0), hy + 6 * s, 5 * s, 4 * s, style.hair, 0.8, height=hr)

    # Weapon / shield.
    if style.shield and direction != "up":
        sx = hx + (-7 if direction == "down" else (-3 * fdx)) * s
        c.dome(sx, P(0, hip_y - 6)[1], 4.5 * s, 5.5 * s, "steel", 0.55, height=4, strength=1.6)
        c.dome(sx, P(0, hip_y - 6)[1], 1.8 * s, 1.8 * s, "gold", 0.8, height=5)
    if style.weapon and pose.weapon_angle is not None:
        _swing(c, style, direction, pose.weapon_angle, P(lean_x, torso_top + 6), s)
    elif style.weapon == "sword" and direction != "up":
        x0, y0 = P(*hand_r)
        c.capsule(x0, y0 + 1, x0 + fdx * 1, y0 + 9 * s, 1.0 * s, "steel", 0.8, z=4)
    elif style.weapon == "staff":
        x0, y0 = P(*hand_r)
        c.capsule(x0, y0 - 16 * s, x0, y0 + 10 * s, 1.1 * s, "wood", 0.5, z=4)
        c.dome(x0, y0 - 17 * s, 2.6 * s, 2.6 * s, "crystal", 0.85, height=5)
    if pose.arms_up > 0.5:
        ox, oy = P(fdx * 10, torso_top - 22)
        c.dome(ox, oy, 4 * s * pose.arms_up, 4 * s * pose.arms_up, "crystal", 0.95, height=8, emit=True)
    if pose.flash:
        m = c.ramp >= 0
        c.shade[m] = c.shade[m] * (1 - 0.6 * pose.flash) + 0.6 * pose.flash
    return c


def _hair(c, style, direction, hx, hy, hr, s):
    hs = style.hair_style
    if hs in ("bald", "skull"):
        return
    if hs == "helm":
        c.dome(hx, hy - 2 * s, hr * 1.08, hr * 0.85, "steel", 0.55, height=hr + 1, strength=1.8)
        c.rect(hx - hr, hy + 1 * s, hx + hr, hy + 2.5 * s, "steel", 0.35, height=hr + 1)
        return
    if hs == "hood":
        c.dome(hx, hy - 1 * s, hr * 1.15, hr * 1.05, style.hair, 0.5, height=hr + 1)
        if direction != "up":
            face_dx = {"down": 0, "left": -3, "right": 3}[direction] * s
            c.dome(hx + face_dx, hy + 1.5 * s, hr * 0.62, hr * 0.62, style.skin, 0.55, height=hr + 2)
        return
    top = hy - hr * 0.48
    if direction == "up":
        c.dome(hx, hy, hr * 1.02, hr, style.hair, 0.55, height=hr + 1)
    else:
        c.dome(hx, top, hr * 1.04, hr * 0.56, style.hair, 0.6, height=hr + 1)
        if direction in ("left", "right"):
            back = -1 if direction == "right" else 1
            c.dome(hx + back * hr * 0.45, hy, hr * 0.6, hr * 0.8, style.hair, 0.5, height=hr)
    if hs == "long":
        c.dome(hx, hy + hr * 0.7, hr * 0.9, hr * 0.8, style.hair, 0.45, height=hr - 2) if direction == "up" else None


def _swing(c, style, direction, angle, shoulder, s):
    """Weapon arc: angle 0 points in the facing direction."""
    base = {"down": math.pi / 2, "up": -math.pi / 2, "left": math.pi, "right": 0.0}[direction]
    a = base + angle * (1 if direction in ("down", "left") else -1)
    sx, sy = shoulder
    hx, hy = sx + math.cos(a) * 8 * s, sy + math.sin(a) * 8 * s
    length = 20 * s if style.weapon == "sword" else 18 * s
    tx, ty = hx + math.cos(a) * length, hy + math.sin(a) * length
    c.capsule(sx, sy, hx, hy, 2.2 * s, "bone" if style.skeleton else style.tunic, 0.5, z=6)
    c.dome(hx, hy, 2.2 * s, 2.2 * s, "bone" if style.skeleton else style.skin, 0.6, height=8)
    c.capsule(hx, hy, tx, ty, 1.3 * s, "steel" if style.weapon == "sword" else "wood", 0.85, z=8, strength=1.8)
    c.capsule(hx - math.sin(a) * 3 * s, hy + math.cos(a) * 3 * s, hx + math.sin(a) * 3 * s,
              hy - math.cos(a) * 3 * s, 1.0 * s, "gold", 0.6, z=9)


def _fallen(style: Style, direction: str, fall: float) -> Canvas:
    """Death: the standing pose tips over about the feet (sideways, so the
    body stays inside the frame) and darkens once down."""
    standing = humanoid(style, direction, Pose())
    # Drop the standing shadow; the fallen body gets a wider one below.
    shadow = standing.ramp == standing._ramp_ids["foliage"]
    shadow &= standing.shade < 0.05
    standing.ramp[shadow] = -1
    body = standing.rotated(fall * math.pi / 2, SIZE / 2, FEET - 2)
    c = Canvas(SIZE, SIZE, base_row=FEET)
    c.dome(SIZE / 2 + 14 * fall, FEET, 11 + 12 * fall, 3, "foliage", shade=0.0, height=0.3, light=0)
    m = body.ramp >= 0
    for a in ("ramp", "shade", "height", "strength", "emit"):
        getattr(c, a)[m] = getattr(body, a)[m]
    if fall >= 1:
        c.shade[m] *= 0.75
    return c


# ── Cast ─────────────────────────────────────────────────────────────────────

HERO = Style(skin="skin", hair="gold", tunic="blue", trim="red", legs="wood", boots="dirt", weapon="sword",
             shield=True)
NPCS = {
    "villager": Style(hair="wood", tunic="grass", trim="sand", legs="dirt", boots="wood"),
    "merchant": Style(hair="dirt", tunic="purple", trim="gold", legs="wood", boots="dirt", bulk=1.25, beard=True),
    "sage": Style(hair="ui", tunic="red", trim="gold", legs="red", boots="dirt", hair_style="hood", weapon="staff",
                  beard=True),
}


def save_humanoid_set(out: str, name: str, style: Style, actions: Dict[str, int], death_frames: int = 0,
                      talk: bool = False) -> int:
    count = 0
    for action, frames in actions.items():
        for d in DIRS:
            for f in range(frames):
                humanoid(style, d, pose_for(action, f, frames)).save(
                    out, frame_name(name, f"{action}-{d}", f + 1), depth_budget=WORLD_BUDGET)
                count += 1
    for f in range(death_frames):
        fall = min(1.0, (f + 1) / (death_frames * 0.7))
        humanoid(style, "down", Pose(fall=fall)).save(out, frame_name(name, "death", f + 1),
                                                      depth_budget=WORLD_BUDGET)
        count += 1
    if talk:
        for f in range(4):
            humanoid(style, "down", pose_for("talk", f, 4)).save(out, frame_name(name, "talk", f + 1),
                                                                 depth_budget=WORLD_BUDGET)
            count += 1
    # A still image named after the character (Inspector/Assets preview).
    humanoid(style, "down", Pose()).save(out, name, depth_budget=WORLD_BUDGET)
    return count + 1


def build() -> None:
    out = atlas_dir(ATLAS)
    clear_dir(out)
    save_humanoid_set(out, "hero", HERO, ACTIONS, death_frames=10)
    for name, style in NPCS.items():
        save_humanoid_set(out, name, style, {"idle": 6, "walk": 8}, talk=True)
    write_atlas_meta(ATLAS, feet=["hero", *NPCS])  # characters sort by their feet
