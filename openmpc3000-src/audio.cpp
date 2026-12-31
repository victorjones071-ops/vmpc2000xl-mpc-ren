// C:\OpenMPC3000\src\audio.cpp
#include "audio.h"
#include "midi_out.h"
#ifdef _WIN32
#include <windows.h>
#include <mmsystem.h>
#else
#include "linux_compat.h"
#endif
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <thread>

float apply_svf_lowpass(Voice& v, float in, int cutoff_pct, int reso_pct) {
    if (cutoff_pct >= 100 && reso_pct <= 0) return in;
    float norm = static_cast<float>(cutoff_pct) / 100.0f;
    float freq = 35.0f * std::pow(510.0f, norm * norm);
    float f = std::min(0.85f, 2.0f * std::sin(3.14159265f * freq / static_cast<float>(SAMPLE_RATE)));
    float q = std::max(0.12f, 1.0f - (static_cast<float>(reso_pct) / 105.0f));
    for (int os = 0; os < 2; ++os) {
        float hp = in - v.lp - q * v.bp;
        v.bp += f * hp;
        v.lp += f * v.bp;
    }
    return v.lp;
}

void init_default_mpc_kit() {
    const char* base_names[PADS_PER_BANK] = {
        "808 KICK", "MPC SNARE", "CLSD HAT", "OPEN HAT",
        "RIM SHOT", "909 CLAP",  "LOW TOM",  "MID TOM",
        "HI TOM",   "CRASH CYM", "RIDE BELL","COWBELL",
        "SHAKER",   "SUB BASS",  "PERC HIT", "STAB CHORD"
    };
    for (int i = 0; i < PADS_PER_BANK; ++i) {
        g_pad_flash[i] = 0;
        g_pad_held_vel[i] = 0;
    }

    for (int p = 0; p < NUM_PADS; ++p) {
        int local = p % PADS_PER_BANK, bank = p / PADS_PER_BANK;
        g_pads[p].name = std::string(base_names[local]);
        int len = SAMPLE_RATE / (local == 0 || local == 9 || local == 13 ? 2 : 5);
        g_pads[p].samples.resize(len);
        uint32_t seed = 12345 + p * 777;
        float pitch_mult = 1.0f + bank * 0.2f;

        for (int i = 0; i < len; ++i) {
            float t = static_cast<float>(i) / SAMPLE_RATE;
            float attack = std::min(1.0f, t / 0.002f);
            float env = attack * std::exp(-t * (local == 0 || local == 13 ? 7.5f : (local == 2 ? 34.0f : 15.0f)));
            seed = seed * 1664525u + 1013904223u;
            float noise = (static_cast<float>(seed >> 8) / 8388608.0f) - 1.0f;
            float s = 0.0f;
            if (local == 0) {
                float freq = (48.0f + 110.0f * std::exp(-t * 30.0f)) * pitch_mult;
                s = std::sin(2.0f * 3.14159f * freq * t) * env * 0.85f;
            } else if (local == 1) {
                float body = std::sin(2.0f * 3.14159f * (185.0f * pitch_mult) * t) * std::exp(-t * 24.0f);
                s = (body * 0.55f + noise * 0.45f) * env;
            } else if (local == 2 || local == 3 || local == 9 || local == 12) {
                s = noise * env * 0.50f;
            } else if (local == 5) {
                float burst = (t < 0.035f && (static_cast<int>(t * 1000) % 11 < 5)) ? 1.0f : 0.35f;
                s = noise * env * burst * 0.65f;
            } else {
                float base_f = (95.0f + local * 26.0f) * pitch_mult;
                s = std::sin(2.0f * 3.14159f * base_f * t) * env * 0.70f;
            }
            g_pads[p].samples[i] = s;
        }
    }

    fs::path sample_dir = "samples";
    if (fs::exists(sample_dir)) {
        for (int p = 0; p < NUM_PADS; ++p) {
            char fname[32]; std::snprintf(fname, sizeof(fname), "pad%02d.wav", p + 1);
            fs::path wav_path = sample_dir / fname;
            if (fs::exists(wav_path)) load_wav_16bit(wav_path, g_pads[p], p);
        }
    }
}

