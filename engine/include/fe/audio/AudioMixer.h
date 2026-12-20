// Copyright (c) 2026 sqm
// SPDX-License-Identifier: MIT
#pragma once

#include "fe/audio/AudioBus.h"
#include "fe/audio/AudioClip.h"
#include "fe/core/Math.h"
#include "fe/core/Types.h"

#include <vector>

namespace fe::audio {

// The "no bus" sentinel: a voice routed to no bus is scaled by the master gain
// alone, not by any group gain.
inline constexpr u32 kNoBus = 0xFFFFFFFFu;

// The shape a positional voice's gain follows between min_distance and
// max_distance. Every model is 1 at and inside the reference distance and
// exactly 0 at and beyond the cutoff; they differ in how they get there.
enum class DistanceModel : u8 {
    // The physical 1/d falloff, rescaled so it reaches silence at the cutoff
    // rather than a floor. This is the mixer's default and the shape most
    // engines call "inverse distance clamped".
    InverseClamped = 0,
    // A straight line from full gain to silence. Cheapest to reason about, and
    // the shape a designer usually means by "a linear falloff".
    Linear = 1,
    // An exponential decay, rescaled to reach silence at the cutoff. Falls fast
    // close to the source and levels off, the shape a distant ambience wants.
    Exponential = 2,
};

// One currently playing instance of a clip.
//
// A voice is the runtime counterpart of an AudioSource: the source says "this
// node wants this clip at this gain and pitch", and the system creates a voice
// to track the read position as it plays. Separating them means the authored
// component stays serializable while the fast-changing playback state lives
// only for as long as the sound is audible.
struct Voice {
    const AudioClip* clip = nullptr;

    // Read position in the clip, in frames, as a fraction so a pitch that is not
    // a whole-number ratio still advances smoothly. Advanced by the mixer.
    f64 position = 0.0;

    f32 gain = 1.0f;
    f32 pitch = 1.0f;
    bool loop = false;
    bool playing = true;

    // The frame range a looping voice repeats, [start, end). The AudioSystem
    // fills these from the source's authored region, already clamped to the
    // clip. A zero-length range (end <= start, the default) means the whole
    // clip, which is what a looping voice did before regions existed.
    f64 loop_start = 0.0;
    f64 loop_end = 0.0;

    // Set by the mixer when a non-looping voice passes the end of its clip. A
    // finished voice contributes nothing on later calls.
    bool finished = false;

    // Total output frames this voice has produced. Exposed for diagnostics and
    // used by the system to decide when a paused source should be removed.
    u64 frames_played = 0;

    // --- Positional attenuation --------------------------------------------
    // When false the voice is non-positional and keeps full gain: `gain` is the
    // only level control, exactly as before this refinement. The remaining
    // fields in this block are ignored while `spatial` is false.
    bool spatial = false;

    // The source's world position, in the same space as MixParams::listener_position.
    // The AudioSystem fills this from the node's world transform; the mixer never
    // invents a transform of its own. Distinct from `position`, which is the
    // clip read position in frames.
    Vec3 world_position{};

    // Distance at which a spatial voice is at full gain, and the distance at
    // which it has fallen to silence. See distance_attenuation() for the curve.
    f32 min_distance = 1.0f;
    f32 max_distance = 20.0f;

    // The shape of the falloff between those two distances, and how fast it
    // falls. The default is the inverse-distance curve this mixer has always
    // applied, so a voice that sets neither sounds exactly as before.
    DistanceModel distance_model = DistanceModel::InverseClamped;
    f32 rolloff = 1.0f;

    // The distance attenuation the mixer applied on the last call, for
    // diagnostics and metering. 1 when the voice is non-positional.
    f32 attenuation = 1.0f;

    // The pan the mixer applied on the last call, in [-1, 1]: -1 is hard left,
    // 0 is centred, +1 is hard right. 0 when the voice is non-positional or the
    // listener has no orientation (a 2D scene), so the mix is unchanged. Exposed
    // for the same reason `attenuation` is: a test can assert the pan without
    // re-deriving the vector maths.
    //
    // With pan smoothing enabled (`MixParams::pan_smoothing_seconds`) this is
    // the eased value, carried from call to call as the filter's state; with it
    // disabled (the default) it is the freshly computed pan.
    f32 pan = 0.0f;

