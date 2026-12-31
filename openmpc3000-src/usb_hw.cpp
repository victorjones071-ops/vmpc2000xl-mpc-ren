extern bool g_bridge_mode;
// C:\OpenMPC3000\src\usb_hw.cpp
#include "usb_hw.h"
#include "config.h"
#include "audio.h"
#include "lcd_ui.h"
#include "midi_out.h"
#include "sampler.h"

#include <libusb.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <thread>

std::mutex g_hw_mutex;
static std::mutex g_usb_tx_mutex;
static libusb_device_handle* g_usb_handle = nullptr;

void usb_hw_send_midi(uint8_t cable, uint8_t status, uint8_t d1, uint8_t d2) {
    std::lock_guard<std::mutex> lk(g_usb_tx_mutex);
    if (!g_usb_handle) return;
    uint8_t cin = (status >= 0xF0) ? 0x0F : ((status >> 4) & 0x0F);
    uint8_t pkt[4] = { static_cast<uint8_t>(((cable & 0x0F) << 4) | cin), status, d1, d2 };
    int act = 0;
    libusb_bulk_transfer(g_usb_handle, HwConfig::USB_EP_LCD_OUT, pkt, 4, &act, 5);
}
std::string g_hw_status = "HW: SEARCHING...";
std::string g_last_event_hex = "NONE";
std::atomic<int> g_cursor_field(0);
std::atomic<bool> g_trim_view(false);
std::atomic<int> g_learn_pad(-1);
std::atomic<bool> g_full_level(false);
std::atomic<bool> g_rec_held(false);
std::atomic<bool> g_overdub_held(false);
static std::atomic<bool> g_shift_held(false);
static uint64_t g_last_pad_ms[16]{};

uint8_t g_pad_notes[16] = {
    0x25, 0x24, 0x2A, 0x52,
    0x28, 0x26, 0x2E, 0x2C,
    0x30, 0x2F, 0x2D, 0x2B,
    0x31, 0x37, 0x33, 0x35
};

void load_padmap() {
    std::ifstream f("padmap.cfg", std::ios::binary);
    if (f) f.read(reinterpret_cast<char*>(g_pad_notes), 16);
}

void save_padmap() {
    std::ofstream f("padmap.cfg", std::ios::binary | std::ios::trunc);
    if (f) f.write(reinterpret_cast<const char*>(g_pad_notes), 16);
}

void set_hw_status(const std::string& s) {
    std::lock_guard<std::mutex> lk(g_hw_mutex);
    g_hw_status = s;
}

void adjust_cursor_field(int delta) {
    int pad = g_last_pad.load();
    if (pad < 0 || pad >= NUM_PADS) pad = 0;
    int fld = g_cursor_field.load();

    if (fld == 0)      g_bpm = std::clamp(g_bpm.load() + delta, 40, 240);
    else if (fld == 1) g_tc_index = std::clamp(g_tc_index.load() + delta, 0, 5);
    else if (fld == 2) g_swing = std::clamp(g_swing.load() + delta, 50, 75);
    else if (fld == 3) g_pads[pad].volume_pct = std::clamp(g_pads[pad].volume_pct + delta * 2, 0, 100);
    else if (fld == 4) g_pads[pad].pan = std::clamp(g_pads[pad].pan + delta * 2, -50, 50);
    else if (fld == 5) g_pads[pad].tune_semitones = std::clamp(g_pads[pad].tune_semitones + delta, -24, 24);
    else if (fld == 6) g_pads[pad].decay_pct = std::clamp(g_pads[pad].decay_pct + delta * 2, 5, 100);
    else if (fld == 7) g_pads[pad].cutoff_pct = std::clamp(g_pads[pad].cutoff_pct + delta * 2, 0, 100);
    else if (fld == 8) g_pads[pad].reso_pct = std::clamp(g_pads[pad].reso_pct + delta * 2, 0, 100);
    else if (fld == 9) g_pads[pad].mute_group = std::clamp(g_pads[pad].mute_group + (delta > 0 ? 1 : -1), 0, 4);
}

int find_pad_by_note(uint8_t note) {
    for (int i = 0; i < 16; ++i) {
        if (g_pad_notes[i] == note) return i;
    }
    return -1;
}


