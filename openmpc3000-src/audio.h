// C:\OpenMPC3000\src\audio.h
#pragma once
#include "sample_io.h"

float apply_svf_lowpass(Voice& v, float in, int cutoff_pct, int reso_pct);
void init_default_mpc_kit();
void audio_sequencer_thread();
 