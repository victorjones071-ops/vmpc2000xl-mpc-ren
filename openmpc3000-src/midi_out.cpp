#include "midi_out.h"
#include "usb_hw.h"
#ifndef _WIN32
#include <alsa/asoundlib.h>
#endif
#include <algorithm>
#include <mutex>

std::atomic<bool> g_midi_menu(false);
std::atomic<int>  g_midi_field(0);
std::atomic<int>  g_midi_dest(3);       // 0=OFF, 1=MPC DIN 1 (Cable 2), 2=MPC DIN 2 (Cable 3), 3=ALSA 14:0
std::atomic<int>  g_midi_channel(10);   // 1..16
std::atomic<int>  g_midi_base_note(36); // 0..112
std::atomic<bool> g_midi_clock_out(true);

#ifndef _WIN32
static snd_seq_t* s_seq = nullptr;
static int s_port = -1;
static int s_connected_client = -1;
static std::mutex s_midi_mtx;
#endif

const char* midi_out_dest_name() {
    int d = g_midi_dest.load();
    if (d == 1) return "MPC DIN 1 (OUT 1)";
    if (d == 2) return "MPC DIN 2 (OUT 2)";
    if (d == 3) return "ALSA LOOP (14:0)";
    return "OFF";
}

void midi_out_apply_dest() {
#ifndef _WIN32
    std::lock_guard<std::mutex> lk(s_midi_mtx);
    if (!s_seq || s_port < 0) return;
    if (s_connected_client >= 0) {
        snd_seq_disconnect_to(s_seq, s_port, s_connected_client, 0);
        s_connected_client = -1;
    }
    if (g_midi_dest.load() == 3 && snd_seq_connect_to(s_seq, s_port, 14, 0) >= 0) {
        s_connected_client = 14;
    }
#endif
}

void midi_out_init() {
#ifndef _WIN32
    if (snd_seq_open(&s_seq, "default", SND_SEQ_OPEN_OUTPUT, 0) < 0) return;
    snd_seq_set_client_name(s_seq, "OpenMPC3000");
    s_port = snd_seq_create_simple_port(s_seq, "MIDI Out",
        SND_SEQ_PORT_CAP_READ | SND_SEQ_PORT_CAP_SUBS_READ,
        SND_SEQ_PORT_TYPE_MIDI_GENERIC | SND_SEQ_PORT_TYPE_APPLICATION);
    midi_out_apply_dest();
#endif
}

void midi_out_shutdown() {
#ifndef _WIN32
    std::lock_guard<std::mutex> lk(s_midi_mtx);
    if (s_seq) {
        snd_seq_close(s_seq);
        s_seq = nullptr;
        s_port = -1;
        s_connected_client = -1;
    }
#endif
}

void midi_out_adjust_field(int delta) {
    int fld = g_midi_field.load();
    if (fld == 0) {
        g_midi_dest = (g_midi_dest.load() + delta + 4) % 4;
        midi_out_apply_dest();
    } else if (fld == 1) {
        g_midi_channel = std::clamp(g_midi_channel.load() + delta, 1, 16);
    } else if (fld == 2) {
        g_midi_base_note = std::clamp(g_midi_base_note.load() + delta, 0, 112);
    } else if (fld == 3) {
        g_midi_clock_out = !g_midi_clock_out.load();
    }
}

void midi_out_send_pad(int pad, uint8_t velocity) {
    int dest = g_midi_dest.load();
    if (dest == 0 || velocity == 0) return;

    uint8_t note = static_cast<uint8_t>(std::clamp(g_midi_base_note.load() + (pad % 16), 0, 127));
    uint8_t ch = static_cast<uint8_t>(std::clamp(g_midi_channel.load() - 1, 0, 15));

    if (dest == 1 || dest == 2) {
        uint8_t cable = (dest == 1) ? 2 : 3;
        usb_hw_send_midi(cable, uint8_t(0x90 | ch), note, velocity);
        usb_hw_send_midi(cable, uint8_t(0x80 | ch), note, 0);
        return;
    }

#ifndef _WIN32
    std::lock_guard<std::mutex> lk(s_midi_mtx);
    if (!s_seq || s_port < 0) return;
    snd_seq_event_t ev;
    snd_seq_ev_clear(&ev);
    snd_seq_ev_set_source(&ev, s_port);
    snd_seq_ev_set_subs(&ev);
    snd_seq_ev_set_direct(&ev);
    snd_seq_ev_set_noteon(&ev, ch, note, velocity);
    snd_seq_event_output_direct(s_seq, &ev);
    snd_seq_ev_set_noteoff(&ev, ch, note, 0);
    snd_seq_event_output_direct(s_seq, &ev);
#endif
}

void midi_out_send_clock() {
    int dest = g_midi_dest.load();
    if (dest == 0 || !g_midi_clock_out.load()) return;

    if (dest == 1 || dest == 2) {
        uint8_t cable = (dest == 1) ? 2 : 3;
        usb_hw_send_midi(cable, 0xF8, 0x00, 0x00);
        return;
    }

#ifndef _WIN32
    std::lock_guard<std::mutex> lk(s_midi_mtx);
    if (!s_seq || s_port < 0) return;
    snd_seq_event_t ev;
    snd_seq_ev_clear(&ev);
    snd_seq_ev_set_source(&ev, s_port);
    snd_seq_ev_set_subs(&ev);
    snd_seq_ev_set_direct(&ev);
    ev.type = SND_SEQ_EVENT_CLOCK;
    snd_seq_event_output_direct(s_seq, &ev);
#endif
}

void midi_out_send_transport(bool start) {
    int dest = g_midi_dest.load();
    if (dest == 0 || !g_midi_clock_out.load()) return;

    if (dest == 1 || dest == 2) {
        uint8_t cable = (dest == 1) ? 2 : 3;
        usb_hw_send_midi(cable, start ? 0xFA : 0xFC, 0x00, 0x00);
        return;
    }

#ifndef _WIN32
    std::lock_guard<std::mutex> lk(s_midi_mtx);
    if (!s_seq || s_port < 0) return;
    snd_seq_event_t ev;
    snd_seq_ev_clear(&ev);
    snd_seq_ev_set_source(&ev, s_port);
    snd_seq_ev_set_subs(&ev);
    snd_seq_ev_set_direct(&ev);
    ev.type = start ? SND_SEQ_EVENT_START : SND_SEQ_EVENT_STOP;
    snd_seq_event_output_direct(s_seq, &ev);
#endif
}

void midi_out_send_bridge_msg(uint8_t status, uint8_t d1, uint8_t d2) {
#ifndef _WIN32
    std::lock_guard<std::mutex> lk(s_midi_mtx);
    if (!s_seq || s_port < 0 || g_midi_dest.load() != 3) return;
    snd_seq_event_t ev;
    snd_seq_ev_clear(&ev);
    snd_seq_ev_set_source(&ev, s_port);
    snd_seq_ev_set_subs(&ev);
    snd_seq_ev_set_direct(&ev);
    uint8_t cmd = status & 0xF0;
    uint8_t ch  = status & 0x0F;
    if (cmd == 0x90)      snd_seq_ev_set_noteon(&ev, ch, d1, d2);
    else if (cmd == 0x80) snd_seq_ev_set_noteoff(&ev, ch, d1, d2);
    else if (cmd == 0xB0) snd_seq_ev_set_controller(&ev, ch, d1, d2);
    else return;
    snd_seq_event_output_direct(s_seq, &ev);
#endif
}