static void send_hw_led_once(uint8_t id, bool on) {
    uint8_t v = on ? 0x7F : 0x00;
    uint8_t pkt[8] = { 0x09, 0x90, id, v, 0x0B, 0xB0, id, v };
    std::lock_guard<std::mutex> lk(g_usb_tx_mutex);
    if (g_usb_handle) {
        int act = 0;
        libusb_bulk_transfer(g_usb_handle, HwConfig::USB_EP_LCD_OUT, pkt, 8, &act, 20);
    }
}

static void update_bridge_leds(uint8_t btn, bool press) {
    if (!press) return;
    static bool s_play = false, s_rec = false, s_odub = false;
    if (btn == HwConfig::NOTE_PLAY_ALT || btn == HwConfig::CC_PLAY) {
        s_play = !s_play;
        if (!s_play) { s_rec = false; s_odub = false; }
    } else if (btn == HwConfig::NOTE_PLAY_START_ALT || btn == HwConfig::CC_PLAY_START) {
        s_play = true;
    } else if (btn == HwConfig::NOTE_STOP_ALT || btn == HwConfig::CC_STOP) {
        s_play = false; s_rec = false; s_odub = false;
    } else if (btn == HwConfig::NOTE_REC_ALT || btn == HwConfig::CC_REC) {
        s_rec = !s_rec; if (s_rec) s_odub = false;
    } else if (btn == HwConfig::NOTE_OVERDUB_ALT || btn == HwConfig::CC_OVERDUB) {
        s_odub = !s_odub; if (s_odub) s_rec = false;
    } else {
        return;
    }
    send_hw_led_once(0x52, s_play); // PLAY LED
    send_hw_led_once(0x49, s_rec);  // REC LED
    send_hw_led_once(0x50, s_odub); // OVERDUB LED
}

