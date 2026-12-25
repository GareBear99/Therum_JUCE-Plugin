# Therum DSP core tests — standalone build (no framework, no DAW).
#
# Usage:
#   make          build and run the tests
#   make check    verify the DSP has no framework includes, then test
#   make clean    remove the test binary
#
# The tests compile ONLY the DSP files. No JUCE, no iPlug2, no host is on
# the include path, so any framework include in the DSP fails the build.
# That is the point: a passing build proves the core is framework-free.

CXX ?= g++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -pthread

DSP_DIR = ../Source/DSP
DSP_SRCS = \
	$(DSP_DIR)/Oscillators/WavetableOscillator.cpp \
	$(DSP_DIR)/Oscillators/WavetableBank.cpp \
	$(DSP_DIR)/Oscillators/WavetableBankMips.cpp \
	$(DSP_DIR)/Utils/Fft.cpp \
	$(DSP_DIR)/Utils/WavImport.cpp \
	$(DSP_DIR)/Filters/SvfFilter.cpp \
	$(DSP_DIR)/Filters/MoogLadderFilter.cpp \
	$(DSP_DIR)/Filters/DualFilter.cpp \
	$(DSP_DIR)/Modulation/EnvelopeGenerator.cpp \
	$(DSP_DIR)/Modulation/LfoGenerator.cpp \
	$(DSP_DIR)/Oscillators/NoiseOscillator.cpp \
	$(DSP_DIR)/Oscillators/GranularOscillator.cpp \
	$(DSP_DIR)/Oscillators/SpectralOscillator.cpp \
	$(DSP_DIR)/Oscillators/SampleOscillator.cpp \
	$(DSP_DIR)/Voicing/TherumVoice.cpp \
	$(DSP_DIR)/Voicing/VoiceManager.cpp \
	$(DSP_DIR)/FX/FxRack.cpp

.PHONY: all check test clean

all: test

# The framework-freedom check: no framework symbol may appear in the DSP.
check:
	@if grep -rn "juce\|iplug\|IPlug\|JuceHeader" $(DSP_DIR) --include="*.h" --include="*.cpp"; then \
		echo "ERROR: framework include found in the DSP core (see above)"; exit 1; \
	else \
		echo "DSP core: no framework includes"; \
	fi

test_core: test_core.cpp $(DSP_SRCS)
	$(CXX) $(CXXFLAGS) -o $@ test_core.cpp $(DSP_SRCS)

test_decramping: test_decramping.cpp $(DSP_DIR)/Filters/SvfFilter.cpp
	$(CXX) $(CXXFLAGS) -o $@ test_decramping.cpp $(DSP_DIR)/Filters/SvfFilter.cpp

test_moogladder: test_moogladder.cpp $(DSP_DIR)/Filters/MoogLadderFilter.cpp
	$(CXX) $(CXXFLAGS) -o $@ test_moogladder.cpp $(DSP_DIR)/Filters/MoogLadderFilter.cpp

test_voicefilter: test_voicefilter.cpp $(DSP_SRCS)
	$(CXX) $(CXXFLAGS) -o $@ test_voicefilter.cpp $(DSP_SRCS)

test_morph: test_morph.cpp $(DSP_SRCS)
	$(CXX) $(CXXFLAGS) -o $@ test_morph.cpp $(DSP_SRCS)

test_envelope: test_envelope.cpp $(DSP_SRCS)
	$(CXX) $(CXXFLAGS) -o $@ test_envelope.cpp $(DSP_SRCS)

render_wavetable: render_wavetable.cpp $(DSP_SRCS)
	$(CXX) $(CXXFLAGS) -o $@ render_wavetable.cpp $(DSP_SRCS)

# Render a 997 Hz saw with mipmaps and the naive control, for the
# ARC Audio Bench alias test (paper section 7). The Bench is a
# separate repo; run it by hand afterwards:
#   python3 ~/workspace/ARC-AudioBench/scripts/alias_test.py \
#       --f0 997 wavetable_997hz.wav
render: render_wavetable
	./render_wavetable --f0 997 --out wavetable_997hz.wav
	./render_wavetable --f0 997 --out wavetable_997hz_naive.wav --no-mip

