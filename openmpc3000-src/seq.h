// C:\OpenMPC3000\src\seq.h
#pragma once
#include <atomic>
#include <cstdint>
#include <mutex>
#include <vector>

constexpr int SAMPLE_RATE    = 44100;
constexpr int PADS_PER_BANK  = 16;
constexpr int NUM_BANKS      = 4;
constexpr int NUM_PADS       = PADS_PER_BANK * NUM_BANKS;
constexpr int NUM_SEQS       = 8;
constexpr int PPQN           = 96;
constexpr int TICKS_PER_LOOP = PPQN * 4 * 2;

constexpr int TC_DIVISIONS[6]     = { 0, 48, 32, 24, 16, 12 };
constexpr const char* TC_NAMES[6] = { "OFF", "1/8", "1/8T", "1/16", "1/16T", "1/32" };

struct SeqEvent {
    int tick = 0;
    int pad = 0;
    uint8_t velocity = 100;
};

extern std::mutex g_seq_mutex;
extern std::vector<SeqEvent> g_sequences[NUM_SEQS];
extern std::atomic<int>  g_cur_seq;
extern std::atomic<bool> g_song_mode;
extern std::atomic<bool> g_note_repeat;
extern std::atomic<bool> g_playing;
extern std::atomic<bool> g_recording;
extern std::atomic<bool> g_overdub;
extern std::atomic<bool> g_metronome;
extern std::atomic<bool> g_step_mode;
extern std::atomic<int>  g_step_bar;
extern std::atomic<int>  g_last_step;
extern std::atomic<int>  g_bpm;
extern std::atomic<int>  g_current_tick;
extern std::atomic<int>  g_current_bank;
extern std::atomic<int>  g_tc_index;
extern std::atomic<int>  g_swing;
extern std::atomic<int>  g_last_pad;
extern std::atomic<int>  g_pad_flash[PADS_PER_BANK];
extern std::atomic<uint8_t> g_pad_held_vel[PADS_PER_BANK];
extern std::atomic<bool> g_running;

void switch_sequence(int next_seq);
int quantize_tick(int raw_tick);
int apply_live_swing(int base_tick);
int step_to_tick(int bar_idx, int step_0_to_15);
bool has_step_event(int pad, int bar_idx, int step_0_to_15);
uint8_t get_step_velocity(int pad, int bar_idx, int step_0_to_15);
void adjust_step_velocity(int pad, int bar_idx, int step_0_to_15, int delta);
void apply_16_level_ramp(int pad, int bar_idx);
void toggle_step_event(int pad, int bar_idx, int step_0_to_15, uint8_t velocity = 115);
 