#pragma once
namespace TherumParams
{
    static constexpr auto masterGain = "masterGain";
    static constexpr auto qualityMode = "qualityMode";

    static constexpr auto oscA_wtPos = "oscA_wtPos";
    static constexpr auto oscA_level = "oscA_level";
    static constexpr auto oscA_detune = "oscA_detune";
    static constexpr auto oscA_morphMode = "oscA_morphMode";
    static constexpr auto oscA_morphPhase = "oscA_morphPhase";

    static constexpr auto oscB_wtPos = "oscB_wtPos";
    static constexpr auto oscB_level = "oscB_level";
    static constexpr auto oscB_detune = "oscB_detune";
    static constexpr auto oscB_morphMode = "oscB_morphMode";
    static constexpr auto oscB_morphPhase = "oscB_morphPhase";

    static constexpr auto sub_level = "sub_level";
    static constexpr auto noise_level = "noise_level";

    static constexpr auto filter1_cutoff = "filter1_cutoff";
    static constexpr auto filter1_reso = "filter1_reso";
    static constexpr auto filter1_drive = "filter1_drive";
    static constexpr auto filter1_type = "filter1_type";

    static constexpr auto env1_attack = "env1_attack";
    static constexpr auto env1_decay = "env1_decay";
    static constexpr auto env1_sustain = "env1_sustain";
    static constexpr auto env1_release = "env1_release";

    static constexpr auto macro1 = "macro1";
    static constexpr auto macro2 = "macro2";

    static constexpr auto fx_reverbMix = "fx_reverbMix";
    static constexpr auto fx_delayMix = "fx_delayMix";
    static constexpr auto fx_distMix = "fx_distMix";

    // Modern engine (2026-12-22), append-only: existing IDs and
    // ranges never change, so saved projects keep loading.
    static constexpr auto oscA_octave = "oscA_octave";
    static constexpr auto oscB_octave = "oscB_octave";
    static constexpr auto oscA_pan = "oscA_pan";
    static constexpr auto oscB_pan = "oscB_pan";
    static constexpr auto oscA_unison = "oscA_unison";
    static constexpr auto oscB_unison = "oscB_unison";
    static constexpr auto oscA_uniSpread = "oscA_uniSpread";
    static constexpr auto oscB_uniSpread = "oscB_uniSpread";
    static constexpr auto oscA_warpMode = "oscA_warpMode";
    static constexpr auto oscB_warpMode = "oscB_warpMode";
    static constexpr auto oscA_warpAmt = "oscA_warpAmt";
    static constexpr auto oscB_warpAmt = "oscB_warpAmt";
    static constexpr auto fmBA = "fmBA";
    static constexpr auto ringBA = "ringBA";
    static constexpr auto filter1_keytrack = "filter1_keytrack";
    static constexpr auto env2_attack = "env2_attack";
    static constexpr auto env2_decay = "env2_decay";
    static constexpr auto env2_sustain = "env2_sustain";
    static constexpr auto env2_release = "env2_release";
    static constexpr auto env2_toCutoff = "env2_toCutoff";
    static constexpr auto env2_toWtA = "env2_toWtA";
    static constexpr auto lfo_rate = "lfo_rate";
    static constexpr auto lfo_shape = "lfo_shape";
    static constexpr auto lfo_toCutoff = "lfo_toCutoff";
    static constexpr auto lfo_toWtA = "lfo_toWtA";
    static constexpr auto lfo_toWtB = "lfo_toWtB";
    static constexpr auto lfo_toPitch = "lfo_toPitch";
    static constexpr auto vel_toCutoff = "vel_toCutoff";
    static constexpr auto voice_mode = "voice_mode";
    static constexpr auto glide_ms = "glide_ms";
    static constexpr auto fx_distDrive = "fx_distDrive";
    static constexpr auto fx_chorusMix = "fx_chorusMix";
    static constexpr auto fx_chorusRate = "fx_chorusRate";
    static constexpr auto fx_delayTime = "fx_delayTime";
    static constexpr auto fx_delayFeedback = "fx_delayFeedback";
    static constexpr auto fx_reverbSize = "fx_reverbSize";

