#pragma once
#define NOMINMAX
#ifdef _WIN32
#include <windows.h>
#include <commdlg.h>
#else
#include "linux_compat.h"
#endif
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include "seq.h"
#include "midi_out.h"

namespace fs = std::filesystem;

struct SampleBuffer {
    std::string name;
    std::vector<float> samples;
    int tune_semitones = 0;
    int decay_pct = 100;
    int mute_group = 0;
    int start_pct = 0;
    int end_pct = 100;
    int cutoff_pct = 100;
    int reso_pct = 0;
    int volume_pct = 100;
    int pan = 0;
    bool reverse = false;
};

struct Voice {
    bool active = false;
    int pad = 0;
    int mute_group = 0;
    double pos = 0.0;
    double step = 1.0;
    float gain = 1.0f;
    float lp = 0.0f;
    float bp = 0.0f;
};

inline SampleBuffer g_pads[NUM_PADS];
inline std::mutex g_audio_mutex;
inline std::vector<Voice> g_voices(64);
inline std::atomic<bool> g_open_browser_req(false);
inline std::atomic<int> g_16_levels_mode(0);

inline void kill_voices_for_pad(int pad) {
    for (auto& v : g_voices) {
        if (v.active && v.pad == pad) v.active = false;
    }
}

inline void toggle_pad_reverse(int pad) {
    if (pad < 0 || pad >= NUM_PADS) return;
    std::lock_guard<std::mutex> lock(g_audio_mutex);
    kill_voices_for_pad(pad);
    std::reverse(g_pads[pad].samples.begin(), g_pads[pad].samples.end());
    g_pads[pad].reverse = !g_pads[pad].reverse;
}

inline void auto_chop_pad_to_bank(int src_pad, int target_bank) {
    if (src_pad < 0 || src_pad >= NUM_PADS || target_bank < 0 || target_bank >= NUM_BANKS) return;
    std::lock_guard<std::mutex> lock(g_audio_mutex);
    std::vector<float> src = g_pads[src_pad].samples;
    if (src.size() < 64) return;

    size_t s_idx = (src.size() * g_pads[src_pad].start_pct) / 100;
    size_t e_idx = (src.size() * g_pads[src_pad].end_pct) / 100;
    if (e_idx <= s_idx + 16 || e_idx > src.size()) return;

    size_t slice_len = (e_idx - s_idx) / PADS_PER_BANK;
    if (slice_len == 0) return;
    std::string base_nm = g_pads[src_pad].name.substr(0, 6);

    for (int i = 0; i < PADS_PER_BANK; ++i) {
        int dst = target_bank * PADS_PER_BANK + i;
        kill_voices_for_pad(dst);
        size_t beg = s_idx + i * slice_len;
        size_t end = (i == PADS_PER_BANK - 1) ? e_idx : (beg + slice_len);
        g_pads[dst].samples.assign(src.begin() + beg, src.begin() + end);
        g_pads[dst].name = base_nm + "_" + std::to_string(i + 1);
        g_pads[dst].tune_semitones = 0;
        g_pads[dst].decay_pct = 100;
        g_pads[dst].start_pct = 0;
        g_pads[dst].end_pct = 100;
        g_pads[dst].cutoff_pct = 100;
        g_pads[dst].reso_pct = 0;
        g_pads[dst].volume_pct = 100;
        g_pads[dst].pan = 0;
        g_pads[dst].reverse = false;
    }
}

inline void trigger_pad_custom(int pad, uint8_t velocity, int tune_override, bool use_tune_override, bool record_to_seq = true, bool select_pad = false) {
    midi_out_send_pad(pad, velocity);
    if (pad < 0 || pad >= NUM_PADS || velocity == 0) return;
    if (select_pad) g_last_pad = pad;
    if ((pad / PADS_PER_BANK) == g_current_bank.load()) g_pad_flash[pad % PADS_PER_BANK] = 10;

    float vel_gain = static_cast<float>(velocity) / 127.0f;
    vel_gain = vel_gain * vel_gain * 0.85f + 0.15f;

    {
        std::lock_guard<std::mutex> lock(g_audio_mutex);
        if (g_pads[pad].samples.size() < 2) return;
        int mg = g_pads[pad].mute_group;
        if (mg > 0) {
            for (auto& v : g_voices) if (v.active && v.mute_group == mg) v.active = false;
        }
        int semitones = use_tune_override ? tune_override : g_pads[pad].tune_semitones;
        double pitch_ratio = std::pow(2.0, static_cast<double>(semitones) / 12.0);
        double start_pos = static_cast<double>((g_pads[pad].samples.size() * g_pads[pad].start_pct) / 100);

        for (auto& v : g_voices) {
            if (!v.active) {
                v = { true, pad, mg, start_pos, pitch_ratio, vel_gain, 0.0f, 0.0f };
                break;
            }
        }
    }

    if (record_to_seq && g_playing.load() && (g_recording.load() || g_overdub.load())) {
        int q_tick = quantize_tick(g_current_tick.load());
        std::lock_guard<std::mutex> lock(g_seq_mutex);
        auto& sq = g_sequences[g_cur_seq.load()];
        for (auto& ev : sq) {
            if (ev.pad == pad && ev.tick == q_tick) { ev.velocity = std::max(ev.velocity, velocity); return; }
        }
        sq.push_back({ q_tick, pad, velocity });
    }
}