    // --- Directivity cone --------------------------------------------------
    // The axis the source projects along, in world space. A source that faces a
    // listener is louder than one that faces away. The zero vector (the default)
    // is "no cone": the source is omnidirectional, exactly as before this
    // refinement, so a scene that sets nothing sounds the same. A caller that has
    // a facing (a speaker, a megaphone) sets a real vector - the AudioSystem
    // derives it from the node's forward - and opts the source into directivity.
    Vec3 cone_direction{};

    // The cone's half-angles in degrees: full gain inside `cone_inner_degrees`,
    // falling linearly in angle to `cone_outer_gain` at `cone_outer_degrees` and
    // staying there beyond. An inner angle of 180 or more (the default 360) makes
    // the cone omnidirectional, so the refinement is opt-in. See
    // cone_attenuation() for the curve.
    f32 cone_inner_degrees = 360.0f;
    f32 cone_outer_degrees = 360.0f;

    // Gain applied beyond the outer cone, in [0, 1]. 1 is "the cone does
    // nothing" and 0 is "silent behind the source".
    f32 cone_outer_gain = 1.0f;

    // The source's linear velocity, in world units per second, for the Doppler
    // shift. The AudioSystem fills this from the node's motion; the mixer never
    // invents one. Zero (the default) means "not moving", so the Doppler factor
    // is 1 and the mix is unchanged.
    Vec3 velocity{};

    // The cone gain the mixer applied on the last call, in [0, 1]. 1 when the
    // voice is non-positional, has no cone direction, or is omnidirectional.
    // Exposed for diagnostics and tests, like `attenuation`.
    f32 cone_gain = 1.0f;

    // The Doppler factor the mixer applied on the last call. 1 when the voice is
    // non-positional, Doppler is disabled, or nothing is moving. It scales the
    // playback rate (a pitch shift), not the level, because that is what the
    // effect is. Exposed for diagnostics and tests.
    f32 doppler = 1.0f;

    // --- Head shadow (front/back) ------------------------------------------
    // The strength of the front/back cue the mixer applied on the last call, in
    // [0, 1]: 0 for a source in front of or level with the listener, 1 for one
    // directly behind. 0 when the voice is non-positional, the listener has no
    // orientation, or the cue is disabled, so the mix is unchanged. Exposed for
    // diagnostics and tests, like `pan`.
    f32 shadow = 0.0f;

    // One-pole low-pass state for the head-shadow filter, one per ear. The
    // filter darkens a rear source - the head shadows a sound behind the ear -
    // and the state carries that across calls so a steady tone stays dark rather
    // than re-attacking every frame. Untouched (and left at zero) while `shadow`
    // is 0, which is the bypass case: the output is then bit-for-bit the
    // pre-filter sample.
    f32 shadow_state_left = 0.0f;
    f32 shadow_state_right = 0.0f;

    // --- Streaming ---------------------------------------------------------
    // The channel count of the decoded samples for a streaming voice (a voice
    // whose frames come from an AudioStream rather than an AudioClip). Zero for
    // an ordinary clip voice, where the clip carries its own channel count.
    // Consulted only by add_streamed_voice, so a clip voice is unaffected.
    u32 stream_channels = 0;

    // --- Bus routing -------------------------------------------------------
    // The bus this voice routes to: an index into MixParams::buses, or kNoBus
    // when the voice is on no group bus (its contribution is scaled by the
    // master gain alone). The AudioSystem resolves a source's bus *name* to this
    // index, so the mixer does no string work.
    u32 bus = kNoBus;

    // --- Fade envelope ------------------------------------------------------
    // The gain ramp applied on top of every other level. `fade_in_seconds` ramps
    // from silence to full gain over that many seconds of *output* time from
    // `fade_frames`, and 0 (the default) means no ramp at all, so a voice that
    // sets nothing mixes exactly as it did before fades existed.
    f32 fade_in_seconds = 0.0f;

    // The length of a fade-out, in seconds of output time. Consulted only while
    // `stopping` is set; 0 releases the voice on the next mix.
    f32 fade_out_seconds = 0.0f;

    // True once a stop has been requested and the voice is ramping down. The
    // mixer releases the voice (`playing` false) when the ramp completes.
    bool stopping = false;

