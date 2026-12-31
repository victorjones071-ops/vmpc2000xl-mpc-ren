#pragma once
#include <atomic>
#include <cstdint>

extern std::atomic<bool> g_midi_menu;
extern std::atomic<int>  g_midi_field;     // 0=DEST, 1=CH, 2=BASE_NOTE, 3=CLOCK_SYNC
extern std::atomic<int>  g_midi_dest;      // 0=OFF, 1=MPC REN DIN (16:0), 2=MIDI THROUGH (14:0)
extern std::atomic<int>  g_midi_channel;   // 1..16 (default 10 for drums, or 1..16)
extern std::atomic<int>  g_midi_base_note; // 0..112 (default 36 = C1)
extern std::atomic<bool> g_midi_clock_out; // 24 PPQN Clock + Start/Stop

void midi_out_init();
void midi_out_shutdown();
void midi_out_apply_dest();
void midi_out_adjust_field(int delta);
void midi_out_send_pad(int pad, uint8_t velocity);
void midi_out_send_clock();
void midi_out_send_transport(bool start);
const char* midi_out_dest_name();

void midi_out_send_bridge_msg(uint8_t status, uint8_t d1, uint8_t d2);
