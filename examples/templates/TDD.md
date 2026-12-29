# <Game> — Technical Design Document

How [GDD.md](GDD.md) is built with the editor and scripts alone. Name real
genie components and link the engine guide (`docs/`) for each feature used.

## 1. Overview

The approach in a few sentences, and the engine features it relies on.

## 2. Project settings

World units, resolution, camera size, physics plane and gravity, packages.

## 3. Scenes and layers

| Scene | Purpose | Layers, back to front (sort mode, screen space) |
|---|---|---|

## 4. Objects and prefabs

| Object / prefab | Components | Scripts | Tags |
|---|---|---|---|

## 5. Scripts

| Script | Class | Responsibility | Inspector parameters | Talks to |
|---|---|---|---|---|

Where the game state lives, and which events or messages connect the scripts.

## 6. Input

Action map: actions, kinds, channels and bindings.

## 7. Collision, UI, audio, saving

Only the parts the game has.

## 8. Risks and engine gaps

What is unproven or missing in the engine, and how it will be checked early.

## 9. Build order

Steps that each end in something playable or visible. They become the chapters
of the tutorial.

| # | Step | Result to check | Status |
|---|---|---|---|

## 10. Testing

What is checked automatically and what is checked by playing.