    // Output frames produced since the current playback run began, and since the
    // stop was requested. The fade ramps are measured against these rather than
    // against frames_played, so a restart begins the fade-in again from zero.
    u64 fade_frames = 0;
    u64 stop_frames = 0;

    // The envelope the mixer applied at the last output frame it produced, in
    // [0, 1]. Exposed for diagnostics and tests, like `attenuation`.
    f32 fade_gain = 1.0f;

    [[nodiscard]] bool active() const noexcept { return clip != nullptr && playing && !finished; }
};

// Distance attenuation for a positional voice.
//
// All three models share their endpoints: gain is 1 within min_distance, falls
// monotonically to exactly 0 at max_distance, and is 0 beyond. Writing x for
// distance/min_distance and M for max_distance/min_distance, the interior is
//
//     inverse:     (x^-r - M^-r) / (1 - M^-r)
//     linear:      1 - r * (x - 1) / (M - 1)          (clamped to [0, 1])
//     exponential: (e^-rx - e^-rM) / (e^-r - e^-rM)
//
// where `rolloff` is r. The inverse curve at r = 1 is
//
//     gain(d) = (1/d - 1/max_distance) / (1/min_distance - 1/max_distance)
//
// which is the physical 1/d falloff rescaled so it reaches silence at the
// cutoff, rather than the constant floor a plain clamped 1/d curve leaves. That
// is why it is the default: an existing scene, which sets no model, is
// unchanged.
//
// A larger rolloff makes the curve fall faster; a rolloff at or below zero means
// "use the default", so the function never divides by zero.
//
// Degenerate inputs disable the falloff instead of dividing by zero: when
// max_distance <= min_distance, or min_distance <= 0, there is no interior
// region and the curve becomes a step at min_distance - full gain inside it,
// silence at or beyond it. The function is total - it never returns NaN - and
// pure, so it is called directly by the tests.
[[nodiscard]] f32 distance_attenuation(f32 distance, f32 min_distance, f32 max_distance,
                                       DistanceModel model = DistanceModel::InverseClamped,
                                       f32 rolloff = 1.0f) noexcept;

// Directivity attenuation for a cone source.
//
// A source that faces the listener is heard at full gain; one that faces away is
// heard at `outer_gain`. `angle_degrees` is the angle between the source's cone
// axis and the direction from the source to the listener, in degrees, in
// [0, 180].
//
// The curve is a piecewise-linear ramp: full gain for an angle at or inside
// `inner_degrees`, falling linearly to `outer_gain` at `outer_degrees`, and
// `outer_gain` beyond. A degenerate cone - `inner_degrees >= 180`, or
// `outer_degrees <= inner_degrees` - is omnidirectional and returns 1, so a
// source that never sets a cone is unaffected. `outer_gain` is clamped to [0, 1]
// so the function can only attenuate, never boost.
//
// The function is total and pure, so it is called directly by the tests.
[[nodiscard]] f32 cone_attenuation(f32 angle_degrees, f32 inner_degrees, f32 outer_degrees, f32 outer_gain) noexcept;

// The Doppler frequency factor for one voice.
//
// The factor is the ratio of the sound's apparent frequency to its emitted one,
// which is what the playback rate is multiplied by: a source approaching the
// listener has a factor above 1 (higher pitch), one receding below 1. The model
// is the classic one
//
//     factor = (c + v_listener_towards) / (c + v_source_towards)
//
// where `c` is `speed_of_sound`, and each velocity is the component along the
// line from the source to the listener, signed so that motion *towards* the
// other raises the numerator (listener) or lowers the denominator (source).
//
// Total and pure: a zero or negative speed of sound, a source at the ear, or a
// denominator that would cross zero each return 1 (no shift) rather than
// dividing by zero or inverting. The factor is clamped to a sane band
// ([0.25, 4]) so a runaway velocity cannot produce an absurd pitch.
[[nodiscard]] f32 doppler_factor(f32 speed_of_sound, const Vec3& source_position, const Vec3& source_velocity,
                                 const Vec3& listener_position, const Vec3& listener_velocity) noexcept;

// Stereo pan gain for one output channel, from a pan in [-1, 1].
//
// A positional voice is panned by where it sits relative to the listener's
// facing: a sound to the listener's right is louder in the right ear, one to the
// left louder in the left ear, and one straight ahead equal in both. `channel`
// selects which ear: 0 is left, 1 is right. Any other channel (a surround
// layout, or a mono output) is centred, so this cannot silence a channel the
// pan model has no opinion about.
//
// The law is the "constant power" one -3 dB pan law that every mixer uses rather
// than a linear fade: the two gains are cos and sin of a quarter turn, so
// `left^2 + right^2 == 1` at every pan. A linear law would dip ~3 dB in the
// middle, so a sound crossing the listener would audibly duck as it passed the
// centre; constant power keeps its loudness even across the sweep. At hard left
// the right gain is exactly 0 and vice versa, so a hard-panned sound is truly in
// one ear.
//
// Total and pure: a pan outside [-1, 1] is clamped, and the function never
// returns NaN.
[[nodiscard]] f32 pan_gain(f32 pan, u32 channel) noexcept;

// Everything mix_voices needs that is not on the voices themselves: the
// listener, the bus table, and the master gain. Grouped so the mixer signature
// stays readable and a caller can default-construct "no buses, origin listener".
struct MixParams {
    // Where the listener is, in the same world space as each voice's position.
    // Consulted only for positional voices.
    Vec3 listener_position{};

