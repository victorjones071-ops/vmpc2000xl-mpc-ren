// C:\OpenMPC3000\src\lcd_ui.h
#pragma once
#include <libusb.h>
#include <cstdint>
#include "config.h"

namespace mpc_lcd {

struct Framebuffer {
    uint8_t px[HwConfig::LCD_HEIGHT][HwConfig::LCD_WIDTH]{};
    uint8_t prev[HwConfig::LCD_HEIGHT][HwConfig::LCD_WIDTH]{};
    bool force_full = true;

    void clear();
    void set(int x, int y, uint8_t v = 1);
    void fill_rect(int x0, int y0, int x1, int y1, uint8_t v = 1);
    void draw_rect(int x0, int y0, int x1, int y1, uint8_t v = 1);
    void draw_text(int x, int y, const char* s, bool invert = false);
};

void send_sysex_usb(libusb_device_handle* h, const uint8_t* sysex, int len);
void unlock_screen(libusb_device_handle* h);
void flush_dirty_rows(libusb_device_handle* h, Framebuffer& fb);
void render_openmpc3000(Framebuffer& fb);
void render_vmpc_mirror(Framebuffer& fb);

} // namespace mpc_lcd 
 