void handle_hw_midi_msg(uint8_t b0, uint8_t st, uint8_t d1, uint8_t d2) {
    {
        char hexbuf[32];
        std::snprintf(hexbuf, sizeof(hexbuf), "%02X %02X %02X %02X", b0, st, d1, d2);
        std::lock_guard<std::mutex> lk(g_hw_mutex);
        g_last_event_hex = hexbuf;
    }

    uint8_t cmd = st & 0xF0;
    if (g_bridge_mode) {
        uint8_t ch = st & 0x0F;
        bool press = (cmd == 0x90 && d2 > 0);
        // Handle dedicated screen/function codes 0x64..0x6F on ANY channel (Ch 1 or Ch 10)
        if ((cmd == 0x90 || cmd == 0x80) && d1 >= 0x64 && d1 <= 0x6F) {
            uint8_t val = press ? 127 : 0;
            uint8_t mapped = (d1 == 0x64) ? 0x78 : (d1 == 0x6E ? 0x31 : d1);
            midi_out_send_bridge_msg(0xB0, mapped, val);
            update_bridge_leds(mapped, press);
            return;
        }
        if ((cmd == 0x90 || cmd == 0x80) && ch != 0x09) {
            uint8_t val = press ? 127 : 0;
            uint8_t mapped = d1;
            if (d1 == 0x71)                               mapped = 0x7B; // Hardware AFTER/ASSIGN (Note 0x71) -> CC 0x7B
            else if (d1 == HwConfig::NOTE_REC_ALT)             mapped = HwConfig::CC_REC;
            else if (d1 == HwConfig::NOTE_OVERDUB_ALT)    mapped = HwConfig::CC_OVERDUB;
            else if (d1 == HwConfig::NOTE_STOP_ALT)       mapped = HwConfig::CC_STOP;
            else if (d1 == HwConfig::NOTE_PLAY_ALT)       mapped = HwConfig::CC_PLAY;
            else if (d1 == HwConfig::NOTE_PLAY_START_ALT) mapped = HwConfig::CC_PLAY_START;
            midi_out_send_bridge_msg(0xB0, mapped, val);
            update_bridge_leds(mapped, press);
        } else if (cmd == 0xB0) {
            if (d1 >= HwConfig::CC_QLINK_TUNE && d1 <= HwConfig::CC_QLINK_RESO) {
                static int s_slider_val = 64;
                int delta = (d2 < 64) ? int(d2) : int(d2) - 128;
                s_slider_val = std::clamp(s_slider_val + delta * 2, 0, 127);
                midi_out_send_bridge_msg(0xB0, 0x10, uint8_t(s_slider_val));
            } else {
                midi_out_send_bridge_msg(0xB0, d1, d2);
                update_bridge_leds(d1, d2 > 0);
            }
        }
    }

    // Poly Aftertouch
    if (cmd == 0xA0) {
        int local = find_pad_by_note(d1);
        if (local >= 0 && g_pad_held_vel[local].load() > 0) {
            g_pad_held_vel[local] = g_full_level.load() ? 127 : std::max<uint8_t>(15, d2);
        }
        return;
    }

    // Note On / Note Off (Pads, Transport & Function Buttons)
    if (cmd == 0x90 || cmd == 0x80) {
        bool is_press = (cmd == 0x90 && d2 > 0);
        if (d1 == 0x31 && (st & 0x0F) == 0x00) { g_shift_held = is_press; return; }
        int learn = g_learn_pad.load();

        if (is_press && learn >= 0 && learn < 16 && (st & 0x0F) == 0x09) {
            g_pad_notes[learn] = d1;
            save_padmap();
            g_learn_pad = (learn + 1 < 16) ? (learn + 1) : -1;
            handle_pad_hit(learn, d2);
            return;
        }

        if ((st & 0x0F) == 0x09) {
            int local = find_pad_by_note(d1);
            if (local >= 0) {
                if (is_press) {
                    uint64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now().time_since_epoch()).count();
                    if (now_ms - g_last_pad_ms[local] < 8) return;
                    g_last_pad_ms[local] = now_ms;

                    uint8_t vel = g_full_level.load()
                        ? 127
                        : static_cast<uint8_t>(std::clamp(int(std::pow(d2 / 127.0f, 0.82f) * 112.0f + 15.0f), 15, 127));
                    g_pad_held_vel[local] = vel;

                    if (g_step_mode.load()) {
                        int ap = g_last_pad.load();
        if (d1 == HwConfig::BTN_MIDI_MENU) { bool m = !g_midi_menu.load(); g_midi_menu = m; if (m) { g_trim_view = false; g_step_mode = false; } set_hw_status(m ? "MIDI SETUP MENU" : "MAIN SCREEN"); return; }
                        int sb = g_step_bar.load();
                        toggle_step_event(ap, sb, local, vel);
                        if (has_step_event(ap, sb, local)) trigger_pad(ap, vel, false);
                    } else {
                        handle_pad_hit(local, vel);
                    }
                } else {
                    g_pad_held_vel[local] = 0;
                }
            }
            return;
        }

        // Transport Buttons via MIDI Note (MPC Renaissance Raw USB)
            if (d1 == HwConfig::NOTE_REC_ALT) {
            g_rec_held = is_press;
            if (is_press) {
                if (g_sampler_view.load()) { sampler_arm_or_rec(); return; }
                bool nxt = !g_recording.load();
                g_recording = nxt;
                if (nxt) g_overdub = false;
                set_hw_status(nxt ? "REC: ARMED" : "REC: OFF");
            }
            return;
        }
        if (d1 == HwConfig::NOTE_OVERDUB_ALT) {
            g_overdub_held = is_press;
            if (is_press) {
                bool nxt = !g_overdub.load();
                g_overdub = nxt;
                if (nxt) g_recording = false;
                set_hw_status(nxt ? "OVERDUB: ARMED" : "OVERDUB: OFF");
            }
            return;
        }
        if (d1 == HwConfig::NOTE_STOP_ALT) {
            if (is_press) {
                if (g_sampler_view.load()) { sampler_stop_and_handoff(); return; }
                g_playing = false;
                g_recording = false;
                g_overdub = false;
                set_hw_status("STOPPED");
            }
            return;
        }
        if (d1 == HwConfig::NOTE_PLAY_START_ALT) {
            if (is_press) {
                if (g_sampler_view.load()) { sampler_force_rec(); return; }
                if (g_rec_held.load()) {
                    std::lock_guard<std::mutex> lk(g_seq_mutex);
                    g_sequences[g_cur_seq.load()].clear();
                    g_recording = true;
                    g_overdub = false;
                    set_hw_status("CLEARED SEQ -> RECORDING");
                } else if (g_overdub_held.load()) {
                    g_overdub = true;
                    g_recording = false;
                    set_hw_status("OVERDUBBING FROM 1.1");
                } else {
                    set_hw_status("PLAY START (1.1)");
                }
                g_current_tick = 0;
                g_playing = true;
            }
            return;
        }
        if (d1 == HwConfig::NOTE_PLAY_ALT) {
            if (is_press) {
                if (g_rec_held.load()) {
                    g_recording = true;
                    g_overdub = false;
                    g_playing = true;
                    set_hw_status("PUNCH-IN RECORDING");
                } else if (g_overdub_held.load()) {
                    g_overdub = true;
                    g_recording = false;
                    g_playing = true;
                    set_hw_status("OVERDUBBING");
                } else {
                    bool nxt = !g_playing.load();
                    g_playing = nxt;
                    set_hw_status(nxt ? "PLAYING" : "PAUSED");
                }
            }
            return;
        }

        if (!is_press) return;
        if (d1 <= 0x03 || (d1 >= 0x07 && d1 <= 0x0B) || (d1 >= 0x10 && d1 <= 0x1F) ||
            (d1 >= 0x54 && d1 <= 0x57) || d1 == 0x60 || d1 == 0x61) {
            return;
        }

        int ap = g_last_pad.load();
        if (d1 == HwConfig::BTN_MIDI_MENU) { bool m = !g_midi_menu.load(); g_midi_menu = m; if (m) { g_trim_view = false; g_step_mode = false; } set_hw_status(m ? "MIDI SETUP MENU" : "MAIN SCREEN"); return; }

        if (d1 == HwConfig::BTN_FULL_LEVEL) g_full_level = !g_full_level.load();
        else if (d1 == HwConfig::BTN_NOTE_REPEAT) g_note_repeat = !g_note_repeat.load();
        else if (d1 == HwConfig::BTN_METRONOME) {
            bool nxt = !g_metronome.load();
            g_metronome = nxt;
            set_hw_status(nxt ? "METRONOME: ON" : "METRONOME: OFF");
        } else if (d1 == HwConfig::BTN_TRIM_CHOP) {
            if (g_shift_held.load()) {
                bool nxt = !g_sampler_view.load();
                g_sampler_view = nxt;
                if (nxt) { g_trim_view = false; g_step_mode = false; set_hw_status("SAMPLER: [REC] ARM  [STOP] CHOP"); }
                else { sampler_stop_and_handoff(); }
            } else if (g_sampler_view.load()) {
                sampler_stop_and_handoff();
            } else if (!g_trim_view.load()) { g_trim_view = true; g_step_mode = false; }
            else { auto_chop_pad_to_bank(ap, g_current_bank.load()); g_trim_view = false; set_hw_status("AUTO-CHOPPED -> 16 PADS"); }
        } else if (d1 == HwConfig::BTN_STEP_SEQ) {
            bool next = !g_step_mode.load();
            g_step_mode = next;
            if (next) g_trim_view = false;
        } else if (d1 == HwConfig::BTN_SEQ_PREV) {
            if (g_sampler_view.load()) sampler_cycle_input();
            else switch_sequence((g_cur_seq.load() + NUM_SEQS - 1) % NUM_SEQS);
        } else if (d1 == HwConfig::BTN_SEQ_NEXT) {
            if (g_sampler_view.load()) sampler_toggle_monitor();
            else switch_sequence((g_cur_seq.load() + 1) % NUM_SEQS);
        }
        else if (d1 == HwConfig::BTN_SONG_MODE) g_song_mode = !g_song_mode.load();
        else if (d1 == HwConfig::BTN_SEQ_COPY) {
            int cur = g_cur_seq.load(), nxt = (cur + 1) % NUM_SEQS;
            std::lock_guard<std::mutex> lk(g_seq_mutex);
            g_sequences[nxt] = g_sequences[cur];
            g_cur_seq = nxt;
        } else if (d1 == HwConfig::BTN_BANK_A) g_current_bank = 0;
        else if (d1 == HwConfig::BTN_BANK_B) g_current_bank = 1;
        else if (d1 == HwConfig::BTN_BANK_C) g_current_bank = 2;
        else if (d1 == HwConfig::BTN_BANK_D) g_current_bank = 3;
        else if (d1 == HwConfig::BTN_16_LEVELS) g_16_levels_mode = (g_16_levels_mode.load() + 1) % 3;
        else if (d1 == HwConfig::BTN_BROWSE || d1 == HwConfig::BTN_BROWSE_ALT) g_open_browser_req = true;

            else if (d1 == HwConfig::BTN_ERASE_PAD) {
            std::lock_guard<std::mutex> lk(g_seq_mutex);
            auto& seq = g_sequences[g_cur_seq.load()];
            seq.erase(std::remove_if(seq.begin(), seq.end(), [&](const SeqEvent& e) { return e.pad == ap; }), seq.end());
        }
        else if (d1 == HwConfig::BTN_BAR_PREV || d1 == HwConfig::BTN_BAR_NEXT) {
            int dir = (d1 == HwConfig::BTN_BAR_NEXT) ? 1 : -1;
            int bar_ticks = PPQN * 4;
            int cur_bar = g_current_tick.load() / bar_ticks;
            int nxt_bar = (cur_bar + dir + 2) % 2;
            g_current_tick = nxt_bar * bar_ticks;
            g_step_bar = nxt_bar;
            set_hw_status(nxt_bar == 0 ? "LOCATE: BAR 1.1" : "LOCATE: BAR 2.1");
        }
        else if (d1 == HwConfig::BTN_CURSOR_UP) {
            if (!g_midi_menu.load()) { g_midi_menu = true; g_trim_view = false; g_step_mode = false; }
            g_midi_field = (g_midi_field.load() + 3) % 4;
        }
        else if (d1 == HwConfig::BTN_CURSOR_DOWN) {
            if (!g_midi_menu.load()) { g_midi_menu = true; g_trim_view = false; g_step_mode = false; }
            g_midi_field = (g_midi_field.load() + 1) % 4;
        }
        else if (d1 == HwConfig::BTN_CURSOR_LEFT) {
            if (g_midi_menu.load()) midi_out_adjust_field(-1);
        }
        else if (d1 == HwConfig::BTN_CURSOR_RIGHT) {
            if (g_midi_menu.load()) midi_out_adjust_field(1);
        }
    }
    // Control Change (Transport Buttons, Data Wheel, Q-Link Pots)
    else if (cmd == 0xB0) {
        if (d1 == HwConfig::CC_REC) {
            g_rec_held = (d2 > 0);
            if (d2 > 0) {
                if (g_sampler_view.load()) { sampler_arm_or_rec(); return; }
                bool nxt = !g_recording.load();
                g_recording = nxt;
                if (nxt) g_overdub = false;
                set_hw_status(nxt ? "REC: ARMED" : "REC: OFF");
            }
        } else if (d1 == HwConfig::CC_OVERDUB) {
            g_overdub_held = (d2 > 0);
            if (d2 > 0) {
                bool nxt = !g_overdub.load();
                g_overdub = nxt;
                if (nxt) g_recording = false;
                set_hw_status(nxt ? "OVERDUB: ARMED" : "OVERDUB: OFF");
            }
        } else if (d1 == HwConfig::CC_STOP && d2 > 0) {
            if (g_sampler_view.load()) { sampler_stop_and_handoff(); return; }
            g_playing = false;
            g_recording = false;
            g_overdub = false;
            set_hw_status("STOPPED");
        } else if (d1 == HwConfig::CC_PLAY_START && d2 > 0) {
            if (g_sampler_view.load()) { sampler_force_rec(); return; }
            if (g_rec_held.load()) {
                std::lock_guard<std::mutex> lk(g_seq_mutex);
                g_sequences[g_cur_seq.load()].clear();
                g_recording = true;
                g_overdub = false;
                set_hw_status("CLEARED SEQ -> RECORDING");
            } else if (g_overdub_held.load()) {
                g_overdub = true;
                g_recording = false;
                set_hw_status("OVERDUBBING FROM 1.1");
            } else {
                set_hw_status("PLAY START (1.1)");
            }
            g_current_tick = 0;
            g_playing = true;
        } else if (d1 == HwConfig::CC_PLAY && d2 > 0) {
            if (g_rec_held.load()) {
                g_recording = true;
                g_overdub = false;
                g_playing = true;
                set_hw_status("PUNCH-IN RECORDING");
            } else if (g_overdub_held.load()) {
                g_overdub = true;
                g_recording = false;
                g_playing = true;
                set_hw_status("OVERDUBBING");
            } else {
                bool nxt = !g_playing.load();
                g_playing = nxt;
                set_hw_status(nxt ? "PLAYING" : "PAUSED");
            }

        } else if (d1 == HwConfig::CC_DATA_WHEEL) {
            int delta = (d2 < 64) ? int(d2) : int(d2) - 128;
            if (delta != 0) { if (g_sampler_view.load()) sampler_adjust_threshold(delta); else adjust_cursor_field(delta); }
             } else if ((d1 >= HwConfig::CC_QLINK_TUNE && d1 <= HwConfig::CC_QLINK_RESO) ||
                   d1 == HwConfig::CC_POT_VOLUME || d1 == HwConfig::CC_POT_BPM || d1 == HwConfig::CC_POT_SWING) {
            int delta = (d2 < 64) ? int(d2) : int(d2) - 128;
            if (delta != 0) {
                if (d1 == HwConfig::CC_POT_BPM)        g_bpm = std::clamp(g_bpm.load() + delta, 40, 240);
                else if (d1 == HwConfig::CC_POT_SWING) g_swing = std::clamp(g_swing.load() + delta, 50, 75);
                else if (!g_step_mode.load()) {
                    int pad = g_last_pad.load();
                    if (pad >= 0 && pad < NUM_PADS) {
                    if (d1 == HwConfig::CC_QLINK_TUNE)        g_pads[pad].tune_semitones = std::clamp(g_pads[pad].tune_semitones + delta, -24, 24);
else if (d1 == HwConfig::CC_QLINK_DECAY)  g_pads[pad].decay_pct = std::clamp(g_pads[pad].decay_pct + delta * 2, 5, 100);
else if (d1 == HwConfig::CC_QLINK_CUTOFF) g_pads[pad].cutoff_pct = std::clamp(g_pads[pad].cutoff_pct + delta * 2, 0, 100);
else if (d1 == HwConfig::CC_QLINK_RESO)   g_pads[pad].reso_pct = std::clamp(g_pads[pad].reso_pct + delta * 2, 0, 100);
else if (d1 == HwConfig::CC_POT_VOLUME)   g_pads[pad].volume_pct = std::clamp(g_pads[pad].volume_pct + delta * 2, 0, 100);
 
                    }
                }
            }
        }
    }
}

