# Lights

Every light is a **Light Component** on an object; **Light Type** picks
Point, Directional or Ambient. Create them from the Create menu (Lighting):
Point Light, Spot Light, Directional Light. Shadows are in
[shadows.md](shadows.md).

## How many lights

A view draws with up to 16 lights. More may be in a scene: lights whose range
misses the view give way first, then the weakest (small, dim or barely on
screen); all ambient lights count as one. The performance panel reports how
many were dropped.

## Point and spot lights

A Point light follows Unity's 2D point light model: a round light with an inner
and an outer radius, optionally narrowed to a cone.

| Field | Meaning |
|---|---|
| Outer Radius (`range`) | Distance at which the light has faded to nothing. |
| Inner Radius (`inner_range`) | Full brightness inside it, a linear fade to the outer radius. 0 fades from the center. |
| Outer Angle (`outer_angle`) | Opening of the cone in degrees, 0-360. The light fades to nothing at this angle. 360 is a round light. |
| Inner Angle (`inner_angle`) | Opening of the full-brightness part of the cone. Never larger than the outer angle. |

The cone points along the object's up direction (local `{0, -1}`); rotate the
object to aim it. The radii are measured from the floor point set by **Floor
Pivot** (distance includes the light's height, so the lit disc on the floor is a
little smaller than the outer radius). Old scenes load as round lights: the
new fields default to a 0 inner radius and 360 angles, and `range` is the
old range.

## Directional lights

Aimed by the object's rotation; **Elevation** (0-90 degrees) tilts the light
toward the viewer, 0 lighting only normal-mapped slopes.

## Blocking light

Tick **Occlusion** on a Point or Directional light so walls stop it; its fields
(mask, strength, softness, distance) and the occluders are in
[occlusion.md](occlusion.md).

## Scene view gizmos

Select a light to see its gizmo, whatever the transform tool (hidden with the
"Lights" gizmo category). Drags edit the fields live and are one undo step
("Edit light"); hold Ctrl to snap (10 units, 5 degrees).

- **Point light:** yellow circles (or cone edges and arcs) for the outer
  radius and a dimmer inner radius. Handles: outer radius and inner radius on
  the forward axis, outer angle and inner angle on the cone's right edge. The
  inner values are kept within the outer ones.
- **Directional light:** an arrow with a handle at its tip (drag to aim; Ctrl
  snaps the rotation to 15 degrees) and a quarter-circle arc whose handle sets
  the Elevation, labelled in degrees.