    // Which way the listener faces, as a unit vector, in the same space as
    // `listener_position`. Panning is the component of a voice's direction along
    // the listener's *right* axis, which is derived from this and `listener_up`.
    //
    // The default is the zero vector, which means "no facing, so no panning": a
    // voice is centred and its level is exactly what it was before panning
    // existed. That keeps the refinement purely additive - every 2D scene and
    // every existing test, none of which has a facing, mixes byte for byte as it
    // did. A caller that has an ear direction (the `AudioListenerSystem` reading
    // a 3D camera) sets a real vector and opts the scene into panning.
    //
    // A zero vector is the same degenerate facing `voice_pan` already centres
    // on, so there is one rule rather than a separate "was it set" flag.
    Vec3 listener_forward{};

    // The listener's up axis, used with `listener_forward` to build the right
    // axis. Kept separate from forward because a listener may roll (a camera on a
    // banking aircraft); deriving right from forward and world-up alone would
    // make the pan ignore the roll. Ignored while `listener_forward` is zero.
    Vec3 listener_up{0.0f, 1.0f, 0.0f};

    // The listener's linear velocity, in world units per second, for the Doppler
    // shift. The zero vector (the default) means "the ear is still", so a moving
    // source is the only thing that shifts pitch and a scene that sets nothing
    // keeps its mix. Consulted only for positional voices with a real cone or a
    // non-zero source velocity.
    Vec3 listener_velocity{};

    // The speed of sound in the scene's world units per second, for the Doppler
    // shift. The default is the speed of sound in air (343 m/s) for a scene whose
    // unit is a metre, which is the convention the physics gravity default uses.
    // A scene that authors its own scale sets this to match, and the shift scales
    // with it: a larger speed of sound means a smaller, subtler shift.
    f32 speed_of_sound = 343.0f;

    // Whether the Doppler shift is applied at all. False (the default) keeps
    // every existing scene mixing byte for byte: the factor is 1 and pitch is
    // unchanged, so this refinement is opt-in like panning and directivity.
    bool doppler_enabled = false;

    // Whether panning is active. False while `listener_forward` is zero, which
    // is the default and every 2D scene: the mixer then applies no per-ear gain,
    // so a centred voice keeps exactly its authored level rather than the -3 dB
    // a constant-power law puts at the centre. Only a listener with a real facing
    // (a 3D camera) opts in, and only then does the pan law apply - which is why
    // enabling it does not retroactively change a mix that never had an ear
    // direction.
    [[nodiscard]] bool has_orientation() const noexcept { return listener_forward.length_squared() > 0.0f; }

