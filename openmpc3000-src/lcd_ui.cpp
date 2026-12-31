#include "sampler.h"
// C:\OpenMPC3000\src\lcd_ui.cpp
#include "lcd_ui.h"
#include "audio.h"
#include "usb_hw.h"
#include "midi_out.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace mpc_lcd {

static const uint8_t FONT5X7[64][5] = {
    {0x00,0x00,0x00,0x00,0x00},{0x00,0x00,0x5F,0x00,0x00},{0x00,0x07,0x00,0x07,0x00},{0x14,0x7F,0x14,0x7F,0x14},
    {0x24,0x2A,0x7F,0x2A,0x12},{0x23,0x13,0x08,0x64,0x62},{0x36,0x49,0x55,0x22,0x50},{0x00,0x05,0x03,0x00,0x00},
    {0x00,0x1C,0x22,0x41,0x00},{0x00,0x41,0x22,0x1C,0x00},{0x14,0x08,0x3E,0x08,0x14},{0x08,0x08,0x3E,0x08,0x08},
    {0x00,0x50,0x30,0x00,0x00},{0x08,0x08,0x08,0x08,0x08},{0x00,0x60,0x60,0x00,0x00},{0x20,0x10,0x08,0x04,0x02},
    {0x3E,0x51,0x49,0x45,0x3E},{0x00,0x42,0x7F,0x40,0x00},{0x42,0x61,0x51,0x49,0x46},{0x21,0x41,0x45,0x4B,0x31},
    {0x18,0x14,0x12,0x7F,0x10},{0x27,0x45,0x45,0x45,0x39},{0x3C,0x4A,0x49,0x49,0x30},{0x01,0x71,0x09,0x05,0x03},
    {0x36,0x49,0x49,0x49,0x36},{0x06,0x49,0x49,0x29,0x1E},{0x00,0x36,0x36,0x00,0x00},{0x00,0x56,0x36,0x00,0x00},
    {0x08,0x14,0x22,0x41,0x00},{0x14,0x14,0x14,0x14,0x14},{0x00,0x41,0x22,0x14,0x08},{0x02,0x01,0x51,0x09,0x06},
    {0x32,0x49,0x79,0x41,0x3E},{0x7E,0x11,0x11,0x11,0x7E},{0x7F,0x49,0x49,0x49,0x36},{0x3E,0x41,0x41,0x41,0x22},
    {0x7F,0x41,0x41,0x22,0x1C},{0x7F,0x49,0x49,0x49,0x41},{0x7F,0x09,0x09,0x09,0x01},{0x3E,0x41,0x49,0x49,0x7A},
    {0x7F,0x08,0x08,0x08,0x7F},{0x00,0x41,0x7F,0x41,0x00},{0x20,0x40,0x41,0x3F,0x01},{0x7F,0x08,0x14,0x22,0x41},
    {0x7F,0x40,0x40,0x40,0x40},{0x7F,0x02,0x0C,0x02,0x7F},{0x7F,0x04,0x08,0x10,0x7F},{0x3E,0x41,0x41,0x41,0x3E},
    {0x7F,0x09,0x09,0x09,0x06},{0x3E,0x41,0x51,0x21,0x5E},{0x7F,0x09,0x19,0x29,0x46},{0x46,0x49,0x49,0x49,0x31},
    {0x01,0x01,0x7F,0x01,0x01},{0x3F,0x40,0x40,0x40,0x3F},{0x1F,0x20,0x40,0x20,0x1F},{0x3F,0x40,0x38,0x40,0x3F},
    {0x63,0x14,0x08,0x14,0x63},{0x07,0x08,0x70,0x08,0x07},{0x61,0x51,0x49,0x45,0x43},{0x00,0x7F,0x41,0x41,0x00},
    {0x02,0x04,0x08,0x10,0x20},{0x00,0x41,0x41,0x7F,0x00},{0x04,0x02,0x01,0x02,0x04},{0x40,0x40,0x40,0x40,0x40}
};