    // Completion pass (2026-12-25, slice B), append-only: every ID
    // above keeps its meaning so saved projects and the 36 factory
    // presets (which carry exactly the original 63) keep loading.
    // Everything below is driven by the processor performance
    // engine (Preset/TherumPerformanceEngine.h) except the fields
    // declared for the DSP slice in Preset/TherumDspInterface.h.

    // Oscillator / sub / noise completion
    static constexpr auto oscA_table = "oscA_table";
    static constexpr auto oscB_table = "oscB_table";
    static constexpr auto oscA_semi = "oscA_semi";
    static constexpr auto oscB_semi = "oscB_semi";
    static constexpr auto oscA_fine = "oscA_fine";
    static constexpr auto oscB_fine = "oscB_fine";
    static constexpr auto oscA_phase = "oscA_phase";
    static constexpr auto oscA_rand = "oscA_rand";
    static constexpr auto oscB_phase = "oscB_phase";
    static constexpr auto oscB_rand = "oscB_rand";
    static constexpr auto oscA_on = "oscA_on";
    static constexpr auto oscB_on = "oscB_on";
    static constexpr auto sub_octave = "sub_octave";
    static constexpr auto sub_pan = "sub_pan";
    static constexpr auto sub_on = "sub_on";
    static constexpr auto noise_type = "noise_type";
    static constexpr auto noise_pitch = "noise_pitch";
    static constexpr auto noise_phase = "noise_phase";
    static constexpr auto noise_rand = "noise_rand";
    static constexpr auto noise_pan = "noise_pan";
    static constexpr auto noise_on = "noise_on";

    // Filter completion (FAT + PAN + MIX + power + routing)
    static constexpr auto filter1_fat = "filter1_fat";
    static constexpr auto filter1_pan = "filter1_pan";
    static constexpr auto filter1_mix = "filter1_mix";
    static constexpr auto filter1_on = "filter1_on";
    static constexpr auto filter1_routeA = "filter1_routeA";
    static constexpr auto filter1_routeB = "filter1_routeB";
    static constexpr auto filter1_routeN = "filter1_routeN";
    static constexpr auto filter1_routeS = "filter1_routeS";

    // Macros 3-8 (GRAVITY / GENOME / DRIVE / WIDTH / SHIMMER / MUTATE)
    static constexpr auto macro3 = "macro3";
    static constexpr auto macro4 = "macro4";
    static constexpr auto macro5 = "macro5";
    static constexpr auto macro6 = "macro6";
    static constexpr auto macro7 = "macro7";
    static constexpr auto macro8 = "macro8";

    // ENV 1/2 hold + ENV 3/4 (AHDSR)
    static constexpr auto env1_hold = "env1_hold";
    static constexpr auto env2_hold = "env2_hold";
    static constexpr auto env3_attack = "env3_attack";
    static constexpr auto env3_hold = "env3_hold";
    static constexpr auto env3_decay = "env3_decay";
    static constexpr auto env3_sustain = "env3_sustain";
    static constexpr auto env3_release = "env3_release";
    static constexpr auto env4_attack = "env4_attack";
    static constexpr auto env4_hold = "env4_hold";
    static constexpr auto env4_decay = "env4_decay";
    static constexpr auto env4_sustain = "env4_sustain";
    static constexpr auto env4_release = "env4_release";

