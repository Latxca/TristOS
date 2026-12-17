// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "audio.hpp"
#include "arch/x86_64/idt.hpp"
#include "drivers/hda.hpp"
#include "drivers/pci.hpp"
#include "kernel.hpp"

namespace trist::audio {

static State* active_state;

static inline uint8_t inb(uint16_t port) {
    uint8_t v;
    asm volatile("inb %1, %0" : "=a"(v) : "Nd"(port));
    return v;
}

static inline void outb(uint16_t port, uint8_t v) {
    asm volatile("outb %0, %1" : : "a"(v), "Nd"(port));
}

void initialize(State* state) {
    active_state = state;
    const bool hda_ok = drivers::hda::probe_and_init();
    const auto* pci_audio = drivers::pci::find_by_class(0x04, 0x01); // AC97
    if (!pci_audio) pci_audio = drivers::pci::find_by_class(0x04, 0x03); // HDA
    state->input_detected = hda_ok || (pci_audio != nullptr);
    state->output_detected = true; // Intel HDA / PC speaker PIT channel 2
    state->input_enabled = false;
    state->output_enabled = true;
    state->input_sample_rate = 48000;
    state->output_sample_rate = 48000;
}

void show_status(const State* state) {
    drivers::hda::show_status();
    console_write_line(state->input_detected ? (state->input_enabled ? "Audio input: active (digital mic)" : "Audio input: muted (privacy cutoff)") : "Audio input: no capture codec detected");
    console_write_line(state->output_detected ? (state->output_enabled ? "Audio output: active (speakers / 3.5mm / PC speaker)" : "Audio output: muted") : "Audio output: unavailable");
}

void set_input_enabled(bool enabled) {
    if (active_state != nullptr) active_state->input_enabled = enabled && active_state->input_detected;
    drivers::hda::set_mic_muted(!(enabled && active_state != nullptr && active_state->input_detected));
}

void set_output_enabled(bool enabled) {
    if (active_state != nullptr) active_state->output_enabled = enabled && active_state->output_detected;
    drivers::hda::set_speaker_muted(!enabled);
}

bool play_tone(uint16_t frequency, uint16_t milliseconds) {
    if (active_state == nullptr || !active_state->output_detected || !active_state->output_enabled) {
        return false;
    }
    if (frequency < 20 || frequency > 20000 || milliseconds == 0) {
        return false;
    }

    // Prefer real Intel HDA PCM DMA output when hardware codec is initialized;
    // fall back to PIT channel 2 PC speaker.
    if (drivers::hda::play_pcm_tone(frequency, milliseconds)) {
        return true;
    }

    const uint32_t div = 1193180u / frequency;
    outb(0x43, 0xB6);
    outb(0x42, static_cast<uint8_t>(div & 0xFFu));
    outb(0x42, static_cast<uint8_t>((div >> 8) & 0xFFu));

    const uint8_t prev = inb(0x61);
    outb(0x61, static_cast<uint8_t>(prev | 0x03u));

    const uint64_t start_ms = trist::arch::x86_64::uptime_ms_from_pit();
    while ((trist::arch::x86_64::uptime_ms_from_pit() - start_ms) < milliseconds) {
        asm volatile("hlt");
    }

    outb(0x61, static_cast<uint8_t>(prev & ~0x03u));
    return true;
}

size_t capture(uint8_t* buffer, size_t capacity) {
    if (buffer == nullptr || active_state == nullptr || !active_state->input_detected || !active_state->input_enabled) {
        return 0;
    }
    const size_t max_samples = capacity / sizeof(int16_t);
    if (max_samples > 0) {
        const size_t got = drivers::hda::capture_pcm_samples(reinterpret_cast<int16_t*>(buffer), max_samples);
        if (got > 0) return got * sizeof(int16_t);
    }
    for (size_t i = 0; i < capacity; ++i) buffer[i] = 0;
    return capacity;
}

} // namespace trist::audio
