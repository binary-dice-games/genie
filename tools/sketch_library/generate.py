#!/usr/bin/env python3
"""Generates the built-in sketch symbol library (resources/sketch/library).

Every icon is an original monochrome line drawing on a 64x64 viewBox, written
here as SVG body markup (stroke-only, round caps), so the set stays consistent
and easy to extend. Run from the repo root:

    python tools/sketch_library/generate.py

Writes <category>/<id>.svg and manifest.json (spec/32_sketch_layer DESIGN 7).
"""
import json
import os
import sys

OUT = os.path.join(os.path.dirname(__file__), "..", "..", "resources", "sketch", "library")

HEAD = ('<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 64 64">'
        '<g fill="none" stroke="#1e1e1e" stroke-width="3" stroke-linecap="round" stroke-linejoin="round">')
TAIL = "</g></svg>\n"


def circle(cx, cy, r):
    return f'<circle cx="{cx}" cy="{cy}" r="{r}"/>'


def path(d):
    return f'<path d="{d}"/>'


def poly(pts, closed=True):
    tag = "polygon" if closed else "polyline"
    return f'<{tag} points="{pts}"/>'


def rect(x, y, w, h):
    return f'<rect x="{x}" y="{y}" width="{w}" height="{h}"/>'


def line(x1, y1, x2, y2):
    return f'<line x1="{x1}" y1="{y1}" x2="{x2}" y2="{y2}"/>'


