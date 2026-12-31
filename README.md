# vmpc2000xl-mpc-ren

**Akai MPC Renaissance Hardware Bridge & Live LCD Mirror for VMPC2000XL on Linux**

`vmpc2000xl-mpc-ren` turns an **Akai MPC Renaissance** (`VID 0x09E8`, `PID 0x007F`) into a dedicated hardware controller for **VMPC2000XL** on Ubuntu/Linux—streaming the live `248x60` VMPC2000XL display onto the Renaissance's `360x96` backlit LCD while lighting up the physical transport buttons and mapping the full faceplate.

---

## Credits & Acknowledgments
- **VMPC2000XL (`vmpc-juce`) by Izmar:** Huge thanks to [Izmar](https://github.com) for creating and maintaining the open-source Akai MPC2000XL emulator (`VMPC2000XL`) and its v3 MIDI Control Preset system.
- **Akai MPC Renaissance USB / LCD Driver (`OpenMPC3000`) by Ozzy:** Huge thanks to **Ozzy** for reverse-engineering and building the `libusb-1.0` USB-MIDI + `360x96` LCD protocol driver for the Akai MPC Renaissance that powers the `--bridge` mode and hardware LED feedback in this project.

---

## Key Features
- **Live Hardware LCD Mirror (`vmpc-juce-patch/vmpc_lcd_shm.patch`):** Captures the `248x60` VMPC2000XL LCD framebuffer over POSIX shared memory (`/vmpc_lcd_shm`) and renders it live onto the MPC Renaissance's `360x96` display via `libusb-1.0`.
- **Silent USB-to-ALSA Hardware Bridge (`openmpc3000-src/` with `--bridge`):**
  - **16 Velocity Pads + 4 Banks (`A–D`):** Full pad triggering on MIDI Channel 10 (`Notes 36–51`).
  - **Physical Transport LED Feedback:** Lights up the real backlit **`PLAY` (`0x52`)**, **`REC` (`0x49`)**, and **`OVERDUB` (`0x50`)** buttons in sync with playback and recording state.
  - **Smoothed Q-Link Note Variation Control:** Converts relative Q-Link 1–4 encoders (`CC 0x10–0x13`) into a smooth `0–127` Note Variation slider sweep.
  - **Dedicated `SHIFT` Screen Shortcuts:** Hold `SHIFT` (`0x31` / `0x6E`) + faceplate keys (`0x64`–`0x6F`) to jump directly to **MIXER**, **SAMPLE**, **TRIM**, **PROGRAM**, **LOAD**, **SONG**, **MISC**, **MIDI/SYNC**, **VMPC**, and **ENTER/SAVE** (or type `0–9` when `SHIFT` is released).
  - **Full Faceplate Mapping:** Includes `MAIN`, `F1–F6`, `OPEN WINDOW`, `TAP TEMPO`, `ERASE`, `TRACK MUTE`, `AFTER / ASSIGN`, Cursor keys, and Data Wheel.
- **Complete Reference (`CHEATSHEET.md`):** Full table of every mapped button, hex code, hardware LED ID, and shortcut.

---

## VMPC2000XL Folder Structure & Setup (Linux)

Make sure your `VMPC2000XL` user directories are set up with the exact folder layout expected by `VMPC2000XL` on Linux:

```text
~/Documents/VMPC2000XL/
├── MidiControlPresets/
│   └── MPC_Renaissance.json      <-- Copy presets/MPC_Renaissance.json here
├── Recordings/                   <-- Recorded WAV audio from VMPC2000XL
└── Volumes/
    └── MPC2000XL/                <-- Place your .PGM, .WAV, .SND, and .ALL sample folders here
```

### Step-by-Step Installation
1. **Create the `VMPC2000XL` folders and install the preset:**
   ```bash
   mkdir -p ~/Documents/VMPC2000XL/MidiControlPresets \
            ~/Documents/VMPC2000XL/Recordings \
            ~/Documents/VMPC2000XL/Volumes/MPC2000XL
   cp presets/MPC_Renaissance.json ~/Documents/VMPC2000XL/MidiControlPresets/
   ```

2. **Build the `OpenMPC3000` hardware bridge (`--bridge`):**
   ```bash
   sudo apt install -y build-essential libusb-1.0-0-dev libasound2-dev libsdl2-dev libsdl2-ttf-dev
   g++ -O1 -std=c++17 openmpc3000-src/*.cpp -Iopenmpc3000-src \
       \$(pkg-config --cflags --libs libusb-1.0 alsa sdl2 SDL2_ttf) \
       -lpthread -lrt -o ~/OpenMPC3000/OpenMPC3000
   ```

3. **Apply the LCD shared-memory patch to `vmpc-juce` and build `VMPC2000XL`:**
   ```bash
   cd ~/vmpc-juce
   git apply ~/mpc-renaissance-vmpc2000xl-bridge/vmpc-juce-patch/vmpc_lcd_shm.patch
   cmake -B build -DCMAKE_BUILD_TYPE=Release
   cmake --build build --target VMPC2000XL -j\$(nproc)
   ```

4. **Configure MIDI in `VMPC2000XL`:**
   - Open `VMPC2000XL` (via `scripts/start-mpc2000xl.sh`).
   - Click the bottom-right **Audio/MIDI Settings** speaker icon and ensure **ONLY `Midi Through Port-0`** is checked under **Active MIDI Inputs** (uncheck `MPC Renaissance` so raw hardware messages do not double-trigger).
   - Press **`SHIFT` + `VMPC` (`0`)** -> **`F5` (`MIDI`)** -> **`OPEN WINDOW`** -> select **`MPC Renaissance`** -> press **`F5` (`LOAD`)**.
