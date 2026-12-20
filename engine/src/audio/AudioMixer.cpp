// Copyright (c) 2026 sqm
// SPDX-License-Identifier: MIT
#include "fe/audio/AudioMixer.h"

#include <algorithm>
#include <cmath>

namespace fe::audio {

f32 clip_sample(const AudioClip& clip, u64 frame, u32 out_channel) noexcept {
    const u32 channels = clip.channels();
    if (channels == 0) {
        return 0.0f;
    }
    // Mono is up-mixed to every output channel; a multi-channel clip maps each
    // output channel onto the clip's channels in order.
    const u32 source_channel = channels == 1 ? 0 : out_channel % channels;
    const u64 index = frame * channels + source_channel;
    const std::vector<f32>& samples = clip.samples();
    if (index >= samples.size()) {
        return 0.0f;
    }
    return samples[static_cast<usize>(index)];
}

f32 pan_gain(f32 pan, u32 channel) noexcept {
    // Only the two ears have a pan; a third or later channel (a surround layout)
    // and a mono output (channel 0 of one channel) are centred. The caller
    // guards the mono case by only panning when out_channels >= 2, but the
    // function is total on its own so a direct test cannot reach a surprising
    // value.
    if (channel > 1) {
        return 1.0f;
    }

    // Clamp so a caller that computed a pan slightly outside [-1, 1] (a rounding
    // error in a normalised direction) is centred/hard-panned rather than fed to
    // cos/sin outside the first quadrant.
    const f32 clamped = pan < -1.0f ? -1.0f : (pan > 1.0f ? 1.0f : pan);

    // Constant-power pan: the pan angle sweeps a quarter turn, and the two gains
    // are its cosine and sine. `pan = -1` is angle 0 (left = cos 0 = 1, right =
    // sin 0 = 0); `pan = +1` is angle pi/2 (left = 0, right = 1); `pan = 0` is
    // pi/4, where both are sqrt(2)/2 and the powers sum to 1.
    const f32 angle = (clamped + 1.0f) * 0.5f * (kPi * 0.5f);
    return channel == 0 ? std::cos(angle) : std::sin(angle);
}

f32 voice_pan(const Voice& voice, const MixParams& params) noexcept {
    // A non-positional voice has no place in space, so it is never panned. A
    // listener with no facing (the default, and every 2D scene) has no right
    // axis, so panning is off entirely rather than relative to an invented ear.
    if (!voice.spatial || !params.has_orientation()) {
        return 0.0f;
    }

    const Vec3 forward = params.listener_forward.normalized();
    const Vec3 up = params.listener_up.normalized();
    const Vec3 right = forward.cross(up);
    const f32 right_len = right.length();
    if (right_len <= 0.0f) {
        // forward is parallel to up (or up is zero): no right axis exists.
        return 0.0f;
    }

    // Direction from the ear to the sound, normalised so the pan is a pure
    // direction and does not grow with distance (distance is attenuation's job).
    const Vec3 offset = voice.world_position - params.listener_position;
    const f32 distance = offset.length();
    if (distance <= 0.0f) {
        // At the ear there is no direction to pan by.
        return 0.0f;
    }

    // The pan is the component of the direction along the right axis, which is
    // already in [-1, 1] because both vectors are unit length. Positive is to the
    // right.
    return (offset / distance).dot(right / right_len);
}

f32 smoothed_pan(f32 current, f32 target, f32 elapsed_seconds, f32 time_constant_seconds) noexcept {
    const f32 from = std::clamp(current, -1.0f, 1.0f);
    const f32 to = std::clamp(target, -1.0f, 1.0f);

    // Smoothing off (the default), or a call with no time in it: the pan is the
    // freshly computed one. Also the exact fixed point, so a settled pan does not
    // drift by a rounding error every frame.
    if (time_constant_seconds <= 0.0f || elapsed_seconds <= 0.0f || from == to) {
        return to;
    }

    // One-pole: the fraction of the remaining distance covered in this call. A
    // small elapsed time or a large constant moves a small step, so the pan
    // approaches the target asymptotically and never overshoots.
    const f32 alpha = 1.0f - std::exp(-elapsed_seconds / time_constant_seconds);
    return std::clamp(from + (to - from) * alpha, -1.0f, 1.0f);
}

f32 fade_envelope(const Voice& voice, u64 output_frame, u32 output_sample_rate) noexcept {
    if (output_sample_rate == 0) {
        return 1.0f;
    }
    const f64 rate = static_cast<f64>(output_sample_rate);

    f32 envelope = 1.0f;
    if (voice.fade_in_seconds > 0.0f) {
        const f64 elapsed = static_cast<f64>(voice.fade_frames + output_frame) / rate;
        const f32 ramp = static_cast<f32>(std::clamp(elapsed / static_cast<f64>(voice.fade_in_seconds), 0.0, 1.0));
        envelope *= ramp;
    }
    if (voice.stopping) {
        if (voice.fade_out_seconds <= 0.0f) {
            return 0.0f;
        }
        const f64 elapsed = static_cast<f64>(voice.stop_frames + output_frame) / rate;
        const f32 ramp =
            static_cast<f32>(std::clamp(1.0 - elapsed / static_cast<f64>(voice.fade_out_seconds), 0.0, 1.0));
        envelope *= ramp;
    }
    return envelope;
}

f32 shadow_strength(const Voice& voice, const MixParams& params) noexcept {
    // A non-positional voice has no place in space; a listener with no facing
    // has no front or back; and the cue is opt-in. Each of those leaves the
    // filter bypassed, so the mix is unchanged.
    if (!voice.spatial || !params.front_back_enabled || !params.has_orientation()) {
        return 0.0f;
    }

    const Vec3 forward = params.listener_forward.normalized();
    const Vec3 offset = voice.world_position - params.listener_position;
    const f32 distance = offset.length();
    if (distance <= 0.0f) {
        // At the ear there is no direction to be in front of or behind.
        return 0.0f;
    }

    // How far along the backward axis (-forward) the source sits: 1 directly
    // behind, 0 to the side or in front. Clamped at 0 so a front source is never
    // filtered - only the rear half casts a head shadow.
    const f32 behind = -(offset / distance).dot(forward);
    return behind > 0.0f ? behind : 0.0f;
}

f32 head_shadow_coefficient(f32 cutoff_hz, u32 sample_rate) noexcept {
    // A non-positive rate or cutoff has no meaningful pole; pass the signal
    // rather than silencing it.
    if (cutoff_hz <= 0.0f || sample_rate == 0) {
        return 1.0f;
    }
    const f32 coefficient = 1.0f - std::exp(-2.0f * kPi * cutoff_hz / static_cast<f32>(sample_rate));
    return std::clamp(coefficient, 0.0f, 1.0f);
}

f32 distance_attenuation(f32 distance, f32 min_distance, f32 max_distance, DistanceModel model, f32 rolloff) noexcept {
    // Full gain at or inside min_distance, silence at or past max_distance. The
    // curve in between is one of the three models, each rescaled so it reaches
    // exactly zero at the cutoff.
    if (distance <= min_distance) {
        return 1.0f;
    }
    if (distance >= max_distance) {
        return 0.0f;
    }
    // A degenerate span (min <= 0, or max <= min) has no interior: the two
    // branches above already returned, so reach here only with a usable span.
    if (min_distance <= 0.0f) {
        return 0.0f;
    }
    // A non-positive rolloff means "the default": it keeps every model total,
    // since each formula divides by a function of r.
    const f32 exponent = rolloff > 0.0f ? rolloff : 1.0f;
    const f32 x = distance / min_distance;
    const f32 m = max_distance / min_distance;
    switch (model) {
    case DistanceModel::Linear: {
        const f32 gain = 1.0f - (exponent * (x - 1.0f)) / (m - 1.0f);
        return gain < 0.0f ? 0.0f : gain;
    }
    case DistanceModel::Exponential: {
        const f32 far_term = std::exp(-exponent * m);
        const f32 span = std::exp(-exponent) - far_term;
        if (span <= 0.0f) {
            return 0.0f;
        }
        return (std::exp(-exponent * x) - far_term) / span;
    }
    case DistanceModel::InverseClamped:
    default: {
        // The inverse-distance falloff: (x^-r - m^-r) / (1 - m^-r), which at
        // r = 1 is the (1/d - 1/max) / (1/min - 1/max) this mixer has always
        // applied.
        const f32 far_term = std::pow(m, -exponent);
        const f32 span = 1.0f - far_term;
        if (span <= 0.0f) {
            return 0.0f;
        }
        return (std::pow(x, -exponent) - far_term) / span;
    }
    }
}

f32 block_sample(const f32* samples, u32 source_channels, u64 frame, u32 out_channel) noexcept {
    if (samples == nullptr || source_channels == 0) {
        return 0.0f;
    }
    const u32 source_channel = source_channels == 1 ? 0 : out_channel % source_channels;
    return samples[frame * source_channels + source_channel];
}

f32 voice_level(Voice& voice, const MixParams& params, f32 elapsed_seconds) noexcept {
    // The recorded pan is the smoothing filter's state, so read it before the
    // reset below and let the step carry across calls.
    const f32 previous_pan = voice.pan;
    voice.attenuation = 1.0f;
    voice.pan = 0.0f;
    voice.cone_gain = 1.0f;
    voice.shadow = 0.0f;
    if (voice.spatial) {
        const Vec3 offset = voice.world_position - params.listener_position;
        voice.attenuation = distance_attenuation(offset.length(), voice.min_distance, voice.max_distance,
                                                 voice.distance_model, voice.rolloff);
        voice.pan = smoothed_pan(previous_pan, voice_pan(voice, params), elapsed_seconds, params.pan_smoothing_seconds);
        voice.shadow = shadow_strength(voice, params);

        // Directivity: the angle between the source's cone axis and the direction
        // from the source to the listener. A zero cone axis is "no cone" (the
        // default), so the gain stays 1 and an omnidirectional source is
        // unaffected. A source and listener at the same point has no direction to
        // measure, so it is treated as facing the listener (gain 1).
        const f32 axis_length = voice.cone_direction.length();
        const f32 distance = offset.length();
        if (axis_length > 0.0f && distance > 0.0f) {
            const Vec3 axis = voice.cone_direction / axis_length;
            // `offset` is source-minus-listener, so the direction from the source
            // to the listener is its negation: listener - source, normalised.
            const Vec3 to_listener = (params.listener_position - voice.world_position) / distance;
            const f32 cos_angle = std::clamp(axis.dot(to_listener), -1.0f, 1.0f);
            const f32 angle_degrees = std::acos(cos_angle) * (180.0f / kPi);
            voice.cone_gain = cone_attenuation(angle_degrees, voice.cone_inner_degrees, voice.cone_outer_degrees,
                                               voice.cone_outer_gain);
        }
    }
    return voice.gain * voice.attenuation * voice.cone_gain * params.bus_gain(voice.bus);
}

f32 cone_attenuation(f32 angle_degrees, f32 inner_degrees, f32 outer_degrees, f32 outer_gain) noexcept {
    // A cone that covers the whole sphere, or one whose inner angle already
    // reaches its outer angle, has no falloff region: it is omnidirectional.
    if (inner_degrees >= 180.0f || outer_degrees <= inner_degrees) {
        return 1.0f;
    }
    // Only attenuate: a gain above 1 would boost the source, which directivity is
    // not for.
    const f32 outer = outer_gain < 0.0f ? 0.0f : (outer_gain > 1.0f ? 1.0f : outer_gain);

    if (angle_degrees <= inner_degrees) {
        return 1.0f;
    }
    if (angle_degrees >= outer_degrees) {
        return outer;
    }
    // Linear ramp from full gain at the inner edge to `outer` at the outer edge.
    const f32 t = (angle_degrees - inner_degrees) / (outer_degrees - inner_degrees);
    return 1.0f + (outer - 1.0f) * t;
}

f32 doppler_factor(f32 speed_of_sound, const Vec3& source_position, const Vec3& source_velocity,
                   const Vec3& listener_position, const Vec3& listener_velocity) noexcept {
    // A non-positive speed of sound is a degenerate world; no shift.
    if (speed_of_sound <= 0.0f) {
        return 1.0f;
    }
    const Vec3 offset = listener_position - source_position;
    const f32 distance = offset.length();
    if (distance <= 0.0f) {
        // At the ear there is no line to project the velocities onto.
        return 1.0f;
    }
    // The unit vector from the source to the listener. A velocity's component
    // along it is positive when that body moves towards the other.
    const Vec3 to_listener = offset / distance;
    const f32 source_towards = source_velocity.dot(to_listener);
    const f32 listener_towards = listener_velocity.dot(to_listener);

    // The classic Doppler relation
    //
    //     f_observed = f_emitted * (c - v_listener) / (c - v_source)
    //
    // with each velocity measured positive *towards* the other. A listener
    // closing on the source raises the numerator (a pitch-up); a source closing
    // on the listener lowers the denominator (also a pitch-up). That is the same
    // relation the engine exposes as a playback-rate factor.
    const f32 numerator = speed_of_sound - listener_towards;
    const f32 denominator = speed_of_sound - source_towards;
    if (numerator <= 0.0f || denominator <= 0.0f) {
        // A supersonic (or faster) closing speed would invert the ratio or divide
        // by zero; clamp to "no shift" rather than produce a nonsense pitch.
        return 1.0f;
    }
    const f32 factor = numerator / denominator;
    // Keep the shift audible but bounded: a runaway velocity must not pitch the
    // voice to an absurd rate (a resampling step that would read the clip
    // hundreds of frames per output frame).
    return std::clamp(factor, 0.25f, 4.0f);
}

// Applies the head-shadow low-pass to one already-scaled sample, per ear.
//
// `strength` is the front/back shadow in [0, 1] (see shadow_strength). A zero
// strength is the bypass: the input is returned untouched and the filter state is
// left alone, so a source in front of or level with the listener - and every mix
// before this cue existed - comes out bit for bit as it went in. A positive
// strength mixes in a one-pole low-pass at a cutoff that falls as the strength
// rises, so a rear source is progressively darkened; the filter's own state
// carries the tail across calls. A source exactly behind keeps a real (if dull)
// signal, never silence, so the cue is a timbre change rather than a level one
// that would double distance attenuation.
f32 head_shadow_sample(f32 sample, f32 strength, f32 coefficient, f32& state) noexcept {
    if (strength <= 0.0f) {
        return sample;
    }
    state += coefficient * (sample - state);
    return sample + strength * (state - sample);
}

f32 add_streamed_voice(Voice& voice, const f32* samples, u32 source_frames, u32 frames, f32* output, u32 out_channels,
                       f64 ratio, u32 output_sample_rate, const MixParams& params) noexcept {
    if (samples == nullptr || output == nullptr || source_frames == 0 || frames == 0 || out_channels == 0) {
        return 0.0f;
    }
    // A stop with no fade-out releases the voice at once, exactly as mix_voices
    // does for a clip voice.
    if (voice.stopping && voice.fade_out_seconds <= 0.0f) {
        voice.playing = false;
        voice.fade_gain = 0.0f;
        return 0.0f;
    }
    // The level is resolved exactly as a clip voice's is, then the master gain is
    // applied here because mix_voices already folded it into the sum these
    // samples are added to. The pan smoothing step uses this call's duration, so
    // a streamed voice eases at the same rate as a clip voice.
    const f32 elapsed_seconds =
        output_sample_rate > 0 ? static_cast<f32>(frames) / static_cast<f32>(output_sample_rate) : 0.0f;
    const f32 level = voice_level(voice, params, elapsed_seconds) * params.master_gain;
    const u32 source_channels = voice.stream_channels == 0 ? out_channels : voice.stream_channels;
    if (ratio <= 0.0) {
        ratio = 1.0;
    }

    // Doppler applies to a streamed voice exactly as it does to a clip voice:
    // the same factor on the same resampling ratio, so a passing siren shifts
    // pitch the same way whether it is streamed or fully loaded.
    const f32 doppler = params.doppler_enabled && voice.spatial
                            ? doppler_factor(params.speed_of_sound, voice.world_position, voice.velocity,
                                             params.listener_position, params.listener_velocity)
                            : 1.0f;
    voice.doppler = doppler;
    ratio *= static_cast<f64>(doppler);

    // Panning, exactly as mix_voices applies it: the same per-ear gains on the
    // same two channels, so a streamed spatial voice and a clip spatial voice
    // pan identically.
    const bool pan_active = voice.spatial && out_channels >= 2 && params.has_orientation();
    const f32 left_gain = pan_active ? pan_gain(voice.pan, 0) : 1.0f;
    const f32 right_gain = pan_active ? pan_gain(voice.pan, 1) : 1.0f;

    // The head-shadow cutoff for this voice, resolved once: a stronger shadow is
    // a lower cutoff is a smaller coefficient is a darker sound. Bypassed when
    // the voice's shadow is 0 (the front half), in which case the filter is
    // never touched.
    const f32 shadow_coefficient = head_shadow_coefficient(params.head_shadow_cutoff_hz, output_sample_rate);

    u64 produced = 0;
    for (u32 f = 0; f < frames; ++f) {
        const u64 source_frame = static_cast<u64>(static_cast<f64>(f) * ratio);
        if (source_frame >= source_frames) {
            // The decoded block ran out before the output request did; the rest
            // of this voice's contribution is silence.
            break;
        }
        const usize base = static_cast<usize>(f) * out_channels;
        const f32 envelope = fade_envelope(voice, produced, output_sample_rate);
        voice.fade_gain = envelope;
        for (u32 c = 0; c < out_channels; ++c) {
            const f32 channel_gain = c == 0 ? left_gain : (c == 1 ? right_gain : 1.0f);
            const f32 raw = block_sample(samples, source_channels, source_frame, c) * level * envelope * channel_gain;
            f32& state =
                c == 0 ? voice.shadow_state_left : (c == 1 ? voice.shadow_state_right : voice.shadow_state_left);
            output[base + c] += head_shadow_sample(raw, voice.shadow, shadow_coefficient, state);
        }
        ++produced;
    }
    voice.fade_frames += produced;
    if (voice.stopping) {
        voice.stop_frames += produced;
    }

    if (voice.stopping && voice.fade_out_seconds > 0.0f && output_sample_rate > 0 &&
        static_cast<f64>(voice.stop_frames) + 1e-6 >=
            static_cast<f64>(voice.fade_out_seconds) * static_cast<f64>(output_sample_rate)) {
        voice.playing = false;
    }

    f32 peak = 0.0f;
    for (usize i = 0; i < static_cast<usize>(frames) * out_channels; ++i) {
        peak = std::max(peak, std::abs(output[i]));
    }
    return peak;
}

f32 mix_voices(Voice* voices, usize voice_count, f32* output, u32 frames, u32 out_channels, u32 output_sample_rate,
               const MixParams& params) {
    if (output == nullptr || frames == 0 || out_channels == 0) {
        return 0.0f;
    }

    const usize total_samples = static_cast<usize>(frames) * out_channels;
    std::fill(output, output + total_samples, 0.0f);

    if (output_sample_rate == 0) {
        return 0.0f;
    }

    const f64 output_rate = static_cast<f64>(output_sample_rate);
    // This call's duration, for the pan smoothing step: the mixer is called once
    // per frame, so one call is one step regardless of how many frames it mixes.
    const f32 elapsed_seconds = static_cast<f32>(frames) / static_cast<f32>(output_sample_rate);

    for (usize v = 0; v < voice_count; ++v) {
        Voice& voice = voices[v];
        if (!voice.active()) {
            continue;
        }

        // A stop with no fade-out releases the voice immediately: the envelope is
        // silent, so there is nothing left to mix. This is the pre-fade stop,
        // exactly, and it is also what keeps a zero fade-out from holding a voice
        // alive for a ramp it does not have.
        if (voice.stopping && voice.fade_out_seconds <= 0.0f) {
            voice.playing = false;
            voice.fade_gain = 0.0f;
            continue;
        }

        // Resolve the voice's level once per call: its own gain, the distance
        // attenuation (1 for a non-positional voice), and the gain of the bus it
        // routes to. The master gain is applied to the sum at the end, which is
        // equivalent to folding it in here because scaling is linear. A level of
        // zero (a muted bus, a silent source, a voice past its cutoff) still
        // advances the read position through the normal path below, so unmuting
        // resumes at the right place rather than replaying from where it stopped.
        const f32 level = voice_level(voice, params, elapsed_seconds);

        // Panning: a per-ear gain applied on top of the level, computed once per
        // voice because it depends only on the voice and the listener, not on the
        // frame. `pan_active` is false for a mono output or a listener with no
        // facing, in which case both gains are 1 and the loop below multiplies by
        // 1 - the pre-panning path, exactly.
        const bool pan_active = voice.spatial && out_channels >= 2 && params.has_orientation();
        const f32 left_gain = pan_active ? pan_gain(voice.pan, 0) : 1.0f;
        const f32 right_gain = pan_active ? pan_gain(voice.pan, 1) : 1.0f;

        // The head-shadow cutoff for this voice, resolved once (see the streamed
        // path). A zero shadow bypasses the filter entirely.
        const f32 shadow_coefficient = head_shadow_coefficient(params.head_shadow_cutoff_hz, output_sample_rate);

        const AudioClip& clip = *voice.clip;
        const u64 clip_frames = clip.frame_count();
        if (clip_frames == 0) {
            // An empty clip is silent; a one-shot is done immediately.
            if (!voice.loop) {
                voice.finished = true;
            }
            continue;
        }

        // The frame range a looping voice repeats. A zero-length authored range
        // (the default) means the whole clip, so an existing looping voice wraps
        // exactly as it did. The range is clamped again here, not only in the
        // AudioSystem, so a Voice built directly by a caller cannot read past the
        // clip. A non-looping voice ignores the region and stops at the end.
        const f64 clip_length = static_cast<f64>(clip_frames);
        f64 loop_start = 0.0;
        f64 loop_end = clip_length;
        if (voice.loop && voice.loop_end > voice.loop_start) {
            loop_start = std::clamp(voice.loop_start, 0.0, clip_length);
            loop_end = std::clamp(voice.loop_end, loop_start, clip_length);
        }

        // Clip frames consumed per output frame. The first factor is the
        // resampling ratio between the clip's rate and the output rate; the
        // second is the authored pitch. Combining them is what keeps a clip at
        // the right speed when the device runs at a different rate than it was
        // recorded at. The Doppler factor multiplies in as a third term: a
        // closing source reads faster (higher pitch), a receding one slower.
        const f32 doppler = params.doppler_enabled && voice.spatial
                                ? doppler_factor(params.speed_of_sound, voice.world_position, voice.velocity,
                                                 params.listener_position, params.listener_velocity)
                                : 1.0f;
        voice.doppler = doppler;
        const f64 ratio = (static_cast<f64>(clip.sample_rate()) / output_rate) * static_cast<f64>(voice.pitch) *
                          static_cast<f64>(doppler);

        // The fade ramp advances once per *mixed* frame, so it is counted here and
        // added to the voice's counters after the loop; incrementing them inside
        // the loop would advance the envelope twice per output frame.
        u64 produced = 0;
        for (u32 f = 0; f < frames; ++f) {
            if (voice.position >= loop_end) {
                if (voice.loop) {
                    // Wrap to the region's start; fmod rather than a subtraction
                    // so a large step (a long frame) still lands inside it. The
                    // remainder is taken past the end, so a step that overshoots
                    // keeps its phase rather than restarting at the boundary.
                    const f64 span = loop_end - loop_start;
                    voice.position = span > 0.0 ? loop_start + std::fmod(voice.position - loop_end, span) : loop_start;
                } else {
                    voice.finished = true;
                    break;
                }
            }

            const u64 read_frame = static_cast<u64>(voice.position);
            const usize base = static_cast<usize>(f) * out_channels;
            const f32 envelope = fade_envelope(voice, produced, output_sample_rate);
            voice.fade_gain = envelope;
            for (u32 c = 0; c < out_channels; ++c) {
                // Channels 0 and 1 carry the pan; a third or later channel is
                // centred (pan_gain returns 1 for it), and a mono output never
                // reaches here with pan_active true.
                const f32 channel_gain = c == 0 ? left_gain : (c == 1 ? right_gain : 1.0f);
                const f32 raw = clip_sample(clip, read_frame, c) * level * envelope * channel_gain;
                f32& state =
                    c == 0 ? voice.shadow_state_left : (c == 1 ? voice.shadow_state_right : voice.shadow_state_left);
                output[base + c] += head_shadow_sample(raw, voice.shadow, shadow_coefficient, state);
            }
            voice.position += ratio;
            ++voice.frames_played;
            ++produced;
        }
        voice.fade_frames += produced;
        if (voice.stopping) {
            voice.stop_frames += produced;
        }

        // The fade-out is complete: release the voice, so the AudioSystem drops it
        // the same way it drops a finished one-shot.
        if (voice.stopping && voice.fade_out_seconds > 0.0f &&
            static_cast<f64>(voice.stop_frames) + 1e-6 >= static_cast<f64>(voice.fade_out_seconds) * output_rate) {
            voice.playing = false;
        }
    }

    // The master bus: one scale over the summed output. Applying it after the
    // sum is what makes it "the buses sum into the master", and it is the same
    // value as folding it into every voice's level.
    f32 peak = 0.0f;
    for (usize i = 0; i < total_samples; ++i) {
        output[i] *= params.master_gain;
        peak = std::max(peak, std::abs(output[i]));
    }
    return peak;
}

} // namespace fe::audio
