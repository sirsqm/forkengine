// Copyright (c) 2026 sqm
// SPDX-License-Identifier: MIT
#pragma once

#include "fe/audio/AudioMixer.h"
#include "fe/core/Types.h"
#include "fe/resources/Resource.h"
#include "fe/scene/Component.h"

#include <algorithm>
#include <memory>
#include <string>

namespace fe::audio {

// A sound attached to a node, played by the AudioSystem.
//
// Like Sprite2D holds a texture, this holds a clip. Holding the shared_ptr is
// what keeps the clip loaded: the ResourceManager caches weakly, so an
// AudioSource that owns the last reference is also the reason the clip is not
// released.
//
// The component carries only *state* (what to play and how); the AudioSystem
// carries the *behaviour* that advances and mixes it, exactly as SpriteAnimator
// and SpriteAnimationSystem are split. That is what makes the component
// serializable and inspectable while the update loop stays a testable system.
class AudioSource final : public Component {
public:
    static constexpr const char* kTypeName = "AudioSource";

    [[nodiscard]] const char* type_name() const noexcept override { return kTypeName; }

    // The decoded clip to play. Null is allowed (the source is silent) so a
    // scene can be authored before its assets exist.
    std::shared_ptr<Resource> clip;

    // When true the source plays its clip *streamed*: the system decodes a
    // bounded window on demand through an AudioStream instead of holding the
    // whole decoded clip in memory. This is the model for a long sound (music,
    // ambience) whose decoded PCM should never be fully resident. It changes only
    // where the samples come from; gain, pitch, spatialisation and bus routing
    // are applied by the same rule as for a fully loaded clip. Default false, so
    // an existing scene is unaffected and every sound is a fully decoded clip
    // until it opts in. Only meaningful when the clip's resource has a path that
    // resolves to a decodable stream.
    bool stream = false;

    // Linear gain. 0 is silent and 1 is the clip at its recorded level. Not
    // clamped here; the mixer applies it as-is so a scene can author an
    // intentional boost, and the output is not clipped by the engine.
    f32 gain = 1.0f;

    // Playback rate multiplier. 1 is the clip's own pitch, 2 is an octave up
    // (and twice as fast), 0.5 is an octave down. Implemented by advancing the
    // read position at `pitch` times the sample-rate ratio.
    f32 pitch = 1.0f;

    // Where in the clip playback begins, in seconds. A play request (and a
    // source that starts on its own) begins reading here instead of at sample
    // zero, so a game can resume a sound, start a music loop at a downbeat, or
    // randomise an impact's entry point. The position is clamped to the clip's
    // length by start_position(), so an offset at or past the end starts at the
    // end rather than reading out of bounds: a one-shot is then finished on its
    // first mix, and a looping voice wraps to the top. Zero (the default) leaves
    // playback exactly as it was.
    f32 start_offset = 0.0f;

    // The read position, in frames of a sound that has `frame_count` frames at
    // `sample_rate`, that playback begins at. Non-positive offsets and a
    // zero-rate sound yield zero; a positive offset is clamped to the length.
    // Takes the two numbers rather than a clip so the streamed path, whose
    // frames come from an AudioStream, resolves the offset by the same rule.
    [[nodiscard]] f64 start_position(u64 frame_count, u32 sample_rate) const noexcept {
        if (start_offset <= 0.0f || sample_rate == 0) {
            return 0.0;
        }
        const f64 position = static_cast<f64>(start_offset) * static_cast<f64>(sample_rate);
        const f64 length = static_cast<f64>(frame_count);
        return position < length ? position : length;
    }

    // When true the clip restarts from the beginning after it ends. When false
    // it is a one-shot: it stops and is marked finished when it reaches the end.
    bool loop = false;

    // The part of the clip a looping source repeats, in seconds from the clip's
    // start. A music track with an intro can loop only its body, and a footstep
    // can skip its attack transient. The defaults (both zero) are a zero-length
    // region, which means "the whole clip", so an existing source loops exactly
    // as before. An authored region is clamped to the clip, and a region whose
    // end is not after its start falls back to the whole clip, so a bad value
    // can never read out of bounds. Ignored while `loop` is false.
    f32 loop_start = 0.0f;
    f32 loop_end = 0.0f;

    // Resolves the loop region to a frame range [start, end) for a sound of
    // `frame_count` frames at `sample_rate`. Always writes a usable range: the
    // whole clip when the authored region is empty or invalid, otherwise the
    // requested range clamped to the clip. Takes the numbers rather than a clip
    // so the streamed path resolves its region by the same rule.
    void loop_region(u64 frame_count, u32 sample_rate, f64& out_start, f64& out_end) const noexcept {
        out_start = 0.0;
        out_end = static_cast<f64>(frame_count);
        if (sample_rate == 0 || frame_count == 0) {
            return;
        }
        const f64 length = static_cast<f64>(frame_count);
        f64 start = static_cast<f64>(std::max(loop_start, 0.0f)) * static_cast<f64>(sample_rate);
        f64 end = static_cast<f64>(std::max(loop_end, 0.0f)) * static_cast<f64>(sample_rate);
        start = std::clamp(start, 0.0, length);
        end = std::clamp(end, 0.0, length);
        if (end <= start) {
            return;
        }
        out_start = start;
        out_end = end;
    }