void Framebuffer::clear() { std::memset(px, 0, sizeof(px)); }

void Framebuffer::set(int x, int y, uint8_t v) {
    if (x >= 0 && x < HwConfig::LCD_WIDTH && y >= 0 && y < HwConfig::LCD_HEIGHT) px[y][x] = v;
}

void Framebuffer::fill_rect(int x0, int y0, int x1, int y1, uint8_t v) {
    for (int y = std::max(0, y0); y <= std::min(HwConfig::LCD_HEIGHT - 1, y1); ++y)
        for (int x = std::max(0, x0); x <= std::min(HwConfig::LCD_WIDTH - 1, x1); ++x)
            px[y][x] = v;
}

void Framebuffer::draw_rect(int x0, int y0, int x1, int y1, uint8_t v) {
    for (int x = x0; x <= x1; ++x) { set(x, y0, v); set(x, y1, v); }
    for (int y = y0; y <= y1; ++y) { set(x0, y, v); set(x1, y, v); }
}

void Framebuffer::draw_text(int x, int y, const char* s, bool invert) {
    for (; *s; ++s, x += 6) {
        char c = *s;
        if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
        int idx = (c >= 32 && c <= 95) ? (c - 32) : 0;
        if (invert) fill_rect(x - 1, y - 1, x + 5, y + 7, 1);
        for (int col = 0; col < 5; ++col) {
            uint8_t bits = FONT5X7[idx][col];
            for (int row = 0; row < 7; ++row) {
                if (bits & (1 << row)) set(x + col, y + row, invert ? 0 : 1);
            }
        }
    }
}

void send_sysex_usb(libusb_device_handle* h, const uint8_t* sysex, int len) {
    uint8_t pkts[600];
    int out = 0;
    for (int i = 0; i < len; i += 3) {
        int rem = len - i;
        pkts[out++] = (rem > 3) ? 0x04 : uint8_t(0x04 + rem);
        pkts[out++] = sysex[i];
        pkts[out++] = (rem > 1) ? sysex[i + 1] : 0x00;
        pkts[out++] = (rem > 2) ? sysex[i + 2] : 0x00;
    }
    int actual = 0;
    libusb_bulk_transfer(h, HwConfig::USB_EP_LCD_OUT, pkts, out, &actual, 20);
}

void unlock_screen(libusb_device_handle* h) {
    const uint8_t cmd[] = { 0xF0, 0x47, 0x7F, 0x7F, 0x62, 0x00, 0x01, 0x61, 0xF7 };
    send_sysex_usb(h, cmd, sizeof(cmd));
}

