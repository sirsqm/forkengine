# ADR-0163: Animated tiles on the tilemap's own clock

- **Status:** Accepted
- **Date:** 2026-12
- **Related:** [ADR-0062](0062-tilemaps.md), [ADR-0052](0052-render-extraction-seam.md),
  [ADR-0008](0008-sprite-rendering-and-animation.md)

## Context

A `Tilemap` draws one static cell per coordinate (ADR-0062). Water, a torch, or a
portal therefore cannot animate without the game rewriting the grid's cells every
frame, which destroys the authored level and dirties the scene for a purely
visual effect.

Sprites already animate, but `SpriteAnimator` is a component on a node, and a
tilemap is deliberately *one* component holding thousands of cells rather than
thousands of nodes. Attaching an animator to every cell would undo the authoring
and batching reasons the grid exists. The animation has to live on the map, next
to the tileset it indexes.

Two properties constrain the shape:

- **Extraction is a pure seam.** `render::extract_tiles` reads the scene and
  writes `SpriteInstance`s; it does not advance state. A tile that animated as a
  side effect of being extracted would run at a different rate depending on how
  often the viewport redrew, and a paused game would keep animating.
- **The authored cell is the level.** A cell holds the tile the artist painted.
  Animation replaces what that slot *draws*, not what it *is*, so a saved scene
  stays the level the artist made.

## Decision

Add an animation table and a playback clock to `Tilemap`.

**The table maps an authored cell value to an ordered frame list and a rate.**
`Tilemap::TileAnimation` holds `tile` (the authored cell value), `frames` (tile
indices in the same tileset), and `frames_per_second`. Every cell holding `tile`
draws the same current frame. The first entry for a tile wins; a tile with no
entry draws as itself. The table rides in the component's existing `grid` JSON
document as an `animations` array, omitted when empty so a map written before
this feature keeps its document shape. That is the same variable-length escape
hatch the grid and `solid_tiles` already use (ADR-0062).

**The clock lives on the component, not in extraction.** `Tilemap::update(dt)`
advances `animation_time`; `Tilemap::animated_tile(tile)` resolves the frame at
that time as `floor(animation_time * fps) % frames.size()`. Extraction calls
`animated_tile()` and then `tile_uv()`, so the serial and parallel tile walks
resolve identically and neither advances anything. `TilemapAnimationSystem`
advances every animated map once per frame and is registered in the play
defaults beside `SpriteAnimationSystem`. The clock is not serialized: a loaded
map starts at the first frame.

## Consequences

- A tile animates without touching the grid, so undo, serialization, and the
  authored level are unaffected by playback.
- A map with no animations resolves every tile to itself; the UVs and the
  document are byte-identical to before.
- All animations on one map share a phase, because there is one clock. That is
  enough for a tileset's water and torches, and it keeps the component small. A
  per-cell phase would need per-cell state and a second variable-length
  structure; it is not needed yet.
- Playback is deterministic for a given sequence of `delta_time` values, which
  is what lets a test advance the clock and assert the drawn cell.
- A frame index that is out of range falls back to the full texture through
  `tile_uv`, the same defined fallback a hand-edited cell already had.

## Alternatives considered

- **A `SpriteAnimator` per cell.** It restores the node-per-tile shape ADR-0062
  rejected: thousands of nodes, no grid authoring, and one draw batch split by
  node identity.
- **Per-cell clocks.** Each cell would carry its own elapsed time, so the grid
  would grow a parallel state array that has to serialize and copy. One clock
  per map covers the common case at a fraction of the cost.
- **Rewrite cells from the update.** The update would mutate the authored grid,
  so saving during playback would persist a frame of the animation, and every
  animated map would dirty its scene every frame.
- **Animate in the shader.** It would need a tilemap-specific draw path and a
  per-instance frame index, breaking the "a tile is a `SpriteInstance`" reuse
  that lets tiles and sprites share the batcher.