    // The time constant, in seconds, of the one-pole smoothing applied to a
    // positional voice's pan. 0 (the default) disables smoothing, so the pan
    // jumps to the freshly computed value and every existing mix is unchanged
    // byte for byte.
    //
    // With a positive value the recorded pan (`voice.pan`) eases toward the
    // target by `1 - exp(-dt / pan_smoothing_seconds)` on each mixer call, where
    // `dt` is that call's frame count over the output rate. A source that
    // crosses the listener - or is teleported across it - therefore sweeps
    // instead of snapping, which is what removes the click. The constant is a
    // property of the mix, not the voice: every positional voice is smoothed by
    // the same rule, and a voice whose pan is already at its target is
    // unchanged.
    f32 pan_smoothing_seconds = 0.0f;

    // Whether the front/back head-shadow cue is applied. Off by default, and
    // only meaningful together with a facing, so a scene authored before this
    // refinement - and every 2D scene - mixes byte for byte as it did. A game
    // with an ear direction opts in once and every positional voice gains the
    // front/back cue; a voice whose `shadow` resolves to 0 is still bypassed, so
    // opting in does not touch a source in front of or level with the listener.
    bool front_back_enabled = false;

    // The cutoff of the head-shadow low-pass, in Hz, at full shadow. A source
    // directly behind the listener is darkened by a one-pole low-pass at this
    // frequency, mixed in by its shadow strength (1 directly behind, 0 in front,
    // so the filter fades in as the source swings rearward). The default
    // (2000 Hz) is the dull, occluded timbre of a sound behind the head while
    // leaving a front source untouched. A game can lower it for a darker cue.
    f32 head_shadow_cutoff_hz = 2000.0f;

    // The group-bus table. `buses[voice.bus].gain` scales the voice when its bus
    // index is in range. The master bus is *not* in this table: its gain travels
    // in `master_gain`, so there is a single source of truth for the master. An
    // empty table (the common case) means no groups, master only.
    const AudioBus* buses = nullptr;
    u32 bus_count = 0;

    // The gain of the implicit master bus. Every voice's output is multiplied by
    // it, on a group bus or not, so muting the master silences the whole mix in
    // one number. Because scaling is linear this is identical to summing the
    // buses and scaling the sum.
    f32 master_gain = 1.0f;

    // Whether any group bus is soloed. While one is, every bus that is not
    // soloed contributes silence; the master bus is not a group and keeps its
    // own gain, so an unrouted voice is unaffected by a group's solo.
    [[nodiscard]] bool any_solo() const noexcept {
        if (buses == nullptr) {
            return false;
        }
        for (u32 i = 0; i < bus_count; ++i) {
            if (buses[i].solo) {
                return true;
            }
        }
        return false;
    }