void usb_hardware_thread() {
  
    load_padmap();
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);

    while (g_running) {
        libusb_context* ctx = nullptr;
        if (libusb_init(&ctx) != 0) { Sleep(500); continue; }

        libusb_device_handle* h = libusb_open_device_with_vid_pid(ctx, HwConfig::USB_VID, HwConfig::USB_PID);
        if (!h) { set_hw_status("USB: WAITING..."); libusb_exit(ctx); Sleep(500); continue; }

        libusb_set_configuration(h, 1);
        libusb_set_auto_detach_kernel_driver(h, 1);
        libusb_claim_interface(h, 0);
        libusb_claim_interface(h, 1);

        mpc_lcd::unlock_screen(h);
        Sleep(60);

        mpc_lcd::Framebuffer fb;
        uint64_t t0 = 0;
        { std::lock_guard<std::mutex> lk(g_usb_tx_mutex); g_usb_handle = h; }
        set_hw_status("USB LIBUSB: ONLINE");

        unsigned char buf[64];
        int act = 0;

        while (g_running) {
            int r = libusb_bulk_transfer(h, HwConfig::USB_EP_MIDI_IN, buf, 64, &act, 2);
            if (r == 0 && act >= 4) {
                for (int k = 0; k + 3 < act; k += 4) {
                    uint8_t c = buf[k] & 15;
                    if (c >= 8 && c <= 11) {
                        handle_hw_midi_msg(buf[k], buf[k + 1], buf[k + 2], buf[k + 3]);
                    }
                }
            } else if (r != LIBUSB_ERROR_TIMEOUT && r != 0) {
                break;
            }

            uint64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count();
            if (now - t0 >= HwConfig::LCD_REFRESH_MS) {
                if (g_bridge_mode) mpc_lcd::render_vmpc_mirror(fb); else mpc_lcd::render_openmpc3000(fb);
                mpc_lcd::flush_dirty_rows(h, fb);
                t0 = now;
            }
        }

        set_hw_status("USB: DISCONNECTED");
        libusb_release_interface(h, 1);
        { std::lock_guard<std::mutex> lk(g_usb_tx_mutex); g_usb_handle = nullptr; }
        libusb_release_interface(h, 0);
        libusb_close(h);
        libusb_exit(ctx);
        Sleep(500);
    }
}
     