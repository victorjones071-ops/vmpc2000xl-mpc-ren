#include "sampler.h"
#include "sample_io.h"
#include "usb_hw.h"

#ifndef _WIN32
#include <alsa/asoundlib.h>
#endif
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <thread>
#include <vector>

std::atomic<bool> g_sampler_view(false);
std::atomic<SamplerState> g_sampler_state(SamplerState::IDLE);
std::atomic<bool> g_sampler_monitor(false);
std::atomic<int> g_sampler_input_mode(0);
std::atomic<int> g_sampler_thresh_pct(5);
std::atomic<float> g_sampler_peak(0.0f);
std::atomic<float> g_sampler_rec_sec(0.0f);

static constexpr size_t MAX_REC_FRAMES = SAMPLE_RATE * 60;
static std::vector<float> g_rec_pool(MAX_REC_FRAMES, 0.0f);
static std::atomic<size_t> g_rec_frames(0);
static int g_rec_counter = 1;

void sampler_arm_or_rec() {
    SamplerState st = g_sampler_state.load();
    if (st == SamplerState::IDLE) {
        g_rec_frames = 0;
        g_sampler_rec_sec = 0.0f;
        g_sampler_state = SamplerState::ARMED;
        set_hw_status("SAMPLER: ARMED (WAITING SIGNAL)");
    } else if (st == SamplerState::ARMED) {
        g_sampler_state = SamplerState::RECORDING;
        set_hw_status("SAMPLER: RECORDING...");
    }
}

void sampler_force_rec() {
    if (g_sampler_state.load() != SamplerState::RECORDING) {
        g_rec_frames = 0;
        g_sampler_rec_sec = 0.0f;
        g_sampler_state = SamplerState::RECORDING;
        set_hw_status("SAMPLER: RECORDING...");
    }
}

void sampler_adjust_threshold(int delta) {
    int nxt = std::clamp(g_sampler_thresh_pct.load() + delta, 1, 100);
    g_sampler_thresh_pct = nxt;
}

void sampler_cycle_input() {
    int nxt = (g_sampler_input_mode.load() + 1) % 3;
    g_sampler_input_mode = nxt;
    const char* names[3] = { "L+R SUM", "LEFT CH", "RIGHT CH" };
    set_hw_status(std::string("SAMPLER IN: ") + names[nxt]);
}

void sampler_toggle_monitor() {
    bool nxt = !g_sampler_monitor.load();
    g_sampler_monitor = nxt;
    set_hw_status(nxt ? "SAMPLER MONITOR: ON" : "SAMPLER MONITOR: OFF");
}

static void save_captured_wav_16bit(const std::string& name, const std::vector<float>& mono_samples) {
    std::error_code ec;
    std::filesystem::create_directories("samples", ec);
    std::string path = "samples/" + name + ".wav";
    std::ofstream f(path, std::ios::binary);
    if (!f) return;

    uint32_t num_samples = static_cast<uint32_t>(mono_samples.size());
    uint32_t data_sz = num_samples * 2;
    uint32_t riff_sz = 36 + data_sz;
    uint32_t sr = SAMPLE_RATE;
    uint32_t byte_rate = SAMPLE_RATE * 2;
    uint32_t fmt_sz = 16;
    uint16_t fmt = 1, ch = 1, block_align = 2, bits = 16;

    f.write("RIFF", 4); f.write(reinterpret_cast<const char*>(&riff_sz), 4);
    f.write("WAVEfmt ", 8); f.write(reinterpret_cast<const char*>(&fmt_sz), 4);
    f.write(reinterpret_cast<const char*>(&fmt), 2); f.write(reinterpret_cast<const char*>(&ch), 2);
    f.write(reinterpret_cast<const char*>(&sr), 4); f.write(reinterpret_cast<const char*>(&byte_rate), 4);
    f.write(reinterpret_cast<const char*>(&block_align), 2); f.write(reinterpret_cast<const char*>(&bits), 2);
    f.write("data", 4); f.write(reinterpret_cast<const char*>(&data_sz), 4);

    std::vector<int16_t> pcm(num_samples);
    for (uint32_t i = 0; i < num_samples; ++i) {
        float clamped = std::clamp(mono_samples[i], -1.0f, 1.0f);
        pcm[i] = static_cast<int16_t>(clamped * 32767.0f);
    }
    f.write(reinterpret_cast<const char*>(pcm.data()), data_sz);
}