    // LFO 1 completion + LFO 2-6 (rate / shape / sync / phase /
    // delay / rise / smooth each; LFO 1 rate+shape are the
    // historical lfo_rate / lfo_shape above)
    static constexpr auto lfo1_sync = "lfo1_sync";
    static constexpr auto lfo1_phase = "lfo1_phase";
    static constexpr auto lfo1_delay = "lfo1_delay";
    static constexpr auto lfo1_rise = "lfo1_rise";
    static constexpr auto lfo1_smooth = "lfo1_smooth";
    static constexpr auto lfo2_rate = "lfo2_rate";
    static constexpr auto lfo2_shape = "lfo2_shape";
    static constexpr auto lfo2_sync = "lfo2_sync";
    static constexpr auto lfo2_phase = "lfo2_phase";
    static constexpr auto lfo2_delay = "lfo2_delay";
    static constexpr auto lfo2_rise = "lfo2_rise";
    static constexpr auto lfo2_smooth = "lfo2_smooth";
    static constexpr auto lfo3_rate = "lfo3_rate";
    static constexpr auto lfo3_shape = "lfo3_shape";
    static constexpr auto lfo3_sync = "lfo3_sync";
    static constexpr auto lfo3_phase = "lfo3_phase";
    static constexpr auto lfo3_delay = "lfo3_delay";
    static constexpr auto lfo3_rise = "lfo3_rise";
    static constexpr auto lfo3_smooth = "lfo3_smooth";
    static constexpr auto lfo4_rate = "lfo4_rate";
    static constexpr auto lfo4_shape = "lfo4_shape";
    static constexpr auto lfo4_sync = "lfo4_sync";
    static constexpr auto lfo4_phase = "lfo4_phase";
    static constexpr auto lfo4_delay = "lfo4_delay";
    static constexpr auto lfo4_rise = "lfo4_rise";
    static constexpr auto lfo4_smooth = "lfo4_smooth";
    static constexpr auto lfo5_rate = "lfo5_rate";
    static constexpr auto lfo5_shape = "lfo5_shape";
    static constexpr auto lfo5_sync = "lfo5_sync";
    static constexpr auto lfo5_phase = "lfo5_phase";
    static constexpr auto lfo5_delay = "lfo5_delay";
    static constexpr auto lfo5_rise = "lfo5_rise";
    static constexpr auto lfo5_smooth = "lfo5_smooth";
    static constexpr auto lfo6_rate = "lfo6_rate";
    static constexpr auto lfo6_shape = "lfo6_shape";
    static constexpr auto lfo6_sync = "lfo6_sync";
    static constexpr auto lfo6_phase = "lfo6_phase";
    static constexpr auto lfo6_delay = "lfo6_delay";
    static constexpr auto lfo6_rise = "lfo6_rise";
    static constexpr auto lfo6_smooth = "lfo6_smooth";

    // Modulation matrix: 16 slots x source / dest / depth.
    // IDs are generated as "matrix<N>_source" etc. in the layout;
    // these helpers keep editor/processor/tests in agreement.
    static constexpr auto matrixSourceId(int slot) // 1..16
    {
        constexpr const char* ids[16] = {
            "matrix1_source", "matrix2_source", "matrix3_source", "matrix4_source",
            "matrix5_source", "matrix6_source", "matrix7_source", "matrix8_source",
            "matrix9_source", "matrix10_source", "matrix11_source", "matrix12_source",
            "matrix13_source", "matrix14_source", "matrix15_source", "matrix16_source" };
        return ids[slot - 1];
    }
    static constexpr auto matrixDestId(int slot)
    {
        constexpr const char* ids[16] = {
            "matrix1_dest", "matrix2_dest", "matrix3_dest", "matrix4_dest",
            "matrix5_dest", "matrix6_dest", "matrix7_dest", "matrix8_dest",
            "matrix9_dest", "matrix10_dest", "matrix11_dest", "matrix12_dest",
            "matrix13_dest", "matrix14_dest", "matrix15_dest", "matrix16_dest" };
        return ids[slot - 1];
    }
    static constexpr auto matrixDepthId(int slot)
    {
        constexpr const char* ids[16] = {
            "matrix1_depth", "matrix2_depth", "matrix3_depth", "matrix4_depth",
            "matrix5_depth", "matrix6_depth", "matrix7_depth", "matrix8_depth",
            "matrix9_depth", "matrix10_depth", "matrix11_depth", "matrix12_depth",
            "matrix13_depth", "matrix14_depth", "matrix15_depth", "matrix16_depth" };
        return ids[slot - 1];
    }

