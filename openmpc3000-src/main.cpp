#include "sampler.h"
// C:\OpenMPC3000\src\main.cpp
#define NOMINMAX
#include "usb_hw.h"
#include "audio.h"
#include <thread>
#include <cstdio>
bool g_bridge_mode = false;

namespace {
    const char* M16[3] = { "OFF", "VELOCITY", "TUNE" };
    const char* BNK[4] = { "A", "B", "C", "D" };

    int key_to_pad(WPARAM vk) {
        switch (vk) {
            case '7': return 0;  case '8': return 1;  case '9': return 2;  case '0': return 3;
            case 'A': return 4;  case 'S': return 5;  case 'D': return 6;  case 'F': return 7;
            case 'Q': return 8;  case 'W': return 9;  case 'E': return 10; case 'R': return 11;
            case '1': return 12; case '2': return 13; case '3': return 14; case '4': return 15;
            default:  return -1;
        }
    }

    void export_wav() {
        std::vector<std::vector<SeqEvent>> active_seqs;
        {
            std::lock_guard lk(g_seq_mutex);
            if (g_song_mode.load()) {
                for (int s = 0; s < NUM_SEQS; ++s) if (!g_sequences[s].empty()) active_seqs.push_back(g_sequences[s]);
            }
            if (active_seqs.empty()) active_seqs.push_back(g_sequences[g_cur_seq.load()]);
        }

        double sp_tick = (static_cast<double>(SAMPLE_RATE) * 60.0) / (g_bpm.load() * PPQN);
        size_t frames_per_seq = static_cast<size_t>(sp_tick * TICKS_PER_LOOP);
        size_t total_frames = frames_per_seq * active_seqs.size();
        std::vector<int16_t> pcm(total_frames * 2, 0);
        std::vector<Voice> rv(64);

        auto trig = [&](int pad, uint8_t vel) {
            if (pad < 0 || pad >= NUM_PADS || vel == 0) return;
            float g = static_cast<float>(vel) / 127.0f; g = g * g * 0.85f + 0.15f;
            int mg = g_pads[pad].mute_group;
            if (mg > 0) for (auto& v : rv) if (v.active && v.mute_group == mg) v.active = false;
            double ratio = std::pow(2.0, static_cast<double>(g_pads[pad].tune_semitones) / 12.0);
            double spos = static_cast<double>((g_pads[pad].samples.size() * g_pads[pad].start_pct) / 100);
            for (auto& v : rv) if (!v.active) { v = { true, pad, mg, spos, ratio, g, 0.0f, 0.0f }; break; }
        };

        size_t out_idx = 0;
        for (const auto& seq_copy : active_seqs) {
            double acc = 0.0;
            int tick = 0;
            for (const auto& ev : seq_copy) if (ev.tick == 0) trig(ev.pad, ev.velocity);
            for (size_t i = 0; i < frames_per_seq && out_idx < total_frames; ++i, ++out_idx) {
                acc += 1.0;
                while (acc >= sp_tick) {
                    acc -= sp_tick;
                    if (++tick < TICKS_PER_LOOP)
                        for (const auto& ev : seq_copy) if (ev.tick == tick) trig(ev.pad, ev.velocity);
                }
                float mixL = 0.0f, mixR = 0.0f;
                for (auto& v : rv) {
                    if (!v.active) continue;
                    const auto& pb = g_pads[v.pad];
                    size_t elim = (pb.samples.size() * pb.end_pct) / 100;
                    size_t mlen = (elim * pb.decay_pct) / 100, idx = static_cast<size_t>(v.pos);
                    if (idx + 1 < mlen) {
                        float fr = static_cast<float>(v.pos - idx);
                        float s = pb.samples[idx] * (1.0f - fr) + pb.samples[idx + 1] * fr;
                        if (mlen > 400 && idx > mlen - 400) s *= static_cast<float>(mlen - idx) / 400.0f;
                        s = apply_svf_lowpass(v, s, pb.cutoff_pct, pb.reso_pct);
                        float vol = (static_cast<float>(pb.volume_pct) / 100.0f) * v.gain;
                        float pn = static_cast<float>(pb.pan + 50) / 100.0f;
                        mixL += s * vol * std::cos(pn * 1.5707963f);
                        mixR += s * vol * std::sin(pn * 1.5707963f);
                        v.pos += v.step;
                    } else v.active = false;
                }
                mixL = std::clamp(mixL, -1.0f, 1.0f); mixR = std::clamp(mixR, -1.0f, 1.0f);
                pcm[out_idx * 2]     = static_cast<int16_t>(mixL * 28000.0f);
                pcm[out_idx * 2 + 1] = static_cast<int16_t>(mixR * 28000.0f);
            }
        }

        std::ofstream f("render.wav", std::ios::binary);
        if (!f) return;
        uint32_t data_sz = static_cast<uint32_t>(pcm.size() * 2), riff_sz = 36 + data_sz, sr = SAMPLE_RATE, br = SAMPLE_RATE * 4, fmt_sz = 16;
        uint16_t fmt = 1, ch = 2, ba = 4, bits = 16;
        f.write("RIFF", 4); f.write((char*)&riff_sz, 4); f.write("WAVEfmt ", 8); f.write((char*)&fmt_sz, 4);
        f.write((char*)&fmt, 2); f.write((char*)&ch, 2); f.write((char*)&sr, 4); f.write((char*)&br, 4);
        f.write((char*)&ba, 2); f.write((char*)&bits, 2); f.write("data", 4); f.write((char*)&data_sz, 4);
        f.write((char*)pcm.data(), data_sz);
        std::lock_guard hlk(g_hw_mutex);
        g_hw_status = "EXPORTED -> render.wav (" + std::to_string(active_seqs.size()) + " seqs)";
    }