# The decramping test rig (paper section 4.5, Q2): reproduce the
# FreeEQ8 -3.383 dB baseline, verify the SVF bell mix against RBJ,
# and compare the Nyquist-pin (Orfanidis spec) and geometric-mean
# pin candidates on the same rig. The Bench's filter-response /
# cramping test (Bench priority 1) can adopt this rig.
decramp: test_decramping
	./test_decramping

# The Moog ladder test (paper section 4.5, Huovilainen 2004 at 2x):
# core response vs the analogue ladder prototype at fc = 100 / 1000 /
# 8000 / 16000 Hz (the low-fc rows are the "decramping at lower fc"
# measurement), DC gain 1/(1+k), rolloff, resonance peak,
# self-oscillation, stability sweep, 1x-vs-2x alias comparison,
# full-path response, and a CPU benchmark.
moog: test_moogladder
	./test_moogladder

test_combformant: test_combformant.cpp $(DSP_SRCS)
	$(CXX) $(CXXFLAGS) -o $@ test_combformant.cpp $(DSP_SRCS)

test_modern: test_modern.cpp $(DSP_SRCS)
	$(CXX) $(CXXFLAGS) -o $@ test_modern.cpp $(DSP_SRCS)

# Release gate: silence, garbage-state survival/recovery, block
# invariance, sample rates, onset latency, table import, filter
# corners, typical CPU.
test_release: test_release.cpp $(DSP_SRCS)
	$(CXX) $(CXXFLAGS) -o $@ test_release.cpp $(DSP_SRCS)

# Transport + engines gate: triple-atomic snapshot, SPSC ring and
# deca pointer swap under concurrent load; editor
# open/closed/resized/stalled/reopened bit-identical renders; FDN
# reverb decay; granular/spectral/sample engines; spectral morph
# built off the audio thread with peak compensation; extreme CPU.
test_transport: test_transport.cpp $(DSP_SRCS)
	$(CXX) $(CXXFLAGS) -o $@ test_transport.cpp $(DSP_SRCS)

# Integration gate: DSP interface consumption (banks, extension
# knobs, per-voice ENV3/4+LFO2-6, transport, extremes, CPU).
test_integration: test_integration.cpp $(DSP_SRCS)
	$(CXX) $(CXXFLAGS) -o $@ test_integration.cpp $(DSP_SRCS)

integration: test_integration
	./test_integration

transport: test_transport
	./test_transport
	./test_integration

release: test_release
	./test_release

modern: test_modern
	./test_modern

render_modern_demo: render_modern_demo.cpp $(DSP_SRCS)
	$(CXX) $(CXXFLAGS) -o $@ render_modern_demo.cpp $(DSP_SRCS)

demo: render_modern_demo
	./render_modern_demo therum_modern_demo.wav

test: check test_core test_voicefilter test_morph test_envelope test_combformant test_modern test_release test_transport test_integration
	./test_core
	./test_voicefilter
	./test_morph
	./test_envelope
	./test_combformant
	./test_release
	./test_modern
	./test_transport
	./test_integration

# The voice filter test (paper section 4.5, ladder wired into the
# voice at 1x): ladder equivalence, SVF unchanged, the 1x cutoff
# clamp, click-free type switching, denormals, the 1x stability
# sweep, the voice render, the NMR renders for the Bench, and the
# UI selector path (FilterTypeChoice mapping + the processor's
# per-block drive of the crossfade).
voicefilter: test_voicefilter
	./test_voicefilter

# The morph test (paper section 4.1, morph wired into the voice):
# frame-position wiring, Spectral/None == Crossfade, ZeroAll
# differs, ZeroFundamental rotates, click-free mid-note switching,
# single-frame and no-spectra banks, the MorphChoice mapping, the
# UI selector path, the lazy rebuild rate, and position smoothing.
morph: test_morph
	./test_morph

# The envelope test (the ADSR wired into the voice): attack reaches
# the envelope, sustain sets the settled level, the release tail,
# click-free mid-note sustain changes (the sustain stage glides
# over ~10 ms), and the 10/120/0.75/220 ms default.
envelope: test_envelope
	./test_envelope
	./test_combformant

clean:
	rm -f test_modern test_release test_combformant test_core render_wavetable test_decramping test_voicefilter test_morph test_envelope test_transport test_integration