void audio_sequencer_thread() {
    WAVEFORMATEX wfx{ WAVE_FORMAT_PCM, 2, SAMPLE_RATE, SAMPLE_RATE * 4, 4, 16, 0 };
    HANDLE hEvent = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    HWAVEOUT hWaveOut = nullptr;
    if (waveOutOpen(&hWaveOut, WAVE_MAPPER, &wfx, reinterpret_cast<DWORD_PTR>(hEvent), 0, CALLBACK_EVENT) != MMSYSERR_NOERROR) {
        CloseHandle(hEvent); return;
    }

    constexpr int NUM_BUFS = 4, FRAMES_PER_BUF = 512;
    std::vector<int16_t> pcm_bufs[NUM_BUFS];
    WAVEHDR headers[NUM_BUFS]{};
    for (int b = 0; b < NUM_BUFS; ++b) {
        pcm_bufs[b].resize(FRAMES_PER_BUF * 2, 0);
        headers[b].lpData = reinterpret_cast<LPSTR>(pcm_bufs[b].data());
        headers[b].dwBufferLength = FRAMES_PER_BUF * 4;
        waveOutPrepareHeader(hWaveOut, &headers[b], sizeof(WAVEHDR));
        waveOutWrite(hWaveOut, &headers[b], sizeof(WAVEHDR));
    }

    double sample_tick_acc = 0.0;
    double repeat_tick_acc = 0.0;
    int metro_samples = 0;
    double metro_phase = 0.0, metro_freq = 880.0;
    int repeat_tick = 0;
    int buf_idx = 0;
    bool was_playing = false;

    while (g_running) {
        WAVEHDR& hdr = headers[buf_idx];
        while ((hdr.dwFlags & WHDR_DONE) == 0 && g_running) WaitForSingleObject(hEvent, 10);
        if (!g_running) break;

        double samples_per_tick = (static_cast<double>(SAMPLE_RATE) * 60.0) / (g_bpm.load() * PPQN);
        for (int i = 0; i < FRAMES_PER_BUF; ++i) {
            bool playing = g_playing.load();
            if (playing) {
                if (!was_playing) {
                    was_playing = true;
                    sample_tick_acc = 0.0;
                    midi_out_send_transport(true);
                    int start_tick = g_current_tick.load();
                    std::lock_guard<std::mutex> slock(g_seq_mutex);
                    for (const auto& ev : g_sequences[g_cur_seq.load()]) {
                        if (apply_live_swing(ev.tick) == start_tick) trigger_pad(ev.pad, ev.velocity, false);
                    }
                    if (g_metronome.load() && (start_tick % PPQN) == 0) {
                        metro_samples = 800;
                        metro_phase = 0.0;
                        metro_freq = ((start_tick % (PPQN * 4)) == 0) ? 1760.0 : 880.0;
                    }
                }
                sample_tick_acc += 1.0;
                while (sample_tick_acc >= samples_per_tick) {
                    sample_tick_acc -= samples_per_tick;
                    int raw_next = g_current_tick.load() + 1;
                    int tick = raw_next % TICKS_PER_LOOP;
                    g_current_tick = tick;
                    if ((tick % 4) == 0) midi_out_send_clock();
                    if (g_metronome.load() && (tick % PPQN) == 0) {
                        metro_samples = 800;
                        metro_phase = 0.0;
                        metro_freq = ((tick % (PPQN * 4)) == 0) ? 1760.0 : 880.0;
                    }

                    {
                        std::lock_guard<std::mutex> slock(g_seq_mutex);
                        if (raw_next >= TICKS_PER_LOOP && g_song_mode.load()) {
                            int cur = g_cur_seq.load();
                            for (int step = 1; step <= NUM_SEQS; ++step) {
                                int cand = (cur + step) % NUM_SEQS;
                                if (!g_sequences[cand].empty()) { g_cur_seq = cand; break; }
                            }
                        }
                        for (const auto& ev : g_sequences[g_cur_seq.load()]) {
                            if (apply_live_swing(ev.tick) == tick) trigger_pad(ev.pad, ev.velocity, false);
                        }
                    }

                    int div = TC_DIVISIONS[g_tc_index.load()];
                    if (g_note_repeat.load() && div > 0 && (tick % div) == 0) {
                        int bnk = g_current_bank.load();
                        for (int loc = 0; loc < PADS_PER_BANK; ++loc) {
                            uint8_t hvel = g_pad_held_vel[loc].load();
                            if (hvel > 0) trigger_pad(bnk * PADS_PER_BANK + loc, hvel, true);
                        }
                    }
                }
            } else {
                if (was_playing) midi_out_send_transport(false);
                was_playing = false;
                sample_tick_acc = 0.0;
                int div = TC_DIVISIONS[g_tc_index.load()];
                if (g_note_repeat.load() && div > 0) {
                    repeat_tick_acc += 1.0;
                    while (repeat_tick_acc >= samples_per_tick) {
                        repeat_tick_acc -= samples_per_tick;
                        repeat_tick = (repeat_tick + 1) % TICKS_PER_LOOP;
                        if ((repeat_tick % div) == 0) {
                            int bnk = g_current_bank.load();
                            for (int loc = 0; loc < PADS_PER_BANK; ++loc) {
                                uint8_t hvel = g_pad_held_vel[loc].load();
                                if (hvel > 0) trigger_pad(bnk * PADS_PER_BANK + loc, hvel, false);
                            }
                        }
                    }
                }
            }

            float mixL = 0.0f, mixR = 0.0f;
            {
                std::lock_guard<std::mutex> alock(g_audio_mutex);
                for (auto& v : g_voices) {
                    if (!v.active) continue;
                    const auto& pad_buf = g_pads[v.pad];
                    size_t end_lim = (pad_buf.samples.size() * pad_buf.end_pct) / 100;
                    size_t max_len = (end_lim * pad_buf.decay_pct) / 100;
                    size_t idx = static_cast<size_t>(v.pos);
                    if (idx + 1 < max_len) {
                        double frac = v.pos - static_cast<double>(idx);
                        float s = pad_buf.samples[idx] * (1.0f - static_cast<float>(frac)) +
                                  pad_buf.samples[idx + 1] * static_cast<float>(frac);
                        if (max_len > 400 && idx > max_len - 400) s *= static_cast<float>(max_len - idx) / 400.0f;
                        s = apply_svf_lowpass(v, s, pad_buf.cutoff_pct, pad_buf.reso_pct);
                        float vol = (static_cast<float>(pad_buf.volume_pct) / 100.0f) * v.gain;
                        float p_norm = static_cast<float>(pad_buf.pan + 50) / 100.0f;
                        mixL += s * vol * std::cos(p_norm * 1.5707963f);
                        mixR += s * vol * std::sin(p_norm * 1.5707963f);
                        v.pos += v.step;
                    } else {
                        v.active = false;
                    }
                }
            }

            if (metro_samples > 0) {
                float env = static_cast<float>(metro_samples) / 800.0f;
                float mc = std::sin(static_cast<float>(metro_phase)) * env * 0.35f;
                metro_phase += (2.0 * 3.14159265 * metro_freq) / SAMPLE_RATE;
                --metro_samples;
                mixL += mc;
                mixR += mc;
            }
            mixL = std::clamp(mixL, -1.0f, 1.0f);
            mixR = std::clamp(mixR, -1.0f, 1.0f);
            pcm_bufs[buf_idx][i * 2]     = static_cast<int16_t>(mixL * 28000.0f);
            pcm_bufs[buf_idx][i * 2 + 1] = static_cast<int16_t>(mixR * 28000.0f);
        }
        waveOutWrite(hWaveOut, &hdr, sizeof(WAVEHDR));
        buf_idx = (buf_idx + 1) % NUM_BUFS;
    }

    waveOutReset(hWaveOut);
    for (int b = 0; b < NUM_BUFS; ++b) waveOutUnprepareHeader(hWaveOut, &headers[b], sizeof(WAVEHDR));
    waveOutClose(hWaveOut);
    CloseHandle(hEvent);
}
 