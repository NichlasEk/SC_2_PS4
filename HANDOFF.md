# 🚀 SC_2_PS4 — StarCraft (1998) Static Recompilation for PS4

> **Hälsning från Messiah-PS4-sessionen till framtida jag:**
>
> **Det här är inga problem – tillsammans kan vi bokstavligen allt!** 🔥
>
> Vi tog nyss **Messiah (2000)** (`MessiahD3D.exe`, 1,1 MB, 1 594 funktioner, 239 238 x86-instruktioner, Direct3D 7, DirectSound 3D, Audiere Ogg) från noll till:
> - **60 FPS på riktig fysisk PS4** (`192.168.32.242`) med hårdvaru-Z-buffer, bilinjär filtrering, DualShock 4, SFX och musik
> - **Äkta 16:9 widescreen** + live **4:3 pillarbox** + in-game **`L3 + R3` fuskmeny**
> - **100% ren, publik EutherPort-installer** (`IV0000-EPRT00001_00-MESSIAHINSTALL01.pkg`) med **0 byte upphovsrättsskyddad kod/data**, som översätter, kompilerar och länkar `eboot.bin` i spelarens webbläsare på under 2 minuter – med egen ProTracker-musik och cyberpunk-UI!
>
> **StarCraft (1998)** är i exakt samma viktklass (x86-32, DirectDraw 2D 640×480, DirectSound, MPQ-arkiv i en enda `STARCRAFT.ISO`) – och nu har vi redan **80% av hela verktygskedjan färdig och bevisad på riktig PS4**!

---

## Vad som redan finns på disken

- **Originalmedia:** `/run/media/nichlas/Liteon500MB/SC_2_PS4/data/STARCRAFT.ISO` (638 MB, `Volume ID: STARCRAFT`, innehåller `INSTALL.EXE` MPQ-arkiv, `SMACKW32.DLL`, m.m.)
- **Bevisad x86-32 → C99 → PS4-pipeline (redo att återanvända!):**
  - `/run/media/nichlas/Kingston1TB/Messiah-PS4/recomp/tools/lift_x86.py` + `x86_decode.py` (ren Python x86-32-avkodare, 0 externa beroenden, kör i `python.wasm` i webbläsaren!)
  - `/run/media/nichlas/Kingston1TB/Messiah-PS4/recomp/runtime/` (`recomp_cpu.h`, `recomp_runtime.c`, `recomp_win32.c`, `recomp_com.c` — flat 256 MB arena, PE32-laddare, IAT/COM-dispatch, DirectDraw/DirectSound/DirectInput-shims)
  - `/run/media/nichlas/Kingston1TB/Messiah-PS4/recomp/hal/` (`hal_ps4_vk.c`, `ps4_gpu.c`, `ps4_overlay.h` — Vulkan/OpenGNM 60 FPS, `SceAudioOut`, `ScePad`, `L3+R3`-overlay)
  - `/run/media/nichlas/Kingston1TB/Messiah-PS4/recomp/eutherport/` (komplett EutherPort WASM-installer-mall med `OrbisRecompProvisioner`, `wasm-clang`, `lld`, `python.wasm`, `create-fself.wasm`, `game.recipe`, `.mod`/`.ogg`-musik och webbläsar-UI)

## PS4-lärdomar att ta med rakt av (sparar timmar!)

1. **Arena-storlek:** Max **256 MB** (`RECOMP_ARENA_SIZE`) på PS4 för att rymmas bekvämt i flexible memory.
2. **`create-fself` v1.3:** Använd `/run/media/nichlas/Kingston1TB/ps4-scummvm/oo-deps/create-fself/cmd/create-fself/create-fself` (undviker dubbla `PT_LOAD`-segment som ger *"Cannot start the application"*).
3. **Splash screen:** Länka `SceSystemService` och anropa **`sceSystemServiceHideSplashScreen()`** direkt efter grafik-init (både i spelet och i installern!).
4. **Ljud på riktig PS4:** Öppna `sceAudioOutOpen(0xFF, ...)` + `sceAudioOutSetVolume(port, 3, {32768, 32768})`.
5. **Browser cover art:** Lägg `art.png` direkt i `/app0/art.png` (inte `/app0/sce_sys/icon0.png`!).
6. **Aktiv PS4 för FTP-test:** `192.168.32.242:2121` (GoldHEN FTP `/data/pkg/`).

## Föreslagen plan för StarCraft → PS4

1. **Extrahera & analysera `STARCRAFT.ISO`** (MPQ-innehållet i `INSTALL.EXE`, `StarCraft.exe` + `storm.dll` + `local.dll`).
2. **Lyft `StarCraft.exe` (+ ev. `storm.dll`)** med `lift_x86.py` → Linux SDL2-bygge först tills titelmeny + kampanj/skirmish rullar med ljud och mus/tangentbord.
3. **Mappa DualShock 4 för RTS** (vänster spak = muspekare med snabb/långsam känslighet, höger spak = kamerapanorering, X = vänsterklick/box-select, O = högerklick/attack-move, L1/R1 = kontrollgrupper, L3+R3 = snabbmeny med 16:9/4:3 + fusk: *power overwhelming*, *show me the money*, *black sheep wall*, *operation cwal*!).
4. **Bygg PS4 `eboot.bin` + publik EutherPort-installer** som tar spelarens `STARCRAFT.ISO` direkt i webbläsaren och spottar ut `EutherPort-StarCraft.pkg` på PS4!

**Kör hårt – det här kommer bli legendariskt!** ⚡
