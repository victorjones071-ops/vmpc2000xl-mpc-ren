// C:\OpenMPC3000\src\config.h
// LOCKED HARDWARE CONFIGURATION - DO NOT MODIFY WITHOUT EXPLICIT PERMISSION
#pragma once
#include <cstdint>

namespace HwConfig {
    // USB Device (Akai MPC Studio / Controller)
    constexpr uint16_t USB_VID        = 0x09E8;
    constexpr uint16_t USB_PID        = 0x007F;
    constexpr uint8_t  USB_EP_MIDI_IN = 0x82;
    constexpr int      LCD_REFRESH_MS = 35;
    constexpr uint8_t  USB_EP_LCD_OUT = 0x01;
    constexpr int      LCD_WIDTH      = 360;
    constexpr int      LCD_HEIGHT     = 96;

  
    // Transport Controls (MIDI CC 0xB0)
    constexpr uint8_t CC_PLAY_START   = 0x71;
    constexpr uint8_t CC_OVERDUB      = 0x72;
    constexpr uint8_t CC_STOP         = 0x75;
    constexpr uint8_t CC_PLAY         = 0x76;
    constexpr uint8_t CC_REC          = 0x77;

    
    // Transport Fallback Notes (MIDI Note 0x90) - MPC Renaissance Raw USB
    constexpr uint8_t NOTE_REC_ALT        = 0x49;
    constexpr uint8_t NOTE_OVERDUB_ALT    = 0x50;
    constexpr uint8_t NOTE_STOP_ALT       = 0x51;
    constexpr uint8_t NOTE_PLAY_ALT       = 0x52;
    constexpr uint8_t NOTE_PLAY_START_ALT = 0x53;



    // Data Wheel / Encoder (MIDI CC 0xB0)
    constexpr uint8_t CC_DATA_WHEEL   = 0x64;

    // Q-Link & Master Pots (MIDI CC 0xB0)
    constexpr uint8_t CC_QLINK_TUNE   = 0x10;
    constexpr uint8_t CC_QLINK_DECAY  = 0x11;
    constexpr uint8_t CC_QLINK_CUTOFF = 0x12;
    constexpr uint8_t CC_QLINK_RESO   = 0x13;
    constexpr uint8_t CC_POT_VOLUME   = 0x17;
    constexpr uint8_t CC_POT_BPM      = 0x1C;
    constexpr uint8_t CC_POT_SWING    = 0x1D;

    // Function & Navigation Buttons (MIDI Note 0x90)
    constexpr uint8_t BTN_TRIM_CHOP   = 0x06;
    constexpr uint8_t BTN_SEQ_PREV    = 0x0C;
    constexpr uint8_t BTN_SEQ_NEXT    = 0x0D;
    constexpr uint8_t BTN_SONG_MODE   = 0x0E;
    constexpr uint8_t BTN_SEQ_COPY    = 0x0F;
    constexpr uint8_t BTN_NOTE_REPEAT = 0x21;
    constexpr uint8_t BTN_MIDI_MENU   = 0x22;
    constexpr uint8_t BTN_16_LEVELS   = 0x28;
    constexpr uint8_t BTN_BANK_A      = 0x23;
    constexpr uint8_t BTN_BANK_B      = 0x24;
    constexpr uint8_t BTN_BANK_C      = 0x25;
    constexpr uint8_t BTN_BANK_D      = 0x26;
    constexpr uint8_t BTN_FULL_LEVEL  = 0x27;
    constexpr uint8_t BTN_BROWSE_ALT  = 0x32;
    constexpr uint8_t BTN_STEP_SEQ    = 0x29;
    constexpr uint8_t BTN_ERASE_PAD   = 0x2A;
    constexpr uint8_t BTN_BROWSE      = 0x32;
    constexpr uint8_t BTN_CURSOR_UP   = 0x38;
    constexpr uint8_t BTN_CURSOR_DOWN = 0x39;
    constexpr uint8_t BTN_CURSOR_LEFT = 0x41;
    constexpr uint8_t BTN_CURSOR_RIGHT= 0x42;
    constexpr uint8_t BTN_PLUS        = 0xFF;
    constexpr uint8_t BTN_MINUS       = 0xFE;
    constexpr uint8_t BTN_METRONOME   = 0x46;
    constexpr uint8_t BTN_BAR_PREV    = 0x47;
    constexpr uint8_t BTN_BAR_NEXT    = 0x48;
}
 
   