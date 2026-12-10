# ADR-0164: A source may author its own Doppler velocity

- **Status:** Accepted
- **Date:** 2026-12
- **Related:** [ADR-0034](0034-audio-attenuation-buses.md),
  [ADR-0112](0112-audio-directivity-and-doppler.md),
  [ADR-0158](0158-listener-velocity-from-camera.md)

## Context

ADR-0112 gave a source a Doppler velocity and deliberately made it a finite
difference of the node's position rather than a stored field: a moving node then
shifts pitch with no authoring, and there is no second copy of the truth to keep
in sync. ADR-0158 applied the same reasoning to the listener's ear.

That rule covers motion the node expresses. It does not cover motion the engine
never writes to the node — a projectile whose position a physics step owns and
whose transform is a presentation of that state, or a source pinned to a spawner
that should still sound like it is flying past. For those, the derived term is
zero and no amount of node authoring produces a shift.

## Decision

`AudioSource` carries an authored linear `velocity`, in world units per second.
`AudioSystem` adds it to the finite-difference term before handing the sum to the
mixer.

### It composes, it does not replace

The two velocities are additive. A node that moves with no authored velocity
derives exactly the same value it did before, so every existing scene mixes
byte-for-byte unchanged; an authored velocity is only ever extra. The zero vector
is the default, which is also why the field can be serialized without a document
version bump: a scene written before it reads back with no shift.

### The gate is unchanged

The sum is still used only when the source is `spatial` and its `doppler` flag is
set, against the system's speed of sound — an authored velocity is one more input
to the existing effect, not a second effect. A paused step (`delta_time <= 0`)
still contributes no derived term, so a pause does not register as a jump, while
an authored velocity keeps applying: it is a rate, not a sample.

## Consequences

A game can sound a fast projectile without giving it a node that moves, and the
two sources of velocity compose in the obvious way (a node that moves *and*
authors a velocity gets both). The cost is the one ADR-0112 avoided: a second
place a velocity can live, so a game that both moves the node and authors a
velocity will double-count. That is a deliberate authoring trap, documented on the
field, and the alternative — teaching `AudioSystem` to difference a physics
body's stored velocity — would couple audio to physics for the same result.

## Alternatives considered

- **Read the physics body's velocity when one exists.** Rejected: it makes the
  audio module depend on physics2d/physics3d and still leaves non-physics motion
  (a scripted flyby) unexpressible.
- **Keep it derived only.** Rejected: the effect would remain unreachable for the
  projectile case, which is the common reason a game wants a Doppler shift.
- **Make the authored velocity override the derived one.** Rejected: it would
  silently freeze the pitch of any moving node an author touched, the worse
  failure mode of the two.