void flush_dirty_rows(libusb_device_handle* h, Framebuffer& fb) {
    uint8_t msg[134] = { 0xF0, 0x47, 0x7F, 0x7F, 0x04, 0x00, 0x7E, 0x02, 0x68, 0x00, 0x00, 0x00, 0x00 };
    msg[133] = 0xF7;
    for (int y = 0; y < HwConfig::LCD_HEIGHT; ++y) {
        if (!fb.force_full && std::memcmp(fb.px[y], fb.prev[y], HwConfig::LCD_WIDTH) == 0) continue;
        msg[12] = uint8_t(y);
        for (int x = 0; x < HwConfig::LCD_WIDTH; x += 3) {
            uint8_t b = 0;
            if (fb.px[y][x])     b |= 0x30;
            if (fb.px[y][x + 1]) b |= 0x0C;
            if (fb.px[y][x + 2]) b |= 0x03;
            msg[13 + (x / 3)] = b;
        }
        send_sysex_usb(h, msg, 134);
        std::memcpy(fb.prev[y], fb.px[y], HwConfig::LCD_WIDTH);
    }
    fb.force_full = false;
}
void render_openmpc3000(Framebuffer& fb) {
    fb.clear();
    const char* BNK[4] = { "A", "B", "C", "D" };
    const char* TC_NAMES[6] = { "OFF", "1/8", "1/8T", "1/16", "1/16T", "1/32" };

    int ap = std::clamp(g_last_pad.load(), 0, NUM_PADS - 1);
    int bnk = std::clamp(g_current_bank.load(), 0, 3);
    int seq = g_cur_seq.load() + 1;
    int fld = g_cursor_field.load();
    int tk = g_current_tick.load();
    int bar = (tk / (PPQN * 4)) + 1;
    int beat = ((tk / PPQN) % 4) + 1;

    fb.fill_rect(0, 0, HwConfig::LCD_WIDTH - 1, 11, 1);
    char hdr[64];
    std::snprintf(hdr, sizeof(hdr), "OPENMPC 3000  SEQ:%02d %s  BAR %d.%d  BNK:%s",
                  seq, g_song_mode.load() ? "[SONG]" : "[LOOP]", bar, beat, BNK[bnk]);
    fb.draw_text(4, 2, hdr, true);

    char pad_line[64];
    std::snprintf(pad_line, sizeof(pad_line), "PAD %s%02d: %-14s %s%s",
                  BNK[ap / 16], (ap % 16) + 1, g_pads[ap].name.c_str(),
                  g_playing.load() ? "[PLAY]" : "[STOP]",
                  g_recording.load() ? "[REC]" : (g_overdub.load() ? "[OVD]" : ""));
    fb.draw_text(4, 15, pad_line, false);
    fb.draw_rect(0, 25, HwConfig::LCD_WIDTH - 1, 25, 1);

    if (g_sampler_view.load()) {
        SamplerState sst = g_sampler_state.load();
        const char* st_txt = (sst == SamplerState::RECORDING) ? "RECORDING" :
                             (sst == SamplerState::ARMED)     ? "ARMED"     : "IDLE";
        char s_hdr[64];
        std::snprintf(s_hdr, sizeof(s_hdr), "LIVE SAMPLER [%s]  TIME: %.1fs", st_txt, g_sampler_rec_sec.load());
        fb.draw_text(4, 29, s_hdr, sst == SamplerState::RECORDING);

        fb.draw_rect(4, 42, 355, 58, 1);
        int vu_w = std::min(348, static_cast<int>(g_sampler_peak.load() * 348.0f));
        if (vu_w > 0) fb.fill_rect(6, 44, 6 + vu_w, 56, 1);
        int thr_x = 6 + (g_sampler_thresh_pct.load() * 348) / 100;
        for (int y = 40; y <= 60; ++y) fb.set(thr_x, y, 1);

        const char* in_lbl[3] = { "L+R", "L  ", "R  " };
        char s_bot[80];
        std::snprintf(s_bot, sizeof(s_bot), "[F1] IN:%s | THR:%2d%% (WHEEL) | [REC] ARM [STOP] CHOP",
                      in_lbl[g_sampler_input_mode.load() % 3], g_sampler_thresh_pct.load());
        fb.draw_text(4, 66, s_bot, false);
    } else if (g_trim_view.load()) {
        fb.draw_text(4, 29, "SAMPLE EDIT / TRIM  [EDIT AGAIN = AUTO-CHOP 16]", false);
        fb.draw_rect(4, 40, HwConfig::LCD_WIDTH - 5, 81, 1);
        const auto& smp = g_pads[ap].samples;
        if (!smp.empty()) {
            int sx0 = 6 + (g_pads[ap].start_pct * 348) / 100;
            int sx1 = 6 + (g_pads[ap].end_pct * 348) / 100;
            for (int x = 0; x < 348; ++x) {
                size_t idx = (size_t(x) * smp.size()) / 348;
                int amp = std::min(19, int(std::abs(smp[idx]) * 19.0f));
                for (int dy = -amp; dy <= amp; ++dy) fb.set(6 + x, 60 + dy, 1);
            }
            for (int y = 41; y <= 80; ++y) { fb.set(sx0, y, 1); fb.set(sx1, y, 1); }
        }
    } else if (g_step_mode.load()) {
        int sb = g_step_bar.load();
        char st_hdr[64];
        std::snprintf(st_hdr, sizeof(st_hdr), "STEP SEQ MATRIX - BAR %d/2", sb + 1);
        fb.draw_text(4, 28, st_hdr, false);
        int base = (ap / 8) * 8;
        for (int r = 0; r < 8; ++r) {
            int pi = base + r, y = 38 + r * 6;
            if (pi == ap) fb.fill_rect(2, y, 36, y + 4, 1);
            for (int s = 0; s < 16; ++s) {
                int x = 42 + s * 19;
                uint8_t v = get_step_velocity(pi, sb, s);
                if (v > 0) fb.fill_rect(x, y, x + 15, y + 4, 1);
                else fb.draw_rect(x, y, x + 15, y + 4, 1);
            }
        }
    } else {
        char f_str[10][16];
        std::snprintf(f_str[0], 16, "BPM:%3d", g_bpm.load());
        std::snprintf(f_str[1], 16, "TC:%-5s", TC_NAMES[std::clamp(g_tc_index.load(), 0, 5)]);
        std::snprintf(f_str[2], 16, "SWG:%2d%%", g_swing.load());
        std::snprintf(f_str[3], 16, "VOL:%3d", g_pads[ap].volume_pct);
        std::snprintf(f_str[4], 16, "PAN:%+3d", g_pads[ap].pan);
        std::snprintf(f_str[5], 16, "TUN:%+3d", g_pads[ap].tune_semitones);
        std::snprintf(f_str[6], 16, "DEC:%3d", g_pads[ap].decay_pct);
        std::snprintf(f_str[7], 16, "CUT:%3d", g_pads[ap].cutoff_pct);
        std::snprintf(f_str[8], 16, "RES:%3d", g_pads[ap].reso_pct);
        std::snprintf(f_str[9], 16, "MG :%s", g_pads[ap].mute_group ? std::to_string(g_pads[ap].mute_group).c_str() : "OFF");

        for (int i = 0; i < 10; ++i) {
            int col = i % 5, row = i / 5;
            int x = 4 + col * 71, y = 32 + row * 22;
            bool sel = (fld == i);
            if (sel) fb.fill_rect(x - 2, y - 2, x + 66, y + 14, 1);
            else     fb.draw_rect(x - 2, y - 2, x + 66, y + 14, 1);
            fb.draw_text(x + 2, y + 3, f_str[i], sel);
        }
    }

    std::string st;
    { std::lock_guard<std::mutex> lk(g_hw_mutex); st = g_hw_status; }
    fb.draw_rect(0, 84, HwConfig::LCD_WIDTH - 1, 84, 1);
    fb.draw_text(4, 87, st.c_str(), false);
}


#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>
void render_vmpc_mirror(Framebuffer& fb) {
    fb.clear();
    fb.draw_rect(54, 16, 56 + 248 + 1, 18 + 60 + 1, 1);
    int fd = shm_open("/vmpc_lcd_248x60", O_RDONLY, 0666);
    if (fd < 0) {
        fb.draw_text(78, 44, "WAITING FOR VMPC2000XL LCD...", false);
        return;
    }
    uint8_t* buf = (uint8_t*)mmap(nullptr, 248 * 60, PROT_READ, MAP_SHARED, fd, 0);
    if (buf != MAP_FAILED) {
        for (int y = 0; y < 60; ++y)
            for (int x = 0; x < 248; ++x)
                fb.set(56 + x, 18 + y, buf[y * 248 + x] ? 1 : 0);
        munmap(buf, 248 * 60);
    }
    close(fd);
}

} // namespace mpc_lcd
 