    // When true the voice starts as soon as the source is seen by the system
    // (a node added after play started begins on the next update). When false
    // the voice is created stopped and starts only on an explicit play().
    bool play_on_start = true;

    // When true, distance attenuation is applied: the mixer scales the voice by
    // the falloff between `min_distance` and `max_distance` (see
    // distance_attenuation in AudioMixer.h). When false the source is
    // non-positional and keeps full gain, so a scene authored before this
    // refinement sounds exactly as it did. The position is always taken from the
    // node's world transform, never from a transform of its own; spatialisation
    // reuses the existing hierarchy rather than adding a second source of truth
    // for position.
    bool spatial = false;

    // Distance at which a spatial source is at full gain, and the distance at
    // which it has fallen to silence. Ignored while `spatial` is false.
    f32 min_distance = 1.0f;
    f32 max_distance = 20.0f;

    // How the gain falls between those two distances, and how fast. The default
    // is the inverse-distance curve the mixer has always applied, so a source
    // that authors neither is unchanged. Ignored while `spatial` is false.
    DistanceModel distance_model = DistanceModel::InverseClamped;
    f32 rolloff = 1.0f;

    // --- Directivity cone --------------------------------------------------
    // A spatial source projects its sound along an axis: a loudspeaker, a
    // megaphone, an NPC calling out in the direction they face. These four fields
    // describe that cone. The axis is the node's own forward - the -Z axis of its
    // world transform, the same convention `Camera3D::forward()` uses - so a
    // source is aimed by rotating its node, with no second transform to keep in
    // sync. Ignored while `spatial` is false.
    //
    // `cone_inner_degrees` and `cone_outer_degrees` are half-angles: full gain
    // inside the inner angle, falling to `cone_outer_gain` at the outer angle,
    // and that gain beyond. The defaults (360/360) make the source
    // omnidirectional, so a source that never sets a cone sounds exactly as it
    // did before directivity existed.
    f32 cone_inner_degrees = 360.0f;
    f32 cone_outer_degrees = 360.0f;

    // Gain beyond the outer cone, in [0, 1]. 1 is "the cone does nothing" (the
    // default) and 0 is "silent behind the source".
    f32 cone_outer_gain = 1.0f;

    // When true the source is Doppler-shifted by its motion relative to the
    // listener: a source approaching is pitched up, one receding pitched down.
    // The source's velocity is derived from how far its node moved since the
    // previous frame, so a moving node shifts pitch with no extra authoring, and
    // the listener's velocity is derived the same way. Off by default, so an
    // existing scene mixes exactly as it did. The shift scales with
    // `AudioSystem::set_speed_of_sound`, whose default is the speed of sound in
    // air for a metre-unit scene.
    bool doppler = false;

    // The source's own linear velocity, in world units per second, added to the
    // velocity the system derives from the node's motion. A source that moves its
    // node needs nothing here: the AudioSystem differences the node's position
    // each frame. This is for motion that is known without moving the node - a
    // projectile whose position a physics step owns, or a source that should
    // sound fast while its node is pinned. The zero vector (the default) adds
    // nothing, so an existing scene is unaffected. Ignored while `spatial` or
    // `doppler` is false, like every other Doppler input.
    Vec3 velocity{};

    // The mixing group this source routes to, matched by name against the
    // AudioSystem's bus table (see AudioBus.h). Empty means the master bus: the
    // source is scaled by the master gain alone. The bus's gain scales every
    // source that names it, so a volume change on a bus affects them all at once.
    std::string bus_name{};

    // Seconds the gain takes to reach `gain` from silence when the voice starts,
    // and seconds it takes to fall back to silence when stop() is called. Zero
    // (the default) is the pre-fade behaviour: the voice starts at full gain and
    // a stop releases it immediately, so an existing scene sounds exactly as it
    // did. The ramp is applied per output sample by the mixer, so it is audible
    // as a fade rather than a stepped volume change.
    f32 fade_in_seconds = 0.0f;
    f32 fade_out_seconds = 0.0f;

    [[nodiscard]] bool has_clip() const noexcept { return clip != nullptr; }

    // Restarts the source from the top of its clip on the next update. This is
    // the "play a cue now" entry point a gameplay system calls: a one-shot that
    // already finished is restarted, and a source authored with play_on_start
    // false begins playing. The request is transient - the AudioSystem consumes
    // it and clears the flag - so it survives exactly the frame it was set on.
    // Calling it does not touch `clip`, so a caller need only hold the source.
    void play() noexcept { play_requested = true; }

    // Set by play(), cleared by the AudioSystem when it is honoured. Exposed so
    // the behavior is observable rather than hidden in a private flag.
    bool play_requested = false;

    // Asks the voice to fade out over `fade_out_seconds` and then release. The
    // AudioSystem consumes the request and clears the flag, the same way play()
    // works; a zero fade-out releases on the next update, which is what stopping
    // a source did before fades existed.
    void stop() noexcept { stop_requested = true; }

    // Set by stop(), cleared by the AudioSystem when it is honoured.
    bool stop_requested = false;
};

} // namespace fe::audio