    void kit_io(bool save) {
        std::fstream f("kit.mpc3", std::ios::binary | (save ? std::ios::out | std::ios::trunc : std::ios::in));
        if (!f) return;
        std::lock_guard alk(g_audio_mutex);
        for (int p = 0; p < NUM_PADS; ++p) {
            if (!save) kill_voices_for_pad(p);
            size_t nlen = g_pads[p].name.size();
            if (save) { f.write((char*)&nlen, sizeof(nlen)); if (nlen) f.write(g_pads[p].name.data(), nlen); }
            else { f.read((char*)&nlen, sizeof(nlen)); g_pads[p].name.resize(nlen); if (nlen) f.read(g_pads[p].name.data(), nlen); }

            size_t slen = g_pads[p].samples.size();
            if (save) { f.write((char*)&slen, sizeof(slen)); if (slen) f.write((char*)g_pads[p].samples.data(), slen * sizeof(float)); }
            else { f.read((char*)&slen, sizeof(slen)); g_pads[p].samples.resize(slen); if (slen) f.read((char*)g_pads[p].samples.data(), slen * sizeof(float)); }

            if (save) {
                f.write((char*)&g_pads[p].tune_semitones, 4); f.write((char*)&g_pads[p].decay_pct, 4);
                f.write((char*)&g_pads[p].mute_group, 4); f.write((char*)&g_pads[p].start_pct, 4);
                f.write((char*)&g_pads[p].end_pct, 4); f.write((char*)&g_pads[p].cutoff_pct, 4);
                f.write((char*)&g_pads[p].reso_pct, 4); f.write((char*)&g_pads[p].volume_pct, 4); f.write((char*)&g_pads[p].pan, 4);
            } else {
                f.read((char*)&g_pads[p].tune_semitones, 4); f.read((char*)&g_pads[p].decay_pct, 4);
                f.read((char*)&g_pads[p].mute_group, 4); f.read((char*)&g_pads[p].start_pct, 4);
                f.read((char*)&g_pads[p].end_pct, 4); f.read((char*)&g_pads[p].cutoff_pct, 4);
                f.read((char*)&g_pads[p].reso_pct, 4); f.read((char*)&g_pads[p].volume_pct, 4); f.read((char*)&g_pads[p].pan, 4);
            }
        }
        std::lock_guard hlk(g_hw_mutex);
        g_hw_status = save ? "SAVED 64-PAD KIT -> kit.mpc3" : "LOADED 64-PAD KIT <- kit.mpc3";
    }

    void beat_io(bool save) {
        std::fstream f("beat.mpc3", std::ios::binary | (save ? std::ios::out | std::ios::trunc : std::ios::in));
        if (!f) return;
        int bpm = g_bpm.load(), sw = g_swing.load(), tc = g_tc_index.load();
        if (save) { f.write((char*)&bpm, 4); f.write((char*)&sw, 4); f.write((char*)&tc, 4); }
        else { f.read((char*)&bpm, 4); f.read((char*)&sw, 4); f.read((char*)&tc, 4); g_bpm = bpm; g_swing = sw; g_tc_index = tc; }
        for (int p = 0; p < NUM_PADS; ++p) {
            if (save) {
                f.write((char*)&g_pads[p].tune_semitones, 4); f.write((char*)&g_pads[p].decay_pct, 4);
                f.write((char*)&g_pads[p].mute_group, 4); f.write((char*)&g_pads[p].start_pct, 4);
                f.write((char*)&g_pads[p].end_pct, 4); f.write((char*)&g_pads[p].cutoff_pct, 4);
                f.write((char*)&g_pads[p].reso_pct, 4); f.write((char*)&g_pads[p].volume_pct, 4); f.write((char*)&g_pads[p].pan, 4);
            } else {
                f.read((char*)&g_pads[p].tune_semitones, 4); f.read((char*)&g_pads[p].decay_pct, 4);
                f.read((char*)&g_pads[p].mute_group, 4); f.read((char*)&g_pads[p].start_pct, 4);
                f.read((char*)&g_pads[p].end_pct, 4); f.read((char*)&g_pads[p].cutoff_pct, 4);
                f.read((char*)&g_pads[p].reso_pct, 4); f.read((char*)&g_pads[p].volume_pct, 4); f.read((char*)&g_pads[p].pan, 4);
            }
        }
        std::lock_guard lk(g_seq_mutex);
        size_t total_ev = 0;
        for (int s = 0; s < NUM_SEQS; ++s) {
            size_t n = g_sequences[s].size();
            if (save) { f.write((char*)&n, sizeof(n)); if (n) f.write((char*)g_sequences[s].data(), n * sizeof(SeqEvent)); }
            else { f.read((char*)&n, sizeof(n)); g_sequences[s].resize(n); if (n) f.read((char*)g_sequences[s].data(), n * sizeof(SeqEvent)); }
            total_ev += n;
        }
        std::lock_guard hlk(g_hw_mutex);
        g_hw_status = (save ? "SAVED 8 SEQS -> beat.mpc3 (" : "LOADED 8 SEQS <- beat.mpc3 (") + std::to_string(total_ev) + " ev)";
    }

#ifdef _WIN32
    void box(HDC hdc, int x1, int y1, int x2, int y2, COLORREF c) {
        RECT r{ x1, y1, x2, y2 }; HBRUSH b = CreateSolidBrush(c); FillRect(hdc, &r, b); DeleteObject(b);
    }

    void lcd_field(HDC hdc, int x, int y, const char* txt, bool sel) {
        if (sel) { box(hdc, x - 3, y - 2, x + (int)std::strlen(txt) * 7 + 3, y + 16, RGB(120, 255, 175)); SetTextColor(hdc, RGB(18, 44, 32)); }
        else SetTextColor(hdc, RGB(120, 255, 175));
        TextOutA(hdc, x, y, txt, (int)std::strlen(txt));
    }

    void draw_waveform(HDC hdc, int ap) {
        int wx = 20, wy = 186, ww = 576, wh = 324;
        box(hdc, wx, wy, wx + ww, wy + wh, RGB(18, 44, 32));
        std::vector<float> smp;
        int sp = 0, ep = 100;
        { std::lock_guard lk(g_audio_mutex); smp = g_pads[ap].samples; sp = g_pads[ap].start_pct; ep = g_pads[ap].end_pct; }
        int sx = wx + (ww * sp) / 100, ex = wx + (ww * ep) / 100;
        box(hdc, sx, wy, ex, wy + wh, RGB(28, 72, 52));

        int mid_y = wy + wh / 2;
        box(hdc, wx, mid_y, wx + ww, mid_y + 1, RGB(50, 110, 80));

        if (!smp.empty()) {
            size_t step = std::max<size_t>(1, smp.size() / ww);
            size_t stride = std::max<size_t>(1, step / 32);
            for (int x = 0; x < ww; ++x) {
                size_t idx = std::min(smp.size() - 1, static_cast<size_t>(x) * step);
                float peak = 0.0f;
                for (size_t k = 0; k < step && idx + k < smp.size(); k += stride)
                    peak = std::max(peak, std::fabs(smp[idx + k]));
                int h = std::max(1, static_cast<int>(peak * (wh * 0.45f)));
                bool inside = (wx + x >= sx && wx + x <= ex);
                box(hdc, wx + x, mid_y - h, wx + x + 1, mid_y + h, inside ? RGB(120, 255, 175) : RGB(55, 115, 85));
            }
        }
        for (int i = 1; i < 16; ++i) {
            int gx = sx + ((ex - sx) * i) / 16;
            box(hdc, gx, wy + 34, gx + 1, wy + wh - 10, RGB(50, 130, 95));
        }
        box(hdc, sx, wy, sx + 3, wy + wh, RGB(80, 220, 255));
        box(hdc, ex - 3, wy, ex, wy + wh, RGB(255, 180, 40));

        SetTextColor(hdc, RGB(80, 220, 255));
        char stxt[48]; std::snprintf(stxt, 48, "START: %d%% (L-Click)", sp);
        TextOutA(hdc, wx + 10, wy + 10, stxt, (int)std::strlen(stxt));
        SetTextColor(hdc, RGB(120, 255, 175));
        TextOutA(hdc, wx + 225, wy + 10, "[U / Edit] CHOP 16", 18);
        SetTextColor(hdc, RGB(255, 180, 40));
        char etxt[48]; std::snprintf(etxt, 48, "END: %d%% (R-Click)", ep);
        TextOutA(hdc, wx + ww - 165, wy + 10, etxt, (int)std::strlen(etxt));
    }