inline void trigger_pad(int pad, uint8_t velocity, bool record_to_seq = true) {
    trigger_pad_custom(pad, velocity, 0, false, record_to_seq, false);
}

inline void handle_pad_hit(int local_pad, uint8_t velocity) {
    if (local_pad < 0 || local_pad >= PADS_PER_BANK || velocity == 0) return;

    static auto last_hit = std::chrono::steady_clock::now();
    static int last_hit_pad = -1;
    auto now = std::chrono::steady_clock::now();
    if (local_pad == last_hit_pad && std::chrono::duration_cast<std::chrono::milliseconds>(now - last_hit).count() < 70) return;
    last_hit = now; last_hit_pad = local_pad;

    if (g_step_mode.load()) {
        int target_pad = g_last_pad.load(), bar_idx = g_step_bar.load();
        toggle_step_event(target_pad, bar_idx, local_pad, velocity);
        if (has_step_event(target_pad, bar_idx, local_pad)) trigger_pad_custom(target_pad, velocity, 0, false, false, false);
        return;
    }

    int mode16 = g_16_levels_mode.load();
    if (mode16 == 1) {
        g_pad_flash[local_pad] = 10;
        trigger_pad_custom(g_last_pad.load(), static_cast<uint8_t>(15 + (local_pad * 112) / 15), 0, false, true, false);
    } else if (mode16 == 2) {
        g_pad_flash[local_pad] = 10;
        trigger_pad_custom(g_last_pad.load(), velocity, -7 + local_pad, true, true, false);
    } else {
        trigger_pad_custom((g_current_bank.load() * PADS_PER_BANK) + local_pad, velocity, 0, false, true, true);
    }
}

inline bool load_wav_16bit(const fs::path& path, SampleBuffer& out, int pad_idx = -1) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::vector<uint8_t> data((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (data.size() < 44 || std::memcmp(data.data(), "RIFF", 4) != 0) return false;

    uint16_t channels = *reinterpret_cast<uint16_t*>(&data[22]);
    uint16_t bits = *reinterpret_cast<uint16_t*>(&data[34]);
    if (bits != 16 || channels == 0) return false;

    size_t pos = 12;
    while (pos + 8 <= data.size()) {
        uint32_t chunk_size = *reinterpret_cast<uint32_t*>(&data[pos + 4]);
        if (pos + 8 + static_cast<size_t>(chunk_size) > data.size()) break;
        if (std::memcmp(&data[pos], "data", 4) == 0) {
            const int16_t* pcm = reinterpret_cast<const int16_t*>(&data[pos + 8]);
            size_t total_samples = chunk_size / 2;
            std::vector<float> loaded;
            loaded.reserve(total_samples / channels);
            for (size_t i = 0; i + channels - 1 < total_samples; i += channels) {
                float sum = 0.0f;
                for (uint16_t c = 0; c < channels; ++c) sum += static_cast<float>(pcm[i + c]) / 32768.0f;
                loaded.push_back(sum / channels);
            }
            if (loaded.size() >= 2) {
                std::lock_guard<std::mutex> lock(g_audio_mutex);
                if (pad_idx >= 0) kill_voices_for_pad(pad_idx);
                out.samples = std::move(loaded);
                out.name = path.stem().string().substr(0, 10);
                out.tune_semitones = 0; out.decay_pct = 100; out.mute_group = 0;
                out.start_pct = 0; out.end_pct = 100; out.cutoff_pct = 100; out.reso_pct = 0;
                out.volume_pct = 100; out.pan = 0; out.reverse = false;
                return true;
            }
        }
        pos += 8 + chunk_size + (chunk_size & 1);
    }
    return false;
}

inline void open_wav_for_active_pad(HWND hwnd) {
    char filename[MAX_PATH] = { 0 };
    OPENFILENAMEA ofn{};
    ofn.lStructSize = sizeof(ofn); ofn.hwndOwner = hwnd;
    ofn.lpstrFilter = "WAV Audio Files (*.wav)\0*.wav\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = filename; ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameA(&ofn)) {
        int pad = g_last_pad.load();
        if (load_wav_16bit(filename, g_pads[pad], pad)) trigger_pad_custom(pad, 115, 0, false, false, true);
    }
}
 