    // The level a voice's bus applies: 0 for a muted bus, 0 for a non-soloed bus
    // while another bus is soloed, and the authored `gain` otherwise. Mute and
    // solo never overwrite `gain`, so clearing both restores the authored level.
    [[nodiscard]] f32 bus_gain(u32 index) const noexcept {
        if (index >= bus_count || buses == nullptr) {
            return 1.0f;
        }
        const AudioBus& bus = buses[index];
        if (bus.mute || (any_solo() && !bus.solo)) {
            return 0.0f;
        }
        return bus.gain;
    }
};

// The output-channel sample for `frame` of `clip`, up-mixing mono to every
// channel. Channels beyond a multi-channel clip wrap, which is a well-defined
// answer for a layout mismatch rather than an out-of-range read.
[[nodiscard]] f32 clip_sample(const AudioClip& clip, u64 frame, u32 out_channel) noexcept;

// The output-channel sample for `frame` of an interleaved block of
// `source_channels`. The same rule clip_sample applies to a clip: mono is
// up-mixed to every output channel, and a multi-channel block maps each output
// channel onto the block's channels in order. Used by a streaming voice, whose
// samples come from an AudioStream rather than an AudioClip.
[[nodiscard]] f32 block_sample(const f32* samples, u32 source_channels, u64 frame, u32 out_channel) noexcept;

// The gain a voice's samples are scaled by before the master bus: its own gain,
// its distance attenuation (1 for a non-positional voice), and the gain of the
// bus it routes to. Factored out so a clip voice and a streaming voice are
// scaled by exactly the same rule, and a change to the rule cannot drift between
// them. As a side effect it records the attenuation it applied on `voice`, which
// is the value the diagnostics expose.
//
// This is the voice's *level*, not its per-ear gain: panning is applied per
// output channel on top of it (see pan_gain), because a stereo pan is a different
// gain for the left and right ears rather than one number for the voice. The
// level folds in the directivity cone as well as distance attenuation: a source
// facing away from the listener is quieter than one facing it.
//
// Also advances the recorded pan by one smoothing step: `elapsed_seconds` is the
// call's duration, so a caller that knows its frame count and output rate passes
// `frames / rate`. The default 0 means "no time passed", which makes the step
// instantaneous and leaves the pre-smoothing behaviour exact.
[[nodiscard]] f32 voice_level(Voice& voice, const MixParams& params, f32 elapsed_seconds = 0.0f) noexcept;

// The pan the mixer computes for a voice, in [-1, 1], and records on
// `voice.pan`. 0 for a non-positional voice, and 0 when the listener has no
// facing (`params.has_orientation()` is false, or the facing is degenerate: a
// zero forward vector, or one parallel to `listener_up`), so the voice is
// centred rather than panned by a right axis that does not exist.
//
// The pan is the direction from the listener to the voice projected onto the
// listener's right axis: a voice to the right is positive, one behind is centred
// (its right component is zero), and one directly overhead is centred too. This
// is the standard first-order model and is deliberately not a full HRTF - it
// gives left/right separation, which is the audible half of spatialisation, and
// leaves front/back and elevation to a future head-related filter.
[[nodiscard]] f32 voice_pan(const Voice& voice, const MixParams& params) noexcept;

// One smoothing step of a pan toward a target.
//
// A one-pole exponential approach: with a positive `time_constant_seconds` and
// `elapsed_seconds`, returns
//
//     current + (target - current) * (1 - exp(-elapsed / time_constant))
//
// so a larger time constant moves a smaller fraction per call and the pan
// approaches the target without overshooting. Returns `target` when either
// duration is zero - smoothing disabled, or a call with no frames - and when
// `current` already equals `target`, so a settled pan is bit-for-bit unchanged.
//
// Inputs and the result are clamped to [-1, 1], the pan law's domain, so a
// caller cannot record a value `pan_gain` would have to clamp again. Total and
// pure, so the tests assert the step directly as well as through the mixer.
[[nodiscard]] f32 smoothed_pan(f32 current, f32 target, f32 elapsed_seconds, f32 time_constant_seconds) noexcept;

// The fade envelope for one output frame of a voice, in [0, 1].
//
// `output_frame` is the frame's index within the current mix call, so the
// elapsed time is resolved from the voice's own counters (`fade_frames` for the
// fade-in, `stop_frames` for the fade-out) rather than from the call's start.
// That is what makes the ramp a per-sample slope instead of one step per frame.
//
// A fade-in of zero (the default) contributes 1, so the voice is at full gain
// immediately. While `stopping` is set, a zero fade-out contributes 0 - the
// voice is released with no ramp - and a positive one falls linearly to 0 at the
// end of the ramp. A zero sample rate disables both ramps and returns 1, so a
// degenerate configuration leaves the mix untouched rather than silencing it.
//
// Total and pure, so the tests assert it directly as well as through the mixer.
[[nodiscard]] f32 fade_envelope(const Voice& voice, u64 output_frame, u32 output_sample_rate) noexcept;

// The front/back head-shadow strength for a voice, in [0, 1], and recorded on
// `voice.shadow`.
//
// Panning alone cannot tell a source in front from one behind: both project to
// the same point on the listener's right axis, so both centre. The missing cue
// is the *head shadow*: the head sits between a rear source and the ears and
// dulls its high frequencies, while a front source reaches the ears unoccluded.
// This function computes how much of that shadow to apply - the component of the
// direction from the listener to the voice along the listener's *backward* axis
// (-forward). It is 0 for a source in front of or level with the listener, 1 for
// one directly behind, and rises smoothly between, so a source swung from the
// side toward the rear darkens as it goes.
//
// The value is 0 for a non-positional voice, for a listener with no facing, or
// when the cue is disabled, so the filter is bypassed and the mix is unchanged.
// It is total and pure, so it is called directly by the tests.
[[nodiscard]] f32 shadow_strength(const Voice& voice, const MixParams& params) noexcept;

// The one-pole low-pass coefficient for a head-shadow cutoff at `cutoff_hz`
// against an output rate of `sample_rate`.
//
// A one-pole low-pass `y[n] = y[n-1] + a * (x[n] - y[n-1])` has `a = 1 -
// exp(-2*pi*fc/fs)`: near 1 when the cutoff is a large fraction of the sample
// rate (little smoothing, so the filter passes nearly everything) and small when
// the cutoff is low (heavy smoothing, so it darkens). The mixer resolves this
// once per voice from the shadow cutoff; a stronger shadow mixes more of the
// filter's output in (see shadow_strength), so a smaller coefficient is a darker
// sound.
//
// Total and pure: a non-positive sample rate or cutoff returns 1 (no filtering),
// so a degenerate configuration passes the signal rather than silencing it, and
// the result is clamped to [0, 1] so the filter is always stable.
[[nodiscard]] f32 head_shadow_coefficient(f32 cutoff_hz, u32 sample_rate) noexcept;

// Adds one streaming voice's already-decoded interleaved samples to `output`,
// which is *not* cleared and must already hold the clip voices' contribution:
// mix_voices applies the master gain over the whole sum, so a streaming voice is
// added after it and carries the master gain itself. `source_frames` frames were
// decoded from the stream at its own rate; `frames` output frames are added,
// reading source frame `(u64)(f * ratio)` for output frame `f`, where
// `ratio = stream_rate / output_rate` - the same nearest-sample resampling
// mix_voices applies to a clip. Samples are scaled by voice_level() and the
// master gain. The stream cursor is owned by the caller, so nothing is advanced
// here. `output_sample_rate` is needed only to resolve the head-shadow filter's
// coefficient for this voice. Returns the peak absolute sample in `output` after
// the addition, for the caller's metering.
[[nodiscard]] f32 add_streamed_voice(Voice& voice, const f32* samples, u32 source_frames, u32 frames, f32* output,
                                     u32 out_channels, f64 ratio, u32 output_sample_rate,
                                     const MixParams& params = {}) noexcept;

// Mixes `voice_count` voices into `output` and advances their read positions.
//
// This is the whole of the mixing maths, kept as a pure function: it touches no
// device, no scene, and no resource manager, so it can be called directly by a
// test with hand-built voices and asserted sample by sample. `AudioSystem` is a
// thin driver around it: it turns a delta time into a frame count, calls this,
// and submits the result to a device.
//
// `output` holds `frames * out_channels` interleaved samples and is *cleared*
// first, then each voice's contribution is added. Every voice reads its clip at
// a rate of
//
//     ratio = (clip.sample_rate / output_sample_rate) * pitch
//
// clip frames per output frame, which is what makes pitch a resampling ratio and
// not just a speed change. A looping voice wraps at the end of its clip; a
// one-shot voice is marked finished once past the end and contributes nothing
// afterwards.
//
// Each voice's contribution is scaled by
//
//     voice.gain * attenuation * cone_gain * params.master_gain * bus_gain
//
// where `attenuation` is distance_attenuation() for a positional voice and 1
// otherwise, `cone_gain` is cone_attenuation() for a positional voice with a
// cone axis and 1 otherwise, and `bus_gain` is the level of the voice's bus (1
// when it is on no bus, 0 for a muted bus, and 0 for a bus that is not soloed
// while another one is). A non-positional voice on no bus therefore keeps
// exactly its authored gain, which is the behaviour that existed before this
// refinement.
//
// A positional voice is additionally panned across the output channels by
// voice_pan() and pan_gain(): its level is multiplied by a per-ear gain so a
// sound to the listener's right is louder in the right ear. Panning applies only
// when the listener has a facing (`params.has_orientation()`), so a 2D scene - a
// position but no ear direction - mixes exactly as it did before, and only when
// the output is stereo (`out_channels >= 2`); a mono output is centred. The pan
// touches channels 0 and 1 only, so a third or later channel (a surround layout)
// is centred, because the pan model has no opinion about it. A non-positional
// voice is never panned.
//
// Returns the peak absolute sample written, so a caller can report or meter the
// output without rescanning it.
[[nodiscard]] f32 mix_voices(Voice* voices, usize voice_count, f32* output, u32 frames, u32 out_channels,
                             u32 output_sample_rate, const MixParams& params = {});

} // namespace fe::audio