# id: (category, name, tags, default_size, default_role, description, body)
ICONS = {
    # -- Nature ------------------------------------------------------------
    "tree": ("Nature", "Tree", ["kind:vegetation", "forest"], [48, 64], "decoration", "A single broadleaf tree.",
             path("M32 60V38") + circle(32, 22, 16)),
    "pine": ("Nature", "Pine tree", ["kind:vegetation", "forest", "cold"], [40, 64], "decoration", "A pine or fir tree.",
             poly("32,4 48,28 40,28 52,46 12,46 24,28 16,28") + line(32, 46, 32, 60)),
    "bush": ("Nature", "Bush", ["kind:vegetation"], [48, 40], "decoration", "A low bush.",
             path("M8 50C2 38 12 28 22 32C24 20 40 20 42 32C54 28 62 42 54 50Z")),
    "rock": ("Nature", "Rock", ["kind:terrain", "obstacle"], [48, 40], "obstacle", "A boulder.",
             poly("8,50 14,26 30,14 48,22 58,40 52,52")),
    "mountain": ("Nature", "Mountain", ["kind:terrain", "obstacle"], [64, 48], "obstacle", "A mountain peak.",
                 poly("4,54 24,16 34,32 42,22 60,54", False) + path("M4 54H60") + path("M20 24L26 30L30 24")),
    "grass": ("Nature", "Grass tuft", ["kind:vegetation"], [32, 32], "decoration", "A tuft of grass.",
              path("M32 54V30M32 54C28 44 22 36 14 32M32 54C36 44 42 36 50 32M32 54C24 50 18 46 10 46M32 54C40 50 46 46 54 46")),
    "cactus": ("Nature", "Cactus", ["kind:vegetation", "desert"], [32, 56], "decoration", "A desert cactus.",
               path("M32 58V10C32 6 36 6 36 10V58") + path("M36 30H46C50 30 50 22 50 20") + path("M32 38H22C18 38 18 30 18 28")),
    "flowers": ("Nature", "Flower patch", ["kind:vegetation"], [48, 40], "decoration", "A patch of flowers.",
                circle(16, 20, 6) + circle(32, 14, 6) + circle(48, 22, 6) + path("M16 26V54M32 20V54M48 28V54")),
    # -- Water -------------------------------------------------------------
    "lake": ("Water", "Lake", ["kind:water", "zone"], [96, 64], "water", "A lake or pond: draw it as an area.",
             path("M10 36C6 22 22 10 38 12C54 8 62 24 56 36C60 50 44 58 30 54C16 58 8 48 10 36Z") + path("M24 34Q30 30 36 34T48 34")),
    "river": ("Water", "River", ["kind:water"], [48, 96], "water", "A stretch of river.",
              path("M18 4C30 16 6 28 18 40C30 52 10 58 20 62M42 4C54 16 30 28 42 40C54 52 34 58 44 62")),
    "waves": ("Water", "Waves", ["kind:water"], [48, 24], "water", "Water waves.",
              path("M4 20Q12 10 20 20T36 20T52 20T60 20") + path("M4 36Q12 26 20 36T36 36T52 36T60 36")),
    "bridge": ("Water", "Bridge", ["kind:structure", "crossing"], [64, 32], "crossing", "A bridge over water.",
               path("M4 36Q32 8 60 36") + line(4, 36, 60, 36) + line(16, 28, 16, 44) + line(32, 24, 32, 44) + line(48, 28, 48, 44)),
    # -- Structures --------------------------------------------------------
    "wall": ("Structures", "Wall segment", ["kind:structure", "obstacle"], [96, 24], "wall", "A wall: solid, blocks movement.",
             rect(2, 12, 60, 40) + line(2, 32, 62, 32) + line(22, 12, 22, 32) + line(42, 12, 42, 32) + line(12, 32, 12, 52) + line(32, 32, 32, 52) + line(52, 32, 52, 52)),
    "door": ("Structures", "Door", ["kind:structure", "entrance"], [32, 48], "door", "A door.",
             rect(14, 6, 36, 52) + circle(42, 34, 2.5)),
    "gate": ("Structures", "Gate", ["kind:structure", "entrance"], [64, 48], "gate", "A gate in a wall.",
             path("M6 58V12H20V58M44 58V12H58V58") + path("M20 30Q32 14 44 30") + line(24, 44, 40, 44)),
    "house": ("Structures", "House", ["kind:structure", "building"], [56, 56], "building", "A house.",
              poly("6,30 32,8 58,30", False) + rect(12, 30, 40, 28) + rect(26, 42, 12, 16)),
    "tower": ("Structures", "Tower", ["kind:structure", "building"], [40, 72], "building", "A watch tower.",
              path("M18 62L22 20H42L46 62Z") + path("M16 20V10H22V14H28V10H36V14H42V10H48V20") + rect(28, 30, 8, 12)),
    "castle": ("Structures", "Castle", ["kind:structure", "building"], [80, 64], "building", "A castle.",
               path("M6 58V24H16V18H22V24H28V30H36V24H42V18H48V24H58V58Z") + path("M26 58V44Q32 36 38 44V58")),
    "tent": ("Structures", "Tent", ["kind:structure", "camp"], [56, 48], "decoration", "A tent.",
             poly("6,54 32,10 58,54") + path("M32 10V54M22 54L32 34L42 54")),
    "fence": ("Structures", "Fence", ["kind:structure", "obstacle"], [96, 32], "wall", "A wooden fence.",
              path("M6 20H58M6 40H58") + path("M12 52V12M26 52V12M38 52V12M52 52V12")),
    "stairs": ("Structures", "Stairs", ["kind:structure", "transition"], [48, 48], "transition", "Stairs up or down.",
               path("M6 56H20V44H32V32H44V20H58V56Z")),
    "ladder": ("Structures", "Ladder", ["kind:structure", "transition"], [32, 64], "transition", "A ladder.",
               path("M16 4V60M48 4V60M16 14H48M16 26H48M16 38H48M16 50H48")),
    # -- Gameplay ----------------------------------------------------------
    "player_spawn": ("Gameplay", "Player spawn", ["kind:marker", "player"], [40, 56], "spawn_point", "Where the player starts.",
                     circle(32, 14, 8) + path("M32 22V42M32 28L20 38M32 28L44 38M32 42L22 58M32 42L42 58") + path("M8 62H56")),
    "enemy_spawn": ("Gameplay", "Enemy spawn", ["kind:marker", "enemy"], [40, 56], "enemy_spawn", "Where an enemy appears.",
                    path("M32 8C18 8 12 20 14 30C16 36 20 38 22 42V48H42V42C44 38 48 36 50 30C52 20 46 8 32 8Z") + circle(25, 28, 4) + circle(39, 28, 4) + path("M26 48V56M32 48V56M38 48V56")),
    "boss": ("Gameplay", "Boss", ["kind:marker", "enemy", "boss"], [56, 56], "boss", "A boss encounter.",
             path("M32 8C16 8 8 22 12 34C14 40 20 42 22 46V54H42V46C44 42 50 40 52 34C56 22 48 8 32 8Z") + path("M20 24L28 30M44 24L36 30") + path("M10 8L18 16M54 8L46 16")),
    "npc": ("Gameplay", "NPC", ["kind:marker", "character"], [40, 56], "npc", "A non-player character.",
            circle(32, 14, 8) + path("M20 58V34Q20 26 32 26Q44 26 44 34V58Z") + path("M48 12Q52 6 56 12")),
    "goal": ("Gameplay", "Goal flag", ["kind:marker", "objective"], [40, 64], "goal", "The level goal.",
             line(16, 6, 16, 60) + poly("16,8 52,18 16,30")),
    "checkpoint": ("Gameplay", "Checkpoint", ["kind:marker", "objective"], [40, 56], "checkpoint", "A checkpoint.",
                   line(16, 6, 16, 58) + path("M16 10H50L42 20L50 30H16")),
    "chest": ("Gameplay", "Chest", ["kind:marker", "loot"], [48, 40], "pickup", "A treasure chest.",
              path("M6 26Q6 10 32 10Q58 10 58 26Z") + rect(6, 26, 52, 28) + rect(27, 32, 10, 12)),
    "key": ("Gameplay", "Key", ["kind:marker", "pickup"], [48, 24], "pickup", "A key.",
            circle(16, 32, 10) + line(26, 32, 58, 32) + line(48, 32, 48, 42) + line(56, 32, 56, 40)),
    "coin": ("Gameplay", "Coin", ["kind:marker", "pickup"], [28, 28], "pickup", "A coin.",
             circle(32, 32, 22) + path("M32 20V44M26 26Q32 20 38 26M26 38Q32 44 38 38")),
    "health": ("Gameplay", "Health", ["kind:marker", "pickup"], [28, 28], "pickup", "A health pickup.",
               path("M32 56C12 42 6 30 8 20C10 10 24 8 32 20C40 8 54 10 56 20C58 30 52 42 32 56Z")),
    "trap": ("Gameplay", "Spike trap", ["kind:marker", "hazard"], [56, 32], "hazard", "Spikes that hurt.",
             poly("4,56 14,16 24,56 34,16 44,56 54,16 60,56", False) + line(4, 56, 60, 56)),
    "lever": ("Gameplay", "Lever / switch", ["kind:marker", "mechanism"], [40, 48], "switch", "A lever or switch.",
              path("M10 54H54") + line(32, 54, 44, 14) + circle(44, 12, 5)),
    "portal": ("Gameplay", "Portal", ["kind:marker", "transition"], [48, 64], "portal", "A portal to elsewhere.",
               path("M32 6C14 6 8 30 8 36C8 50 18 60 32 60C46 60 56 50 56 36C56 30 50 6 32 6Z") + path("M32 18C22 18 18 32 18 38C18 46 24 52 32 52C40 52 46 46 46 38C46 32 42 18 32 18Z")),
    "trigger": ("Gameplay", "Trigger zone", ["kind:marker", "zone"], [64, 64], "trigger", "An invisible area that triggers something.",
                '<rect x="8" y="8" width="48" height="48" stroke-dasharray="7 5"/>' + path("M32 20V44M20 32H44")),
    "waypoint": ("Gameplay", "Waypoint", ["kind:marker", "path"], [32, 40], "waypoint", "A waypoint on a path.",
                 path("M32 58C20 40 14 32 14 24C14 14 22 6 32 6C42 6 50 14 50 24C50 32 44 40 32 58Z") + circle(32, 24, 7)),
    "camera_anchor": ("Gameplay", "Camera anchor", ["kind:marker", "camera"], [48, 40], "camera_anchor", "Where the camera should sit or look.",
                      rect(6, 16, 40, 30) + poly("46,26 58,18 58,44 46,36")),
    # -- Platformer --------------------------------------------------------
    "platform": ("Platformer", "Platform", ["kind:structure", "platformer"], [96, 20], "platform", "A static platform.",
                 rect(2, 22, 60, 16) + path("M10 38V46M26 38V46M42 38V46M54 38V46")),
    "moving_platform": ("Platformer", "Moving platform", ["kind:structure", "platformer"], [96, 28], "platform", "A moving platform.",
                        rect(12, 26, 40, 12) + path("M4 32H10M54 32H60M8 28L4 32L8 36M56 28L60 32L56 36")),
    "spring": ("Platformer", "Spring", ["kind:structure", "platformer"], [32, 48], "spring", "A bounce pad.",
               path("M18 58H46M20 50L44 44L20 38L44 32L20 26") + line(14, 20, 50, 20)),
    # -- Marks -------------------------------------------------------------
    "star": ("Marks", "Star", ["kind:mark"], [32, 32], "", "A star mark for something important.",
             poly("32,6 39,24 58,25 43,37 48,56 32,45 16,56 21,37 6,25 25,24")),
    "exclamation": ("Marks", "Exclamation", ["kind:mark"], [24, 40], "", "Attention.",
                    line(32, 8, 32, 40) + circle(32, 54, 2.5)),
    "question": ("Marks", "Question", ["kind:mark"], [28, 40], "", "Needs a decision.",
                 path("M20 22Q20 8 32 8Q44 8 44 20Q44 28 32 34V42") + circle(32, 54, 2.5)),
    "badge": ("Marks", "Number badge", ["kind:mark"], [28, 28], "", "A numbered marker (write the number as text on top).",
              circle(32, 32, 22)),
}


def main():
    out = os.path.abspath(OUT)
    symbols = []
    for sid, (cat, name, tags, size, role, desc, body) in ICONS.items():
        d = os.path.join(out, cat.lower())
        os.makedirs(d, exist_ok=True)
        with open(os.path.join(d, sid + ".svg"), "w", encoding="utf-8", newline="\n") as f:
            f.write(HEAD + body + TAIL)
        symbols.append({
            "id": "lib:" + sid, "file": f"{cat.lower()}/{sid}.svg", "name": name, "category": cat,
            "tags": tags, "default_size": size, "default_role": role, "description": desc,
        })
    with open(os.path.join(out, "manifest.json"), "w", encoding="utf-8", newline="\n") as f:
        json.dump({"format": 1, "symbols": symbols}, f, indent=2)
        f.write("\n")
    print(f"wrote {len(symbols)} symbols to {out}")


if __name__ == "__main__":
    sys.exit(main())
