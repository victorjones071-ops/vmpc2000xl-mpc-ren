# Akai MPC Renaissance + VMPC2000XL Hardware Cheat Sheet

## 1. Screen Shortcuts (Hold `SHIFT` + Button)
*(Without `SHIFT` held, these buttons type digits `0–9` on numeric fields)*

| MPC Renaissance Button | Hardware Hex | VMPC2000XL Screen / Action |
|---|---|---|
| **`SHIFT` + `SONG`** | `0x31` + `0x6A` | **1 — SONG** Mode |
| **`SHIFT` + `MISC`** | `0x31` + `0x6B` | **2 — MISC** |
| **`SHIFT` + `LOAD`** | `0x31` + `0x6C` | **3 — LOAD** (Disk / Sounds / Programs) |
| **`SHIFT` + `SAMPLE`** | `0x31` + `0x67` | **4 — SAMPLE** (Record Audio) |
| **`SHIFT` + `TRIM`** | `0x31` + `0x68` | **5 — TRIM** (Chop & Edit Samples) |
| **`SHIFT` + `PROGRAM`** | `0x31` + `0x69` | **6 — PROGRAM** (Pad Params & Velocity) |
| **`SHIFT` + `MIXER`** | `0x31` + `0x64` | **7 — MIXER** (Level, Pan, FX) |
| **`SHIFT` + `OTHER`** | `0x31` + `0x65` | **8 — OTHER** |
| **`SHIFT` + `MIDI/SYNC`** | `0x31` + `0x66` | **9 — MIDI / SYNC** |
| **`SHIFT` + `VMPC`** | `0x31` + `0x6D` | **0 — VMPC** (Settings & MIDI Presets) |
| **`ENTER / SAVE`** | `0x6F` | **ENTER / SAVE** |
| **`SHIFT`** | `0x31` / `0x6E` | **SHIFT** Modifier |

## 2. Transport Controls & Physical Hardware LEDs

| MPC Renaissance Control | Hardware Hex | VMPC2000XL Action & LED Status |
|---|---|---|
| **`PLAY`** | `0x52` / `0x76` | Play / Pause (**Lights `PLAY` LED `0x52`**) |
| **`PLAY START`** | `0x53` / `0x71` | Play from Bar 1.1 (**Lights `PLAY` LED `0x52`**) |
| **`STOP`** | `0x51` / `0x75` | Stop (**Turns off `PLAY`, `REC`, `OVERDUB` LEDs**) |
| **`REC`** | `0x49` / `0x77` | Arm Record (**Lights `REC` LED `0x49`**) |
| **`OVERDUB`** | `0x50` / `0x72` | Arm Overdub (**Lights `OVERDUB` LED `0x50`**) |

## 3. Navigation & LCD Soft Keys

| MPC Renaissance Control | Hardware Hex | VMPC2000XL Action |
|---|---|---|
| **`MAIN`** | `0x34` | Jump to **MAIN SCREEN** |
| **`OPEN WINDOW`** | `0x33` | **OPEN WINDOW** (Popup Menus) |
| **`F1` – `F6`** | `0x0C`–`0x0F`, `0x21`, `0x22` | LCD Soft Keys **`F1` – `F6`** |
| **`CURSOR ▲ ▼ ◄ ►`** | `0x38`, `0x39`, `0x41`, `0x42` | Move LCD Cursor |
| **`DATA WHEEL`** | `CC 0x64` | Adjust Selected Value / Scroll Lists |

## 4. Pads, Banks & Performance Controls

| MPC Renaissance Control | Hardware Hex | VMPC2000XL Action |
|---|---|---|
| **Pads 1 – 16** | Ch 10 Notes `36–51` | Trigger Pads `A01–A16` (Banks `A–D`) |
| **`BANK A` – `BANK D`** | `0x23` – `0x26` | Select Pad Banks `A`, `B`, `C`, `D` |
| **`FULL LEVEL`** | `0x27` | Toggle **FULL LEVEL** (127 Velocity) |
| **`16 LEVELS`** | `0x28` | Toggle **16 LEVELS** |
| **`TAP TEMPO`** | `0x35` | **TAP TEMPO** / Note Repeat |
| **`ERASE`** | `0x09` | **ERASE** |
| **`TRACK MUTE`** | `0x2B` | **TRACK MUTE** Screen |
| **`AFTER / ASSIGN`** | `0x71` -> `CC 0x7B` | Toggle **AFTER** (Note Variation Aftertouch) |
| **Q-Link Knobs 1 – 4** | `CC 0x10` – `0x13` | Smooth `0–127` **Note Variation Slider** |

## 5. System Files & Launchers
- **Desktop App Icon:** `~/Desktop/start-mpc2000xl.sh`
- **Hardware Bridge:** `~/OpenMPC3000/OpenMPC3000 --bridge`
- **VMPC2000XL Binary:** `~/vmpc-juce/build/vmpc2000xl_artefacts/Release/Standalone/VMPC2000XL`
- **MIDI Preset File:** `~/Documents/VMPC2000XL/MidiControlPresets/MPC_Renaissance.json`
