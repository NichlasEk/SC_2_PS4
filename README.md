# StarCraft & StarCraft: Brood War — PS4 Static Recompilation (`SC_2_PS4`)

A **static x86-32 → C99 recompilation** bringing **StarCraft (1998)** and **StarCraft: Brood War (v1.04)** natively to **PlayStation 4 (OpenOrbis / GoldHEN)** and **Linux (SDL2/OpenGL)** — complete with a **zero-copyright EutherPort PS4 Installer** that builds the game directly in your web browser from your own legal CD images (`.iso` / `.bin`) or PC installation!

![StarCraft: Brood War PS4 Banner](assets/pic1_bw.png)

> **Zero Copyrighted Content:** This repository and its public EutherPort Installer `.pkg` contain **0 bytes** of copyrighted game code, binaries, or assets. You supply your own legal **StarCraft** and **StarCraft: Brood War** CD images (`.iso` / `.bin`) or PC installation.

---

## Highlights

- **Both StarCraft Original & Brood War in one PS4 app** (`STCR00001`): Play all 3 Original campaigns (*Terran / Zerg / Protoss*) and all 3 Brood War expansion campaigns (*Protoss / Terran / Zerg*), skirmish, cinematics, music, and saves.
- **Native PS4 Performance**:
  - **1080p triple-buffered `sceVideoOut`** display (4:3 pillarboxed or 16:9 widescreen toggle).
  - **48 kHz `SceAudioOut`** audio mixer (DirectSound + Smacker FMV audio).
  - **512 MB cached `ORBIS_KERNEL_WB_ONION`** direct memory arena with 64 KB-aligned Win32 `VirtualAlloc` (matching `storm.dll`'s `SMem` heap allocator).
- **Console-Friendly DualShock 4 RTS Controls**:
  - Smooth analog cursor + **L2 Precision Mode**, box selection, right-click move/attack, right-stick / D-Pad camera panning.
  - **Single-click `L3` Virtual Keyboard** for naming profiles, save games, and typing cheat codes.
  - **`L3 + R3` StarCraft PS4 Menu**: toggle 4:3 ↔ 16:9, cursor speed, quick-type profile name, and built-in classic cheats.
- **Zero-Copyright EutherPort Installer (`EPRT00002`)**:
  - **Direct `.iso` / raw `.bin` CD extraction in the browser** — supports both 2048-byte ISO9660 and 2352-byte Mode1/Mode2 `.bin` images! **No Windows PC or Wine required.**
  - **Bilingual Web UI (Svenska & English)** with original tracker music (*"Koprulu Overdrive"* `.mod` on PS4 + `.ogg` with live Web Audio FFT equalizer in the browser).
  - **Local WASM Toolchain**: pure-Python x86-32 lifter (`python.wasm`), parallel `wasm-clang` compilation with IndexedDB caching, `wasm-ld` + `create-fself.wasm`, and hardware AES-NI XTS PKG assembly on PS4.

---

## Screenshots

### Gameplay & Menus (Static Recompilation)
| Title Screen | Main Menu |
| :---: | :---: |
| ![Brood War Title Screen](docs/screenshots/broodwar-title.png) | ![Brood War Main Menu](docs/screenshots/broodwar-menu.png) |
| **Protoss Mission Briefing** | **In-Game Gameplay (Zeratul)** |
| ![Brood War Protoss Briefing](docs/screenshots/broodwar-briefing.png) | ![Brood War Gameplay](docs/screenshots/broodwar-gameplay.png) |

### EutherPort PS4 Installer (running in `shadPS4`)
![EutherPort PS4 Cracktro Installer in shadPS4](docs/screenshots/shadps4-installer.png)

### EutherPort Browser Installer (Direct `.ISO`/`.BIN` + SV/EN + FFT Equalizer)
![EutherPort Brood War Web Installer](docs/screenshots/eutherport-web.png)

---

## Quick Install on PS4 (EutherPort — Recommended)

1. **Download the clean EutherPort Installer `.pkg`** from [**GitHub Releases**](https://github.com/NichlasEk/SC_2_PS4/releases/latest):
   - `IV0000-EPRT00002_00-SCBWINSTALLER001.pkg` (~38 MB, 0 bytes copyrighted game data).
2. Install it on your PS4 via **GoldHEN Package Installer** and launch **EutherPort Brood War Installer** (`EPRT00002`).
3. On a PC/Mac/Linux machine on the same network, open **`http://eutherport.local`** (or the LAN IP / QR code shown on your TV) in **Firefox or Chrome**.
4. Click **Choose CD Images (`.ISO` / `.BIN`)** and select your legal **StarCraft CD** and **Brood War CD** images (either together or one at a time) — or pick an unpacked PC install folder / `.zip`.
5. Wait ~30–60 seconds while your browser extracts, verifies, lifts, compiles, and links `eboot.bin` locally, transfers game data to `/data/starcraft/`, and assembles `/data/pkg/EutherPort-BroodWar.pkg` on your PS4.
6. Open **GoldHEN Package Installer** on your PS4, install **`EutherPort-BroodWar.pkg`**, and play!

*(Svenska: Installera `IV0000-EPRT00002_00-SCBWINSTALLER001.pkg` via GoldHEN, öppna `http://eutherport.local` i Firefox/Chrome, välj dina lagliga StarCraft- och Brood War-skivor i `.iso`/`.bin`-format — inget Windows behövs! — och installera sedan det färdiga `/data/pkg/EutherPort-BroodWar.pkg`.)*

---

## DualShock 4 Controls

| Input | Action |
| :--- | :--- |
| **Left Stick** | Move cursor |
| **Hold `L2`** | Precision slow cursor mode |
| **Cross (`X`)** | Left click / Hold & drag for box selection |
| **Circle (`O`)** | Right click (Move / Attack / Harvest) |
| **Right Stick / D-Pad** | Pan map camera (Arrow keys) |
| **Square (`[]`)** | Attack-move (`A`) |
| **Triangle (`/\`)** | Stop (`S`) |
| **`L1` / `R1`** | `Shift` (queue/multi-select) / `Ctrl` (select same type) |
| **`OPTIONS`** | `Esc` / Menu |
| **`L3` (click)** | Open / close **Virtual Keyboard** |
| **`L3 + R3`** | Open **StarCraft PS4 Menu** (4:3/16:9, cursor speed, quick-name, cheats) |

---

## Technical Architecture

All 4 original Brood War v1.04 x86-32 PE binaries are statically lifted into portable C99 (`6,059` functions, `373,520` instructions, `427` switch tables):

| Binary | Relocated Base | Role |
| :--- | :--- | :--- |
| `StarCraft.exe` | `0x00400000` | Game engine, campaign/UI, AI, rendering |
| `storm.dll` | `0x01000000` | MPQ archive/crypto, PCX/BMP loader, `SMem` heap, `SBltROP3` / `SCode` blitters |
| `smackw32.dll` | `0x01100000` | Smacker `.smk` video & audio decoder |
| `standard.snp` | `0x01200000` | Network provider |

Key repository layout:
- `tools/lift_x86.py` & `tools/x86_decode.py` — x86-32 → C99 static lifter with zero-dependency pure-Python decoder (`--pure`, 0 diffs vs Capstone).
- `runtime/` — x86 CPU state, Win32 API shim, DirectDraw/DirectSound COM layer, Storm/Brood War hooks, and 64 KB-aligned `VirtualAlloc` arena.
- `hal/` — Native PS4 `sceVideoOut` + `SceAudioOut` + `ScePad` HAL (`hal_ps4_vk.c`, `ps4_overlay.h`) and Linux SDL2/OpenGL HAL (`hal_sdl_gl.c`).
- `eutherport/` — Zero-copyright browser WASM recompilation pipeline, pure-JS ISO9660/BIN + MPQ extractor (`iso_mpq.js`), and `OrbisRecompProvisioner` PS4 installer.

---

## Building from Source

### 1. Lift & Build for Linux (SDL2 + OpenGL)
```bash
# Place your legal Brood War v1.04 files in extracted/broodwar/
python3 tools/lift_x86.py extracted/broodwar/StarCraft.exe -o generated -j 16 --pure \
  --dll extracted/broodwar/storm.dll@0x01000000 \
  --dll extracted/broodwar/smackw32.dll@0x01100000 \
  --dll extracted/broodwar/standard.snp@0x01200000

cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
./build/starcraft_recomp extracted/broodwar
```

### 2. Build for PlayStation 4 (OpenOrbis SDK)
```bash
./tools/build-ps4.sh
python3 tools/package-ps4.py --title "StarCraft: Brood War"
```

### 3. Build the Zero-Copyright EutherPort Installer
See [eutherport/README.md](eutherport/README.md) for the full 4-command build pipeline using [`OrbisRecompProvisioner`](https://github.com/NichlasEk/OrbisRecompProvisioner).

---

## Legal

StarCraft and StarCraft: Brood War are trademarks of Blizzard Entertainment, Inc. This project is an independent, clean-room static recompilation runtime and toolchain for educational and preservation purposes. No copyrighted game code or assets are distributed here.