    void draw_ui(HWND hwnd, HDC hdc) {
        RECT rc{}; GetClientRect(hwnd, &rc);
        box(hdc, 0, 0, rc.right, rc.bottom, RGB(214, 210, 198));
        box(hdc, 20, 16, rc.right - 20, 174, RGB(18, 44, 32));
        SetBkMode(hdc, TRANSPARENT);

        std::string st, hx;
        { std::lock_guard lk(g_hw_mutex); st = g_hw_status; hx = g_last_event_hex; }
        int ap = g_last_pad.load(), bnk = g_current_bank.load(), m16 = g_16_levels_mode.load();
        int mg = g_pads[ap].mute_group, sb = g_step_bar.load(), tk = g_current_tick.load(), cf = g_cursor_field.load();
        int ls = g_last_step.load(), pn = g_pads[ap].pan, cseq = g_cur_seq.load();
        bool step = g_step_mode.load(), trim = g_trim_view.load(), song = g_song_mode.load();

        char f[10][24], hdr[128], l3[160], l4[160];
        std::snprintf(f[0], 24, "BPM:%d", g_bpm.load());
        std::snprintf(f[1], 24, "TC:%s", TC_NAMES[g_tc_index.load()]);
        std::snprintf(f[2], 24, "SWG:%d%%", g_swing.load());
        std::snprintf(f[3], 24, "VOL:%d%%", g_pads[ap].volume_pct);
        std::snprintf(f[4], 24, "PAN:%s%d", pn < 0 ? "L" : pn > 0 ? "R" : "C", std::abs(pn));
        std::snprintf(f[5], 24, "TUN:%+d", g_pads[ap].tune_semitones);
        std::snprintf(f[6], 24, "DEC:%d%%", g_pads[ap].decay_pct);
        std::snprintf(f[7], 24, "CUT:%d%%", g_pads[ap].cutoff_pct);
        std::snprintf(f[8], 24, "RES:%d%%", g_pads[ap].reso_pct);
        std::snprintf(f[9], 24, "MG:%s", mg == 0 ? "OFF" : std::to_string(mg).c_str());

        std::snprintf(hdr, 128, "SEQ:%d/8 %s | BAR:%d.%d | PAD:%s%02d (%-10s) | TRIM:%02d-%03d%%",
            cseq + 1, song ? "[SONG]" : "[LOOP]", (tk / (PPQN * 4)) + 1, ((tk / PPQN) % 4) + 1,
            BNK[ap / 16], (ap % 16) + 1, g_pads[ap].name.c_str(), g_pads[ap].start_pct, g_pads[ap].end_pct);

        SetTextColor(hdc, RGB(120, 255, 175));
        TextOutA(hdc, 28, 20, hdr, (int)std::strlen(hdr));
        int xs[5] = { 28, 128, 232, 340, 460 };
        for (int i = 0; i < 5; ++i) lcd_field(hdc, xs[i], 42, f[i], cf == i);
        for (int i = 0; i < 5; ++i) lcd_field(hdc, xs[i], 64, f[i + 5], cf == (i + 5));

        if (trim || step || m16 > 0)
            box(hdc, 28, 88, rc.right - 28, 114, trim ? RGB(120, 255, 175) : step ? RGB(80, 195, 255) : RGB(255, 195, 0));
        if (trim)
            std::snprintf(l3, 160, "[SAMPLE EDIT] Press again to Auto-Chop 16 | [Z] Start [C] End [I] Rev");
        else if (step)
            std::snprintf(l3, 160, "[STEP] BAR %d/2 | STEP %02d VEL:%3d ([ / ] Adj | [Y] 16-Lvl Ramp | [X] Clear)", sb + 1, ls + 1, get_step_velocity(ap, sb, ls));
        else
            std::snprintf(l3, 160, "[F1/F2] Seq | [F3] Song:%s | [F4] Copy | [F6] MIDI", song ? "ON " : "OFF");
        std::snprintf(l4, 160, "%s | RX: %s", st.c_str(), hx.c_str());

        SetTextColor(hdc, (trim || step || m16 > 0) ? RGB(15, 15, 15) : RGB(120, 255, 175));
        TextOutA(hdc, 32, 92, l3, (int)std::strlen(l3));
        SetTextColor(hdc, RGB(120, 255, 175));
        TextOutA(hdc, 32, 128, l4, (int)std::strlen(l4));

        int pbar = tk / (PPQN * 4), pstep = (tk % (PPQN * 4)) / 24;
        if (g_midi_menu.load()) {
            int mf = g_midi_field.load();
            box(hdc, 20, 186, 596, 510, RGB(18, 44, 32));
            SetTextColor(hdc, RGB(120, 255, 175));
            TextOutA(hdc, 36, 200, "=== MIDI OUTPUT & SYNC SETUP ([F6] Exit | Left/Right/Up/Down) ===", 65);
            char m0[64], m1[48], m2[48], m3[48];
            std::snprintf(m0, 64, "1. DESTINATION : %s", midi_out_dest_name());
            std::snprintf(m1, 48, "2. MIDI CHANNEL: %d", g_midi_channel.load());
            std::snprintf(m2, 48, "3. BASE NOTE   : %d (Pad 1)", g_midi_base_note.load());
            std::snprintf(m3, 48, "4. CLOCK SYNC  : %s (24 PPQN)", g_midi_clock_out.load() ? "ON" : "OFF");
            lcd_field(hdc, 36, 240, m0, mf == 0);
            lcd_field(hdc, 36, 275, m1, mf == 1);
            lcd_field(hdc, 36, 310, m2, mf == 2);
            lcd_field(hdc, 36, 345, m3, mf == 3);
            SetTextColor(hdc, RGB(80, 220, 255));
            TextOutA(hdc, 36, 405, "Hit any Pad or press Space to transmit live MIDI Notes & Clock!", 63);
            TextOutA(hdc, 36, 435, "MPC REN DIN (16:0) = Physical 5-Pin DIN Out via Ozzy Driver", 59);
            TextOutA(hdc, 36, 460, "MIDI THROUGH (14:0) = Linux Virtual Loopback (aseqdump / DAW)", 61);
        } else if (trim) {
            draw_waveform(hdc, ap);
        } else if (step) {
            int base = (ap / 8) * 8;
            for (int r = 0; r < 8; ++r) {
                int pi = base + r, y = 184 + r * 42; bool sel = (pi == ap);
                box(hdc, 20, y, 138, y + 36, sel ? RGB(80, 195, 255) : RGB(55, 58, 64));
                SetTextColor(hdc, sel ? RGB(15, 15, 15) : RGB(235, 235, 235));
                char nm[32]; std::snprintf(nm, 32, "%02d:%s", (pi % 16) + 1, g_pads[pi].name.c_str());
                TextOutA(hdc, 26, y + 9, nm, (int)std::strlen(nm));
                for (int s = 0; s < 16; ++s) {
                    uint8_t v = get_step_velocity(pi, sb, s);
                    bool hd = (g_playing.load() && pbar == sb && pstep == s);
                    int br = (v * 200) / 127;
                    COLORREF c = hd ? RGB(255, 220, 60)
                               : (v > 0) ? (sel ? RGB(30, 80 + br / 2, 120 + br / 2) : RGB(30, 75 + br / 2, 55 + br / 3))
                               : ((s / 4) % 2 == 0 ? RGB(72, 75, 82) : RGB(56, 59, 65));
                    box(hdc, 146 + s * 29, y, 172 + s * 29, y + 36, c);
                    if (sel && s == ls) box(hdc, 146 + s * 29, y + 32, 172 + s * 29, y + 36, RGB(255, 255, 255));
                }
            }
        } else {
            for (int r = 0; r < 4; ++r) for (int c = 0; c < 4; ++c) {
                int loc = (3 - r) * 4 + c, gp = bnk * 16 + loc, x = 20 + c * 147, y = 186 + r * 84;
                bool lit = (g_pad_flash[loc].load() > 0), lck = (m16 > 0 && gp == ap);
                box(hdc, x, y, x + 135, y + 72, lit ? RGB(255, 110, 40) : lck ? RGB(215, 160, 0) : RGB(72, 72, 76));
                SetTextColor(hdc, RGB(245, 245, 240));
                char pt[64];
                if (m16 == 1) std::snprintf(pt, 64, "P%02d VEL:%d", loc + 1, 15 + (loc * 112) / 15);
                else if (m16 == 2) std::snprintf(pt, 64, "P%02d TUNE:%+d", loc + 1, -7 + loc);
                else { int pmg = g_pads[gp].mute_group; std::snprintf(pt, 64, "P%02d %s", loc + 1, pmg > 0 ? ("[MG:" + std::to_string(pmg) + "]").c_str() : ""); }
                TextOutA(hdc, x + 8, y + 8, pt, (int)std::strlen(pt));
                TextOutA(hdc, x + 8, y + 32, g_pads[gp].name.c_str(), (int)g_pads[gp].name.size());
            }
        }
        SetTextColor(hdc, RGB(40, 40, 40));
        const char* h = "[=/ -] Save/Load Kit | [K/O] Save/Load Beat | [P] WAV | [Edit] Wave | [Space] Play";
        TextOutA(hdc, 20, rc.bottom - 26, h, (int)std::strlen(h));
    }

    LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        if (msg == WM_TIMER) {
            for (int i = 0; i < 16; ++i) if (g_pad_flash[i].load() > 0) g_pad_flash[i] = g_pad_flash[i].load() - 1;
            if (g_open_browser_req.exchange(false)) open_wav_for_active_pad(hwnd);
            InvalidateRect(hwnd, nullptr, FALSE); return 0;
        }
        if (msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN) {
            int mx = LOWORD(lp), my = HIWORD(lp), ap = g_last_pad.load();
            if (lbtn && mx >= 520 && mx <= 615 && my >= 16 && my <= 174) { bool m = !g_midi_menu.load(); g_midi_menu = m; if (m) { g_trim_view = false; g_step_mode = false; } }
                    else if (g_trim_view.load() && mx >= 20 && mx <= 596 && my >= 186 && my <= 510) {
                int pct = std::clamp(((mx - 20) * 100) / 576, 0, 100);
                if (msg == WM_LBUTTONDOWN) g_pads[ap].start_pct = std::min(pct, g_pads[ap].end_pct - 5);
                else                       g_pads[ap].end_pct   = std::max(pct, g_pads[ap].start_pct + 5);
                trigger_pad(ap, 115, false);
                InvalidateRect(hwnd, nullptr, FALSE); return 0;
            }
            if (msg == WM_LBUTTONDOWN && g_step_mode.load()) {
                int base = (ap / 8) * 8, r = (my - 184) / 42;
                if (r >= 0 && r < 8 && my >= 184 && ((my - 184) % 42) < 36) {
                    int pi = base + r; g_last_pad = pi;
                    if (mx >= 146 && ((mx - 146) % 29) < 26) {
                        int s = (mx - 146) / 29, b = g_step_bar.load();
                        if (s >= 0 && s < 16) { toggle_step_event(pi, b, s, 115); if (has_step_event(pi, b, s)) trigger_pad(pi, 115, false); }
                    } else if (mx >= 20 && mx <= 138) trigger_pad(pi, 115, false);
                }
                InvalidateRect(hwnd, nullptr, FALSE); return 0;
            }
        }
        if (msg == WM_KEYDOWN && !(lp & (1 << 30))) {
            int ap = g_last_pad.load();
            if (wp == VK_OEM_COMMA || wp == VK_F1)       switch_sequence((g_cur_seq.load() + NUM_SEQS - 1) % NUM_SEQS);
            else if (wp == VK_OEM_PERIOD || wp == VK_F2) switch_sequence((g_cur_seq.load() + 1) % NUM_SEQS);
            else if (wp == 'H' || wp == VK_F3)           g_song_mode = !g_song_mode.load();
            else if (wp == VK_OEM_1 || wp == VK_F4) {
                int cur = g_cur_seq.load(), nxt = (cur + 1) % NUM_SEQS;
                std::lock_guard lk(g_seq_mutex);
                g_sequences[nxt] = g_sequences[cur];
                g_cur_seq = nxt;
            }
            else if (wp == VK_OEM_PLUS)  kit_io(true);
            else if (wp == VK_OEM_MINUS) kit_io(false);
            else if (wp == VK_LEFT)  g_cursor_field = (g_cursor_field.load() + 9) % 10;
            else if (wp == VK_RIGHT) g_cursor_field = (g_cursor_field.load() + 1) % 10;
            else if (wp == VK_UP)    adjust_cursor_field(1);
            else if (wp == VK_DOWN)  adjust_cursor_field(-1);
            else if (wp == VK_PRIOR) g_last_pad = (ap > 0) ? ap - 1 : NUM_PADS - 1;
            else if (wp == VK_NEXT)  g_last_pad = (ap + 1) % NUM_PADS;
            else if (wp == 'J')      { bool nxt = !g_trim_view.load(); g_trim_view = nxt; if (nxt) g_step_mode = false; }
            else if (wp == 'U')      { auto_chop_pad_to_bank(ap, g_current_bank.load()); g_trim_view = false; std::lock_guard lk(g_hw_mutex); g_hw_status = "AUTO-CHOPPED -> 16 PADS"; }
            else if (wp == 'Z')      { g_pads[ap].start_pct = (g_pads[ap].start_pct + 5) % std::max(5, g_pads[ap].end_pct); trigger_pad(ap, 115, false); }
            else if (wp == 'C')      { g_pads[ap].end_pct = (g_pads[ap].end_pct > g_pads[ap].start_pct + 10) ? g_pads[ap].end_pct - 5 : 100; trigger_pad(ap, 115, false); }
            else if (wp == 'I')      { toggle_pad_reverse(ap); trigger_pad(ap, 115, false); }
            else if (wp == VK_OEM_4 || wp == VK_OEM_6) {
                int b = g_step_bar.load(), s = g_last_step.load();
                adjust_step_velocity(ap, b, s, wp == VK_OEM_6 ? 12 : -12);
                uint8_t v = get_step_velocity(ap, b, s);
                if (v > 0) trigger_pad(ap, v, false);
            }
            else if (wp == 'Y' && g_step_mode.load()) apply_16_level_ramp(ap, g_step_bar.load());
            else if (wp == 'V') { g_trim_view = false; g_step_mode = false; g_16_levels_mode = (g_16_levels_mode.load() + 1) % 3; }
            else if (wp == 'M') g_pads[ap].mute_group = (g_pads[ap].mute_group + 1) % 5;
            else if (wp == 'G') { g_trim_view = false; g_16_levels_mode = 0; g_step_mode = !g_step_mode.load(); }
            else if (wp == 'N') g_step_bar = (g_step_bar.load() + 1) % 2;
            else if (wp == 'T') g_tc_index = (g_tc_index.load() + 1) % 6;
            else if (wp == 'K') beat_io(true);
            else if (wp == 'O') beat_io(false);
            else if (wp == 'P') export_wav();
            else if (wp == 'X') { std::lock_guard lk(g_seq_mutex); auto& sq = g_sequences[g_cur_seq.load()]; sq.erase(std::remove_if(sq.begin(), sq.end(), [ap](const SeqEvent& e){ return e.pad == ap; }), sq.end()); }
            else if (wp == 'B') open_wav_for_active_pad(hwnd);
            else if (wp == 'L') g_learn_pad = (g_learn_pad.load() < 0) ? 0 : -1;
            else if (wp == VK_SPACE) { bool n = !g_playing.load(); if (n) g_current_tick = 0; g_playing = n; }
            else if (wp == VK_TAB) g_current_bank = (g_current_bank.load() + 1) % NUM_BANKS;
            else { int loc = key_to_pad(wp); if (loc >= 0) handle_pad_hit(loc, 115); }
            InvalidateRect(hwnd, nullptr, FALSE); return 0;
        }
        if (msg == WM_PAINT) { PAINTSTRUCT ps{}; HDC hdc = BeginPaint(hwnd, &ps); draw_ui(hwnd, hdc); EndPaint(hwnd, &ps); return 0; }
        if (msg == WM_DESTROY) { g_running = false; PostQuitMessage(0); return 0; }
        return DefWindowProcA(hwnd, msg, wp, lp);
    }

    int run_app(HINSTANCE hInst, int nShow) {
        init_default_mpc_kit();
        midi_out_init();
        std::thread a_thr(audio_sequencer_thread), u_thr(usb_hardware_thread);
        WNDCLASSA wc{ 0, WndProc, 0, 0, hInst, nullptr, LoadCursorA(nullptr, IDC_ARROW), nullptr, nullptr, "OpenMPC3000Wnd" };
        RegisterClassA(&wc);
        HWND hwnd = CreateWindowExA(0, "OpenMPC3000Wnd", "OpenMPC 3000 - Akai MPC Renaissance", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, CW_USEDEFAULT, CW_USEDEFAULT, 635, 580, nullptr, nullptr, hInst, nullptr);
        ShowWindow(hwnd, nShow); SetTimer(hwnd, 1, 30, nullptr);
        MSG msg{}; while (GetMessageA(&msg, nullptr, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageA(&msg); }
        g_running = false;
        if (u_thr.joinable()) u_thr.join();
        if (a_thr.joinable()) a_thr.join();
        midi_out_shutdown();
        return 0;
    }
}