    // Arpeggiator / clip / transpose / key / scale / swing
    static constexpr auto arp_on = "arp_on";
    static constexpr auto arp_mode = "arp_mode";
    static constexpr auto arp_rate = "arp_rate";
    static constexpr auto arp_gate = "arp_gate";
    static constexpr auto arp_octaves = "arp_octaves";
    static constexpr auto clip_on = "clip_on";
    static constexpr auto clip_step1 = "clip_step1";
    static constexpr auto clip_step2 = "clip_step2";
    static constexpr auto clip_step3 = "clip_step3";
    static constexpr auto clip_step4 = "clip_step4";
    static constexpr auto clip_step5 = "clip_step5";
    static constexpr auto clip_step6 = "clip_step6";
    static constexpr auto clip_step7 = "clip_step7";
    static constexpr auto clip_step8 = "clip_step8";
    static constexpr auto transpose = "transpose";
    static constexpr auto key_root = "key_root";
    static constexpr auto scale_mode = "scale_mode";
    static constexpr auto swing = "swing";
    static constexpr auto tempo_bpm = "tempo_bpm";

    // Performance / voicing completion
    static constexpr auto glide_curve = "glide_curve";
    static constexpr auto poly_count = "poly_count";
    static constexpr auto bend_range = "bend_range";
    static constexpr auto note_toReso = "note_toReso";

    // FX completion: per-module bypass + EQ / compressor / utility
    // (processor post stage, zero latency) + tone/depth/decay.
    static constexpr auto fx_distOn = "fx_distOn";
    static constexpr auto fx_chorusOn = "fx_chorusOn";
    static constexpr auto fx_delayOn = "fx_delayOn";
    static constexpr auto fx_reverbOn = "fx_reverbOn";
    static constexpr auto fx_distTone = "fx_distTone";
    static constexpr auto fx_chorusDepth = "fx_chorusDepth";
    static constexpr auto fx_delayTone = "fx_delayTone";
    static constexpr auto fx_reverbDecay = "fx_reverbDecay";
    static constexpr auto fx_eqLow = "fx_eqLow";
    static constexpr auto fx_eqMid = "fx_eqMid";
    static constexpr auto fx_eqHigh = "fx_eqHigh";
    static constexpr auto fx_eqOn = "fx_eqOn";
    static constexpr auto fx_compAmount = "fx_compAmount";
    static constexpr auto fx_compOn = "fx_compOn";
    static constexpr auto fx_utilGain = "fx_utilGain";
    static constexpr auto fx_utilPan = "fx_utilPan";
    static constexpr auto fx_utilMono = "fx_utilMono";
    static constexpr auto fx_utilOn = "fx_utilOn";

    // Living Reactor add-on (isolated offset layer; off = untouched)
    static constexpr auto reactor_on = "reactor_on";
    static constexpr auto reactor_amount = "reactor_amount";
    static constexpr auto reactor_orbit = "reactor_orbit";
    static constexpr auto reactor_warp = "reactor_warp";
    static constexpr auto reactor_wtA = "reactor_wtA";
    static constexpr auto reactor_wtB = "reactor_wtB";
    static constexpr auto reactor_parentA = "reactor_parentA";
    static constexpr auto reactor_parentB = "reactor_parentB";
    static constexpr auto reactor_mutate = "reactor_mutate";

    // Oscillator engines (integration pass 2026-12-25, append-only):
    // 0 Wavetable, 1 Granular, 2 Spectral, 3 Sample per oscillator.
    static constexpr auto oscA_engine = "oscA_engine";
    static constexpr auto oscB_engine = "oscB_engine";
    static constexpr auto grain_size = "grain_size";
    static constexpr auto grain_density = "grain_density";
    static constexpr auto grain_spray = "grain_spray";
    static constexpr auto spectral_brightness = "spectral_brightness";
    static constexpr auto spectral_tilt = "spectral_tilt";
}
