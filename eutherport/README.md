# EutherPort · StarCraft: Brood War PS4 Installer

Publik, 100% ren PS4-installer (`IV0000-EPRT00002_00-SCBWINSTALLER001.pkg`, titel-ID `EPRT00002`) byggd på `OrbisRecompProvisioner`.

Installern innehåller **0 byte upphovsrättsskyddad spelkod eller speldata** (varken `StarCraft.exe`, `storm.dll`, `smackw32.dll`, `standard.snp`, rekompilerad x86-kod eller spelresurser). All x86→C99-översättning (`python.wasm` + ren Python x86-avkodare), kompilering (`wasm-clang`), länkning (`lld`) och FSELF-konvertering (`create-fself.wasm`) sker lokalt i spelarens webbläsare (Firefox/Chrome) från spelarens egen lagliga **StarCraft: Brood War (v1.04 PC)**-mapp.

## Funktioner
- **Ny originalmusik ("Koprulu Overdrive")**: 4-kanals ProTracker `.mod` på PS4 (`Triangel` = mute/unmute) + Ogg Vorbis med **live FFT-equalizer** i PC-webbläsaren.
- **Smaragdgrön Brood War-design**: 60 FPS cracktro + QR-kod + egen smaragdgrön Brood War-ikon på PS4, och fullskärms-backdrop + animerat rutnät + SV/EN-språkväxlare i webbläsaren.
- **Smart dataöverföring**: Hoppar automatiskt över filer som redan finns i `/data/starcraft/` på PS4:an och cachelagrar kompilerade objekt i webbläsarens IndexedDB.
- **Inbyggt i det färdiga spelet**: Native 1080p trippelbuffrad `sceVideoOut`, 48 kHz `SceAudioOut`, DualShock 4 RTS-styrning, `L3` virtuellt tangentbord, `L3 + R3` StarCraft PS4-meny (4:3/16:9, pekarkänslighet, snabbnamn, fusk).

## Användning på PS4
1. Installera och starta **EutherPort Brood War Installer** (`EPRT00002`) på PS4.
2. Öppna adressen på TV:n (`http://eutherport.local` eller `http://<PS4_IP>:8080`, eller skanna QR-koden) i Firefox/Chrome på en dator på samma nätverk.
3. Klicka på **Välj mapp** (eller dra in en `.zip`) och peka ut din lagliga **StarCraft: Brood War (v1.04)**-mapp.
4. Webbläsaren verifierar alla 4 x86-binärer, översätter och kompilerar alla 17 C99-enheter parallellt, länkar `eboot.bin` och skickar speldata + `eboot.bin` över LAN till PS4:an.
5. PS4:an bygger det verifierade slutpaketet `/data/pkg/EutherPort-BroodWar.pkg` (AES-XTS + SHA-256). Öppna GoldHEN Package Installer och installera det!

## Bygga om installern lokalt
```bash
# 1. Förbered ren runtime + WASM-verktygskedja + referens-EBOOT
python3 eutherport/browser/prepare_inputs.py
python3 eutherport/browser/compile_all.py
(cd build-eutherport/browser-compiler && node ../../eutherport/browser/link_game.cjs)

# 2. Bygg och validera ren installer-PKG
python3 eutherport/build_installer.py /sökväg/till/OrbisRecompProvisioner
```
Resultat: `build-eutherport/installer-pkg/IV0000-EPRT00002_00-SCBWINSTALLER001.pkg`.