void sampler_stop_and_handoff() {
    SamplerState prev = g_sampler_state.exchange(SamplerState::IDLE);
    if (prev == SamplerState::ARMED) {
        set_hw_status("SAMPLER: DISARMED");
        return;
    }
    if (prev != SamplerState::RECORDING) return;

    size_t frames = g_rec_frames.load();
    if (frames < 441) {
        set_hw_status("SAMPLER: TOO SHORT");
        return;
    }

    int ap = std::clamp(g_last_pad.load(), 0, NUM_PADS - 1);
    std::vector<float> captured(g_rec_pool.begin(), g_rec_pool.begin() + frames);

    size_t fade = std::min<size_t>(220, captured.size() / 2);
    for (size_t i = 0; i < fade; ++i) {
        float g = static_cast<float>(i) / static_cast<float>(fade);
        captured[i] *= g;
        captured[captured.size() - 1 - i] *= g;
    }

    std::string smp_name = "SMP_" + std::to_string(g_rec_counter++);
    save_captured_wav_16bit(smp_name, captured);

    {
        std::lock_guard<std::mutex> lock(g_audio_mutex);
        kill_voices_for_pad(ap);
        g_pads[ap].samples = std::move(captured);
        g_pads[ap].name = smp_name;
        g_pads[ap].tune_semitones = 0;
        g_pads[ap].decay_pct = 100;
        g_pads[ap].mute_group = 0;
        g_pads[ap].start_pct = 0;
        g_pads[ap].end_pct = 100;
        g_pads[ap].cutoff_pct = 100;
        g_pads[ap].reso_pct = 0;
        g_pads[ap].volume_pct = 100;
        g_pads[ap].pan = 0;
        g_pads[ap].reverse = false;
    }

    g_sampler_view = false;
    g_trim_view = true;
    g_step_mode = false;
    trigger_pad_custom(ap, 115, 0, false, false, true);
    set_hw_status("CAPTURED -> SAMPLE EDIT (PRESS EDIT=CHOP)");
}

#ifndef _WIN32
static void alsa_capture_worker() {
    snd_pcm_t* cap = nullptr;
    unsigned int active_ch = 4;

    while (g_running) {
        if (!cap) {
            const char* cap_devs[] = { "plughw:1,0", "default" };
            for (const char* d : cap_devs) {
                int err = snd_pcm_open(&cap, d, SND_PCM_STREAM_CAPTURE, 0);
                if (err == 0) {
                    unsigned int ch_try = (std::strcmp(d, "plughw:1,0") == 0) ? 4 : 2;
                    err = snd_pcm_set_params(cap, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED,
                                             ch_try, SAMPLE_RATE, 1, 40000);
                    if (err == 0 && snd_pcm_prepare(cap) == 0) {
                        active_ch = ch_try;
                        std::fprintf(stderr, "[SAMPLER] Capture READY on %s (%uch)\n", d, active_ch);
                        break;
                    }
                    std::fprintf(stderr, "[SAMPLER] set_params failed on %s: %s\n", d, snd_strerror(err));
                    snd_pcm_close(cap);
                    cap = nullptr;
                } else {
                    std::fprintf(stderr, "[SAMPLER] open failed on %s: %s\n", d, snd_strerror(err));
                }
            }
            if (!cap) { std::this_thread::sleep_for(std::chrono::milliseconds(500)); continue; }
        }

        constexpr snd_pcm_uframes_t FRAMES = 256;
        int16_t raw[FRAMES * 4]{};
        snd_pcm_sframes_t rd = snd_pcm_readi(cap, raw, FRAMES);
        if (rd < 0) {
            if (snd_pcm_recover(cap, static_cast<int>(rd), 1) < 0) {
                snd_pcm_close(cap);
                cap = nullptr;
            }
            continue;
        }

        float block_peak = 0.0f;
        SamplerState st = g_sampler_state.load();
        int in_mode = g_sampler_input_mode.load();
        float thresh = static_cast<float>(g_sampler_thresh_pct.load()) / 100.0f;
        size_t widx = g_rec_frames.load();

        for (snd_pcm_sframes_t i = 0; i < rd; ++i) {
            float l = raw[i * active_ch + 0] / 32768.0f;
            float r = raw[i * active_ch + 1] / 32768.0f;

            float mono = (in_mode == 1) ? l : (in_mode == 2) ? r : (l + r) * 0.5f;
            float abs_m = std::abs(mono);
            if (abs_m > block_peak) block_peak = abs_m;

            if (st == SamplerState::ARMED && abs_m >= thresh) {
                st = SamplerState::RECORDING;
                g_sampler_state = SamplerState::RECORDING;
                set_hw_status("SAMPLER: RECORDING...");
            }

            if (st == SamplerState::RECORDING && widx < MAX_REC_FRAMES) {
                g_rec_pool[widx++] = mono;
            }
        }

        float prev_pk = g_sampler_peak.load();
        g_sampler_peak = std::max(block_peak, prev_pk * 0.85f);

        if (st == SamplerState::RECORDING) {
            g_rec_frames = widx;
            g_sampler_rec_sec = static_cast<float>(widx) / static_cast<float>(SAMPLE_RATE);
            if (widx >= MAX_REC_FRAMES) sampler_stop_and_handoff();
        }
    }

    if (cap) snd_pcm_close(cap);
}
#endif

void sampler_start_thread() {
#ifndef _WIN32
    std::thread(alsa_capture_worker).detach();
#endif
}