int main() { return run_app(GetModuleHandleA(nullptr), SW_SHOWDEFAULT); }
int WINAPI WinMain(HINSTANCE hInst, HINSTANCE, LPSTR, int nShow) { return run_app(hInst, nShow); }
 
#else
    void box(HDC& hdc, int x1, int y1, int x2, int y2, COLORREF c) {
        SDL_SetRenderDrawColor(hdc.ren, (c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF, 255);
        SDL_Rect r{ std::min(x1, x2), std::min(y1, y2), std::abs(x2 - x1), std::abs(y2 - y1) };
        SDL_RenderFillRect(hdc.ren, &r);
    }

    void lcd_field(HDC& hdc, int x, int y, const char* txt, bool sel) {
        if (sel) { box(hdc, x - 3, y - 2, x + (int)std::strlen(txt) * 8 + 3, y + 18, RGB(120, 255, 175)); SetTextColor(hdc, RGB(18, 44, 32)); }
        else SetTextColor(hdc, RGB(120, 255, 175));
        TextOutA(hdc, x, y, txt, (int)std::strlen(txt));
    }
    void draw_waveform(HDC hdc, int ap) {
        int wx = 20, wy = 186, ww = 576, wh = 324;
        box(hdc, wx, wy, wx + ww, wy + wh, RGB(18, 44, 32));
        std::vector<float> smp;
        int sp = 0, ep = 100;
        { std::lock_guard lk(g_audio_mutex); smp = g_pads[ap].samples; sp = g_pads[ap].start_pct; ep = g_pads[ap].end_pct; }
        int sx = wx + (ww * sp) / 100, ex = wx + (ww * ep) / 100;
        box(hdc, sx, wy, ex, wy + wh, RGB(28, 72, 52));

        int mid_y = wy + wh / 2;
        box(hdc, wx, mid_y, wx + ww, mid_y + 1, RGB(50, 110, 80));

        if (!smp.empty()) {
            size_t step = std::max<size_t>(1, smp.size() / ww);
            size_t stride = std::max<size_t>(1, step / 32);
            for (int x = 0; x < ww; ++x) {
                size_t idx = std::min(smp.size() - 1, static_cast<size_t>(x) * step);
                float peak = 0.0f;
                for (size_t k = 0; k < step && idx + k < smp.size(); k += stride)
                    peak = std::max(peak, std::fabs(smp[idx + k]));
                int h = std::max(1, static_cast<int>(peak * (wh * 0.45f)));
                bool inside = (wx + x >= sx && wx + x <= ex);
                box(hdc, wx + x, mid_y - h, wx + x + 1, mid_y + h, inside ? RGB(120, 255, 175) : RGB(55, 115, 85));
            }
        }
        for (int i = 1; i < 16; ++i) {
            int gx = sx + ((ex - sx) * i) / 16;
            box(hdc, gx, wy + 34, gx + 1, wy + wh - 10, RGB(50, 130, 95));
        }
        box(hdc, sx, wy, sx + 3, wy + wh, RGB(80, 220, 255));
        box(hdc, ex - 3, wy, ex, wy + wh, RGB(255, 180, 40));

        SetTextColor(hdc, RGB(80, 220, 255));
        char stxt[48]; std::snprintf(stxt, 48, "START: %d%% (L-Click)", sp);
        TextOutA(hdc, wx + 10, wy + 10, stxt, (int)std::strlen(stxt));
        SetTextColor(hdc, RGB(120, 255, 175));
        TextOutA(hdc, wx + 225, wy + 10, "[U / Edit] CHOP 16", 18);
        SetTextColor(hdc, RGB(255, 180, 40));
        char etxt[48]; std::snprintf(etxt, 48, "END: %d%% (R-Click)", ep);
        TextOutA(hdc, wx + ww - 165, wy + 10, etxt, (int)std::strlen(etxt));
    }

    void draw_ui(HWND hwnd, HDC hdc) {
        RECT rc{}; GetClientRect(hwnd, &rc);
        box(hdc, 0, 0, rc.right, rc.bottom, RGB(214, 210, 198));
        box(hdc, 20, 16, rc.right - 20, 174, RGB(18, 44, 32));
        SetBkMode(hdc, TRANSPARENT);

        std::string st, hx;
        { std::lock_guard lk(g_hw_mutex); st = g_hw_status; hx = g_last_event_hex; }
        int ap = g_last_pad.load(), bnk = g_current_bank.load(), m16 = g_16_levels_mode.load();
        int mg = g_pads[ap].mute_group, sb = g_step_bar.load(), tk = g_current_tick.load(), cf = g_cursor_field.load();
        int ls = g_last_step.load(), pn = g_pads[ap].pan, cseq = g_cur_seq.load();
        bool step = g_step_mode.load(), trim = g_trim_view.load(), song = g_song_mode.load();

        char f[10][24], hdr[128], l3[160], l4[160];
        std::snprintf(f[0], 24, "BPM:%d", g_bpm.load());
        std::snprintf(f[1], 24, "TC:%s", TC_NAMES[g_tc_index.load()]);
        std::snprintf(f[2], 24, "SWG:%d%%", g_swing.load());
        std::snprintf(f[3], 24, "VOL:%d%%", g_pads[ap].volume_pct);
        std::snprintf(f[4], 24, "PAN:%s%d", pn < 0 ? "L" : pn > 0 ? "R" : "C", std::abs(pn));
        std::snprintf(f[5], 24, "TUN:%+d", g_pads[ap].tune_semitones);
        std::snprintf(f[6], 24, "DEC:%d%%", g_pads[ap].decay_pct);
        std::snprintf(f[7], 24, "CUT:%d%%", g_pads[ap].cutoff_pct);
        std::snprintf(f[8], 24, "RES:%d%%", g_pads[ap].reso_pct);
        std::snprintf(f[9], 24, "MG:%s", mg == 0 ? "OFF" : std::to_string(mg).c_str());

        std::snprintf(hdr, 128, "SEQ:%d/8 %s | BAR:%d.%d | PAD:%s%02d (%-10s) | TRIM:%02d-%03d%%",
            cseq + 1, song ? "[SONG]" : "[LOOP]", (tk / (PPQN * 4)) + 1, ((tk / PPQN) % 4) + 1,
            BNK[ap / 16], (ap % 16) + 1, g_pads[ap].name.c_str(), g_pads[ap].start_pct, g_pads[ap].end_pct);

        SetTextColor(hdc, RGB(120, 255, 175));
        TextOutA(hdc, 28, 20, hdr, (int)std::strlen(hdr));
        int xs[5] = { 28, 128, 232, 340, 460 };
        for (int i = 0; i < 5; ++i) lcd_field(hdc, xs[i], 42, f[i], cf == i);
        for (int i = 0; i < 5; ++i) lcd_field(hdc, xs[i], 64, f[i + 5], cf == (i + 5));

        if (trim || step || m16 > 0)
            box(hdc, 28, 88, rc.right - 28, 114, trim ? RGB(120, 255, 175) : step ? RGB(80, 195, 255) : RGB(255, 195, 0));
        if (trim)
            std::snprintf(l3, 160, "[SAMPLE EDIT] Press again to Auto-Chop 16 | [Z] Start [C] End [I] Rev");
        else if (step)
            std::snprintf(l3, 160, "[STEP] BAR %d/2 | STEP %02d VEL:%3d ([ / ] Adj | [Y] 16-Lvl Ramp | [X] Clear)", sb + 1, ls + 1, get_step_velocity(ap, sb, ls));
        else
            std::snprintf(l3, 160, "[F1/F2] Seq | [F3] Song:%s | [F4] Copy | [F6] MIDI", song ? "ON " : "OFF");
        std::snprintf(l4, 160, "%s | RX: %s", st.c_str(), hx.c_str());

        SetTextColor(hdc, (trim || step || m16 > 0) ? RGB(15, 15, 15) : RGB(120, 255, 175));
        TextOutA(hdc, 32, 92, l3, (int)std::strlen(l3));
        SetTextColor(hdc, RGB(120, 255, 175));
        TextOutA(hdc, 32, 128, l4, (int)std::strlen(l4));

        int pbar = tk / (PPQN * 4), pstep = (tk % (PPQN * 4)) / 24;
        if (g_midi_menu.load()) {
            int mf = g_midi_field.load();
            box(hdc, 20, 186, 596, 510, RGB(18, 44, 32));
            SetTextColor(hdc, RGB(120, 255, 175));
            TextOutA(hdc, 36, 200, "=== MIDI OUTPUT & SYNC SETUP ([F6] Exit | Left/Right/Up/Down) ===", 65);
            char m0[64], m1[48], m2[48], m3[48];
            std::snprintf(m0, 64, "1. DESTINATION : %s", midi_out_dest_name());
            std::snprintf(m1, 48, "2. MIDI CHANNEL: %d", g_midi_channel.load());
            std::snprintf(m2, 48, "3. BASE NOTE   : %d (Pad 1)", g_midi_base_note.load());
            std::snprintf(m3, 48, "4. CLOCK SYNC  : %s (24 PPQN)", g_midi_clock_out.load() ? "ON" : "OFF");
            lcd_field(hdc, 36, 240, m0, mf == 0);
            lcd_field(hdc, 36, 275, m1, mf == 1);
            lcd_field(hdc, 36, 310, m2, mf == 2);
            lcd_field(hdc, 36, 345, m3, mf == 3);
            SetTextColor(hdc, RGB(80, 220, 255));
            TextOutA(hdc, 36, 405, "Hit any Pad or press Space to transmit live MIDI Notes & Clock!", 63);
            TextOutA(hdc, 36, 435, "MPC REN DIN (16:0) = Physical 5-Pin DIN Out via Ozzy Driver", 59);
            TextOutA(hdc, 36, 460, "MIDI THROUGH (14:0) = Linux Virtual Loopback (aseqdump / DAW)", 61);
        } else if (trim) {
            draw_waveform(hdc, ap);
        } else if (step) {
            int base = (ap / 8) * 8;
            for (int r = 0; r < 8; ++r) {
                int pi = base + r, y = 184 + r * 42; bool sel = (pi == ap);
                box(hdc, 20, y, 138, y + 36, sel ? RGB(80, 195, 255) : RGB(55, 58, 64));
                SetTextColor(hdc, sel ? RGB(15, 15, 15) : RGB(235, 235, 235));
                char nm[32]; std::snprintf(nm, 32, "%02d:%s", (pi % 16) + 1, g_pads[pi].name.c_str());
                TextOutA(hdc, 26, y + 9, nm, (int)std::strlen(nm));
                for (int s = 0; s < 16; ++s) {
                    uint8_t v = get_step_velocity(pi, sb, s);
                    bool hd = (g_playing.load() && pbar == sb && pstep == s);
                    int br = (v * 200) / 127;
                    COLORREF c = hd ? RGB(255, 220, 60)
                               : (v > 0) ? (sel ? RGB(30, 80 + br / 2, 120 + br / 2) : RGB(30, 75 + br / 2, 55 + br / 3))
                               : ((s / 4) % 2 == 0 ? RGB(72, 75, 82) : RGB(56, 59, 65));
                    box(hdc, 146 + s * 29, y, 172 + s * 29, y + 36, c);
                    if (sel && s == ls) box(hdc, 146 + s * 29, y + 32, 172 + s * 29, y + 36, RGB(255, 255, 255));
                }
            }
        } else {
            for (int r = 0; r < 4; ++r) for (int c = 0; c < 4; ++c) {
                int loc = (3 - r) * 4 + c, gp = bnk * 16 + loc, x = 20 + c * 147, y = 186 + r * 84;
                bool lit = (g_pad_flash[loc].load() > 0), lck = (m16 > 0 && gp == ap);
                box(hdc, x, y, x + 135, y + 72, lit ? RGB(255, 110, 40) : lck ? RGB(215, 160, 0) : RGB(72, 72, 76));
                SetTextColor(hdc, RGB(245, 245, 240));
                char pt[64];
                if (m16 == 1) std::snprintf(pt, 64, "P%02d VEL:%d", loc + 1, 15 + (loc * 112) / 15);
                else if (m16 == 2) std::snprintf(pt, 64, "P%02d TUNE:%+d", loc + 1, -7 + loc);
                else { int pmg = g_pads[gp].mute_group; std::snprintf(pt, 64, "P%02d %s", loc + 1, pmg > 0 ? ("[MG:" + std::to_string(pmg) + "]").c_str() : ""); }
                TextOutA(hdc, x + 8, y + 8, pt, (int)std::strlen(pt));
                TextOutA(hdc, x + 8, y + 32, g_pads[gp].name.c_str(), (int)g_pads[gp].name.size());
            }
        }
        SetTextColor(hdc, RGB(40, 40, 40));
        const char* h = "[\] MIDI | [=/ -] Kit | [K/O] Beat | [P] WAV | [J] Wave | [Space] Play";
        TextOutA(hdc, 20, rc.bottom - 26, h, (int)std::strlen(h));
    }


    int run_app() {
        init_default_mpc_kit();
        midi_out_init();
        SDL_Init(SDL_INIT_VIDEO); TTF_Init();
        TTF_Font* font = TTF_OpenFont("/usr/share/fonts/truetype/dejavu/DejaVuSansMono-Bold.ttf", 13);
        SDL_Window* win = SDL_CreateWindow("OpenMPC 3000 - Akai MPC Renaissance", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 635, 580, SDL_WINDOW_SHOWN);
        SDL_Renderer* ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
        HDC hdc{ ren, font, {255, 255, 255, 255} };
        std::thread a_thr;
        if (!g_bridge_mode) { sampler_start_thread(); a_thr = std::thread(audio_sequencer_thread); }
        std::thread u_thr(usb_hardware_thread);
        uint32_t last_tick = SDL_GetTicks();

        while (g_running) {
            SDL_Event ev;
            while (SDL_PollEvent(&ev)) {
                if (ev.type == SDL_QUIT) g_running = false;
                else if (ev.type == SDL_MOUSEBUTTONDOWN) {
                    int mx = ev.button.x, my = ev.button.y, ap = g_last_pad.load();
                    bool lbtn = (ev.button.button == SDL_BUTTON_LEFT);
                    if (lbtn && mx >= 520 && mx <= 615 && my >= 16 && my <= 174) { bool m = !g_midi_menu.load(); g_midi_menu = m; if (m) { g_trim_view = false; g_step_mode = false; } }
                    else if (g_trim_view.load() && mx >= 20 && mx <= 596 && my >= 186 && my <= 510) {
                        int pct = std::clamp(((mx - 20) * 100) / 576, 0, 100);
                        if (lbtn) g_pads[ap].start_pct = std::min(pct, g_pads[ap].end_pct - 5);
                        else      g_pads[ap].end_pct   = std::max(pct, g_pads[ap].start_pct + 5);
                        trigger_pad(ap, 115, false);
                    } else if (lbtn && g_step_mode.load()) {
                        int base = (ap / 8) * 8, r = (my - 184) / 42;
                        if (r >= 0 && r < 8 && my >= 184 && ((my - 184) % 42) < 36) {
                            int pi = base + r; g_last_pad = pi;
                            if (mx >= 146 && ((mx - 146) % 29) < 26) {
                                int s = (mx - 146) / 29, b = g_step_bar.load();
                                if (s >= 0 && s < 16) { toggle_step_event(pi, b, s, 115); if (has_step_event(pi, b, s)) trigger_pad(pi, 115, false); }
                            } else if (mx >= 20 && mx <= 138) trigger_pad(pi, 115, false);
                        }
                    }
                } else if (ev.type == SDL_KEYDOWN && !ev.key.repeat) {
                    SDL_Keycode wp = ev.key.keysym.sym;
                    int ap = g_last_pad.load();
                    if (wp == VK_OEM_COMMA || wp == VK_F1)       switch_sequence((g_cur_seq.load() + NUM_SEQS - 1) % NUM_SEQS);
                    else if (wp == VK_OEM_PERIOD || wp == VK_F2) switch_sequence((g_cur_seq.load() + 1) % NUM_SEQS);
                    else if (wp == SDLK_h || wp == VK_F3)        g_song_mode = !g_song_mode.load();
                    else if (wp == VK_OEM_1 || wp == VK_F4) {
                        int cur = g_cur_seq.load(), nxt = (cur + 1) % NUM_SEQS;
                        std::lock_guard lk(g_seq_mutex); g_sequences[nxt] = g_sequences[cur]; g_cur_seq = nxt;
                    }
                    else if (wp == VK_OEM_PLUS)  kit_io(true);
                    else if (wp == VK_OEM_MINUS) kit_io(false);
                    else if (wp == VK_F6 || wp == SDLK_BACKSLASH) { bool m = !g_midi_menu.load(); g_midi_menu = m; if (m) { g_trim_view = false; g_step_mode = false; } }
                    else if (wp == VK_LEFT)  { if (g_midi_menu.load()) g_midi_field = (g_midi_field.load() + 3) % 4; else g_cursor_field = (g_cursor_field.load() + 9) % 10; }
                    else if (wp == VK_RIGHT) { if (g_midi_menu.load()) g_midi_field = (g_midi_field.load() + 1) % 4; else g_cursor_field = (g_cursor_field.load() + 1) % 10; }
                    else if (wp == VK_UP)    { if (g_midi_menu.load()) midi_out_adjust_field(1); else adjust_cursor_field(1); }
                    else if (wp == VK_DOWN)  { if (g_midi_menu.load()) midi_out_adjust_field(-1); else adjust_cursor_field(-1); }
                    else if (wp == VK_PRIOR) g_last_pad = (ap > 0) ? ap - 1 : NUM_PADS - 1;
                    else if (wp == VK_NEXT)  g_last_pad = (ap + 1) % NUM_PADS;
                    else if (wp == SDLK_j)   { bool nxt = !g_trim_view.load(); g_trim_view = nxt; if (nxt) g_step_mode = false; }
                    else if (wp == SDLK_u)   { auto_chop_pad_to_bank(ap, g_current_bank.load()); g_trim_view = false; std::lock_guard lk(g_hw_mutex); g_hw_status = "AUTO-CHOPPED -> 16 PADS"; }
                    else if (wp == SDLK_z)   { g_pads[ap].start_pct = (g_pads[ap].start_pct + 5) % std::max(5, g_pads[ap].end_pct); trigger_pad(ap, 115, false); }
                    else if (wp == SDLK_c)   { g_pads[ap].end_pct = (g_pads[ap].end_pct > g_pads[ap].start_pct + 10) ? g_pads[ap].end_pct - 5 : 100; trigger_pad(ap, 115, false); }
                    else if (wp == SDLK_i)   { toggle_pad_reverse(ap); trigger_pad(ap, 115, false); }
                    else if (wp == VK_OEM_4 || wp == VK_OEM_6) {
                        int b = g_step_bar.load(), s = g_last_step.load();
                        adjust_step_velocity(ap, b, s, wp == VK_OEM_6 ? 12 : -12);
                        uint8_t v = get_step_velocity(ap, b, s); if (v > 0) trigger_pad(ap, v, false);
                    }
                    else if (wp == SDLK_y && g_step_mode.load()) apply_16_level_ramp(ap, g_step_bar.load());
                    else if (wp == SDLK_v) { g_trim_view = false; g_step_mode = false; g_16_levels_mode = (g_16_levels_mode.load() + 1) % 3; }
                    else if (wp == SDLK_m) g_pads[ap].mute_group = (g_pads[ap].mute_group + 1) % 5;
                    else if (wp == SDLK_g) { g_trim_view = false; g_16_levels_mode = 0; g_step_mode = !g_step_mode.load(); }
                    else if (wp == SDLK_n) g_step_bar = (g_step_bar.load() + 1) % 2;
                    else if (wp == SDLK_t) g_tc_index = (g_tc_index.load() + 1) % 6;
                    else if (wp == SDLK_k) beat_io(true);
                    else if (wp == SDLK_o) beat_io(false);
                    else if (wp == SDLK_p) export_wav();
                    else if (wp == SDLK_x) { std::lock_guard lk(g_seq_mutex); auto& sq = g_sequences[g_cur_seq.load()]; sq.erase(std::remove_if(sq.begin(), sq.end(), [ap](const SeqEvent& e){ return e.pad == ap; }), sq.end()); }
                    else if (wp == SDLK_b) open_wav_for_active_pad(win);
                    else if (wp == SDLK_l) g_learn_pad = (g_learn_pad.load() < 0) ? 0 : -1;
                    else if (wp == VK_SPACE) { bool n = !g_playing.load(); if (n) g_current_tick = 0; g_playing = n; }
                    else if (wp == VK_TAB) g_current_bank = (g_current_bank.load() + 1) % NUM_BANKS;
                    else { SDL_Keycode u = (wp >= 'a' && wp <= 'z') ? (wp - 'a' + 'A') : wp; int loc = key_to_pad(u); if (loc >= 0) handle_pad_hit(loc, 115); }
                }
            }
            if (SDL_GetTicks() - last_tick >= 30) {
                last_tick = SDL_GetTicks();
                for (int i = 0; i < 16; ++i) if (g_pad_flash[i].load() > 0) g_pad_flash[i] = g_pad_flash[i].load() - 1;
                if (g_open_browser_req.exchange(false)) open_wav_for_active_pad(win);
            }
            draw_ui(win, hdc); SDL_RenderPresent(ren); SDL_Delay(10);
        }
        g_running = false;
        if (u_thr.joinable()) u_thr.join();
        if (a_thr.joinable()) a_thr.join();
        midi_out_shutdown();
        if (font) TTF_CloseFont(font);
        SDL_DestroyRenderer(ren); SDL_DestroyWindow(win); TTF_Quit(); SDL_Quit();
        return 0;
    }
}
int main(int argc, char** argv) { for (int i = 1; i < argc; ++i) if (std::string(argv[i]) == "--bridge") g_bridge_mode = true; g_midi_dest = 3; return run_app(); }
#endif
