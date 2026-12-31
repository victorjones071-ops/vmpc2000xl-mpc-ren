#pragma once
#include <atomic>
#include <cstdint>

enum class SamplerState : int {
    IDLE = 0,
    ARMED = 1,
    RECORDING = 2
};

extern std::atomic<bool> g_sampler_view;
extern std::atomic<SamplerState> g_sampler_state;
extern std::atomic<bool> g_sampler_monitor;
extern std::atomic<int> g_sampler_input_mode;
extern std::atomic<int> g_sampler_thresh_pct;
extern std::atomic<float> g_sampler_peak;
extern std::atomic<float> g_sampler_rec_sec;

void sampler_start_thread();
void sampler_arm_or_rec();
void sampler_force_rec();
void sampler_stop_and_handoff();
void sampler_adjust_threshold(int delta);

void sampler_cycle_input();
void sampler_toggle_monitor();
