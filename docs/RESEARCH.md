# M-VAVE FM-1 — Research Notes (gmachine-fm1)

Learning pass: 2026-12-12, by Riff. Web research only — no device in hand, nothing flashed.

## 1. What the FM-1 is

M-VAVE (aka Cuvave) FM-1, also rebadged **Fame MiniFM**: a ~$60–80 battery-powered pocket
six-operator FM synthesizer (DX7-style), released mid-2026. 27 playable silicone keys (41-key
matrix incl. function buttons), 2 rotary encoders + 2 ADC wheels, 240×240 colour SPI TFT,
built-in speaker, ~2000 mAh battery (~12 h claimed), 128 presets, arpeggiator + step sequencer,
Yamaha DX7 SysEx patch compatibility. Triple MIDI in/out: USB-C (class compliant), BLE MIDI,
3.5 mm TRS Type-A MIDI **in** (input buffer only — no TRS out without hardware mod).

Since late Sep 2026 it has one of the liveliest custom-firmware scenes of any synth: 60+ community
firmwares within ~6 weeks, and M-VAVE responded by open-sourcing its own app layer (FM1 Open).

## 2. Hardware / SoC

- **SoC: JieLi AC791N** (aka WL82 family), exact IC **AC7911B** (marking `JL C156211-11A-B`,
  QFN-48, SiP with internal SDRAM + 1 MB / 8 Mbit SPI NOR — Puya P25Q80H, no external flash chip).
- **CPU: JieLi pi32v2** — custom Blackfin-derived 32-bit RISC core, dual-core, 240 MHz (24 MHz XTAL).
  Kernel: FreeRTOS-derived SMP; community firmwares use core 2 for audio rendering.
- Flash: 1 MB SPI NOR, XIP at 0x02000000. **Two chip variants in the wild:**
  - early units: Puya P25Q80H, JEDEC ID **0x856014**
  - units sold since ~autumn 2026 (mostly AliExpress): UC25HQ80, JEDEC ID **0xB36014**
  - Firmwares that only know the Puya ID: saves stay in RAM ("flash error"), updater refuses
    installs. Fixed in Felucca 1.8.2-beta, SLOOP 2.8.5, Melodee 1.6. **Check JEDEC ID before flashing anything.**
- Peripherals: ST7789-style 240×240 SPI LCD (SPI1, RGB565); key matrix scanned via two 74HC595
  shift registers (all 48 QFN pins are used — no free GPIOs); external I2S codec + internal DAC
  @ 44,118 Hz; USB composite = USB-MIDI + UAC1 audio, **VID:PID 4c4a:c755**; BLE MIDI over GATT;
  MIDI IN on UART1 RX (PH8), 31250 baud. No debug header, no recovery button.
- Datasheets/schematics: JieLi official, mirrored in `amitv87/fw-AC79_AIoT_SDK` GitHub
  (AC7911B_Datasheet_V1.3, reference schematics, hardware design guide). Dev board: JL_AC79_DevKit
  V1.0 (Taobao).
- Related device: **M-VAVE SMK-37** keyboards use the same SoC/bootloader/update loader/chip key —
  FM-1 firmwares are portable to it via board HAL (fm1-to-smk37, Snoop37).

## 3. Stock firmware & sound engine

- Stock engine = fixed-point C port of **msfa** (Google's Android DX7 synth, Apache-2.0 — same core
  as Dexed/MicroDexed); DX7 lookup tables match byte-for-byte. 12 voices in V15.
- Versions: **V15** (2026-07-30) is what community firmwares target/expect as base and fallback.
  **V16** (2026-10-21): 8-part multitimbral, 20 shared voices, 64-step sequencer, DX7 .syx import.
- Stock V16 image: https://yms-file-store.oss-cn-hongkong.aliyuncs.com/software/firmware/FM-1.fwsc
  (M-VAVE replaces the file per release). V15 kept in fm1_open repo:
  https://github.com/m-vave/fm1_open/raw/b178ac43c25f010c60a878056fb5331fe693fd62/sdk/firmware/FM-1_015.fwsc
- Official downloads/notes: https://www.m-vave.com/download ; product page m-vave.com/product?id=fm-1

## 4. Flash layout (per AL-255/FM-1-RE, V13 image)

| Offset | Contents |
|---|---|
| 0x00000 | Flash header (burner info, VID/PID, "AC791N") |
| 0x000A0 | SPL `uboot.boot` ("UBOOT2.00") |
| 0x038D0 | `isd_config.ini` (chip key 0x980F) |
| 0x04000 | App area, JLFS, chip-key encrypted; `app.bin` at 0x4120 |
| 0x94000 | VM region (config K/V store) |
| 0xE9000 | BTIF (Bluetooth data) |
| 0xEA000 | USR (user patch storage) |
| 0xFC000+ | Free; `key_mac` at 0xFF000 |

- Single app slot (~581–600 KB usable) → **one bank, no dual-boot**; interrupted write can leave
  nothing bootable. RAM: .data/.bss @ 0x01C00000; ~464 KB usable per fm1-base budgets (total
  physical RAM undocumented).
- **NEVER erase/overwrite 0x00000–0x03FFF** (bootloader head). App writes go at 0x4000.
- Felucca 0.9→1.0 upgrade brick fix: erase 0x97000 len 0x8000 and 0xFC000 len 0x2000 via jl-uboot-tool.

## 5. Update protocol (OTA over USB-MIDI SysEx)

- Everything (handshake → firmware → presets) goes over **USB MIDI SysEx** via RtMidi/CoreMIDI;
  M-UPGRADE updater (Win/macOS, Qt6) embeds the .fwsc in its binary.
- **Device-pull** protocol (device requests chunks from host; host pushes nothing) — early
  host-push flashers failed because of this. Two-step flow: enter-upgrade `F0 22 24 35 7F F7`
  → device writes UPDATA_PARM boot record, reboots into OTA loader (re-enumerates as
  `4D4A:4155` "ota-FM-1") → second session pulls the image → success reply → reboot.
- Framing: `F0 00 32 41 41 [f1:4][addr:4][len:4] [pack7(data)...] F7`; addr/len are 32-bit LE as
  4×7-bit groups; data encoded 8→7 LSB-first (7 wire bytes per 8 data bytes) + 1 checksum byte
  (`~(flashtype + sum(data) + sum(addr) + sum(len)) & 0xFF`).
- **No cryptographic signature** — only CRC-16 + container headers (@JMUA/JLUFW, "AC791N" tag).
  Version check is host-side policy only. This is why browser Web MIDI installers work for everyone.
- Verified byte-exact Linux flasher: `tools/fm1_ota.py` in **AL-255/FM-1-RE**.

## 6. Recovery / bricking

- **Mask-ROM USB download mode**: JieLi mask ROM drops to `WL82 UBOOT1.00 USB Device`
  (**VID:PID 4C4A:8057**, SCSI mass-storage) when app area is corrupt → flash recoverable over
  plain USB with [jl-uboot-tool](https://github.com/kagaimiq/jl-uboot-tool) or
  [MvaveFM1Unbricker](https://github.com/Quixotic7/MvaveFM1Unbricker).
- Triggers without hardware: Felucca-family watchdog (2 crash loops → ~2 min), key-combo
  (hold OCT- + OCT+ at power-on ~10 s), three quick crash restarts. Custom bootloaders
  (m-bootloader, Felucca/SLOOP) add reliable key-combo entry; stock bootloader+lacks it (app button only).
- Hard hang (mid-flash battery death) → force mask-ROM via **USB_KEY dongle** on D+/D-:
  [FM-1 Transporter](https://github.com/kurogedelic/FM-1-transporter) (RP2040/Pico, web app + CLI),
  also ip2k/mvave-fm1-open-firmware, MvaveFM1Unbricker. Wiring: green→D6, white→D7, black→GND (no VBUS).
- [M-Flasher](https://github.com/jvitkauskas/m-flasher) (MIT, GUI+CLI, Win/mac/Linux): enters download
  mode from a running unit in software, full-flash backup/restore, .fwsc install, flash map, verify.
  **First step with any unit: full flash backup** (keep out of git — chip-keyed app area).
- The OTA SysEx protocol is NOT a recovery mechanism (loader doesn't run if app is corrupt).
  Recovery fails if first 16 KiB boot area is damaged.
- Community unbrick guide: reddit r/MVaveFM1 "Unbricking a soft-bricked FM-1" (plain USB) and
  RP2040 Transporter guide.

## 7. Firmware landscape (as of Dec 2026)

~60+ community firmwares; directories: [thefirmwarehub.com](https://thefirmwarehub.com/) (one-click
install, identity registry, rescue), [fm1-editor.com/firmware](https://fm1-editor.com/firmware/),
[fwradar.com/p/m-vave-fm-1](https://fwradar.com/p/m-vave-fm-1),
[pianoandsynth.com collection](https://pianoandsynth.com/m-vave-fm-1-custom-firmware-collection/) (637 listed),
[djgoons.com](https://djgoons.com/firmware/m-vave-fm-1) (27 projects w/ brick-risk ratings),
[aroum/fm1-custom-fw](https://github.com/aroum/fm1-custom-fw) hub.

Major players:
- **FM1 Open** — official, [m-vave/fm1_open](https://github.com/m-vave/fm1_open) + browser Workbench
  [open.m-vave.com/fm1-workbench](https://open.m-vave.com/fm1-workbench). 8-track groovebox; app GPL-3.0
  (+ section-7 linking exception), engine `libfm1_engine.a` **proprietary binary** (royalty-free,
  FM1 devices only); boot/update files + V15 recovery image Apache-2.0. Build: Windows x64 PowerShell
  + JieLi PI32v2 clang 4.0.1 toolchain 2.5.3; WASI SDK 27 for web preview. Tag "V14" = FM1 Open's own
  numbering, not stock V14.
- **Felucca** — [hugelton/Felucca](https://github.com/hugelton/Felucca), Leo Kuroshita (Hügelton),
  GPL-3.0 (engines MIT, bsp MPL-2.0). 13 engines, 4 tracks, the **platform most forks build on**;
  web installer + web editor; revert-to-V15 built in. Stable 1.8.1 (1.8.2-beta = UC25HQ80 fix);
  `main` = 1.9 preview. Maintainer announced stepping back ~2026-10-16.
- **SLOOP** — [isod89/sloop-fm1](https://github.com/isod89/sloop-fm1), 3dSam, GPL-3.0. 4-track live
  groovebox on Felucca. 2.8.5.
- **X0X / FoMni / fm1-base / AMB-1 / CTL-1 / POLLY / MONK-1** — Charles Vestal, various GPL-3.0.
  **fm1-base** ([charlesvestal/fm1-base](https://github.com/charlesvestal/fm1-base), MPL-2.0) = fuller
  platform (screen/fonts/panel/LEDs/audio/USB+TRS MIDI/storage/host simulator/browser emulator/.rfm1
  WASM packaging; optional own-MPL BLE or JieLi-SDK WiFi). Any license for apps.
- **FM-1+VA** (Baud Girl/Madeline) — first custom FW (Sep 2026), free closed source, **patches stock
  V15** (lowest risk); ≤ v93 has M-UPGRADE "Checksum error" trap (use ≥ v94).
- **Groove OS** (Peter Gombos) — only paid one, $29; 1.4.1 patches V15, 2.0 replaces.
- Notable forks/projects: GHOULBOX (dungeon synth), BB1, zp12, ORBIT, Hortator, Melodee, Jangada,
  fm1-dock, FM-1 SID, Scintilla, fm1-quest, Rainbow mode, Trireme (non-audio USB ports), FM-1 Doom,
  fm1-nes. Ranked review: dreyandersson.com (SLOOP=Felucca 79/100 top).
- Emulators (test without hardware): [joakimeriksson/fm1-emu](https://github.com/joakimeriksson/fm1-emu)
  (MIT; browser + AU/VST3 plugin, runs community firmwares), simonjohansson/fm1-emulator (Rust),
  ip2k lunar-modulator browser sim.

## 8. Developer starting points (ranked by least plumbing)

1. **foma** ([konsumer/foma](https://konsumer/foma), GPL-3.0) — Docker-only toolchain, Arduino-style
   one-C-file, live browser emulator, `./fm1 flash` via CoreMIDI. Two platforms: `felucca` (fully
   open, ~581 KB) or `mvave` (official SDK, BT+USB audio both ways, only ~46 KiB left for user code).
   Hard rules: no float/double, no 64-bit division, no libc.
2. **Dinghy** ([zvenson/dinghy](https://github.com/zvenson/dinghy), GPL-3.0, v0.4) — minimal Felucca-platform
   ~300-line sine synth with working updater, USB rescue (hold OCT- at power-on), USB/TRS MIDI, USB
   audio, screen, CRC'd storage, CI brick-guards. Linux x86-64 or Docker/WSL; JieLi clang via
   `tools/get_toolchain.sh`; AC79 SDK from Gitee.
3. **fm1-base** (MPL-2.0) — richer platform, any app license, host simulator + browser emulator.
4. **Felucca** BUILDING.md / **felucca-bsp** (MPL-2.0) — for fork a full synth.
5. **FM1 Open SDK** — only if you need the licensed engine or BT audio; Windows build host + binary blob.

Toolchain: JieLi **pi32v2 clang** (vendor SDK; AC79 AIoT SDK on Gitee `fw-AC79_AIoT_SDK`, mostly
Apache-2.0; docs doc.zh-jieli.com in Chinese). RE tooling: [kagaimiq/ghidra-jieli](https://github.com/kagaimiq/ghidra-jieli)
(pi32/pi32v2/q32s Ghidra modules), jl-uboot-tool, jielie, jl-misctools; vendor `pi32v2-elf-objdump`.
Key RE repo: [AL-255/FM-1-RE](https://github.com/AL-255/FM-1-RE) (WTFPL) — byte-identical V13
reassembly, function DB, architecture.md, decompiled M-UPGRADE, OTA captures, Ghidra headless scripts,
fm1_ota.py. Read its TODO_aug2.md before using any flash tool.
Other: czietz/fm1-firmware-patcher (binary patches to stock V15, Unlicense),
entitymar/MVAVE-M-UPGRADE-decompiled, maxfridbe/mvave-fm1 (Claude Code skills for backup/flash/recovery).

## 9. Pitfalls / traps

- Two flash-chip JEDEC IDs (see §2) — check before flashing; Felucca issue #320.
- Two different "V14"s: stock V14 vs FM1 Open tag "V14". Don't compare numbers across them.
- Community firmwares expect you to be on **stock V15** first; some users couldn't install customs
  after FM1 Open until downgrading to V15 via M-UPGRADE (unverified reports).
- Single app slot; one firmware at a time; switching doesn't migrate projects/samples — export first.
- Every firmware must declare a unique `identity` string (Firmware Hub registry).
- Rebadged Fame MiniFM units may have package-model check quirks (unverified).
- M-VAVE footswitches (Chocolate, BlackBox, etc.) are different hardware — don't conflate in search.
- "JL-BR22" strings in firmware = inherited library naming, not the chip.
- Most community code is AI-assisted ("vibe-coded" wave) → young, unproven; audit before flashing.
- BadUSB threat model: unsigned firmware + USB class reconfiguration is possible; only flash
  verifiable open-source builds, use isolated hosts for experiments.
- Felucca 0.9→1.0 legacy-preset soft brick (erase VM regions, see §4).

## 10. Communities

- [r/MVaveFM1](https://www.reddit.com/r/MVaveFM1/) (main hub; unbrick guides), Elektronauts thread
  (m-vave-fm-1/252170), Hacker News item 49994065, official forum forum.m-vave.com (mostly gated),
  Synthtopia/Synth Anatomy/The Synth Source/Piano & Synth press + guides, VGuitarforums thread.

## 11. Context7 check (2026-12-12)

Nothing FM-1-specific. Closest hits: **JLStudio** (JieLi's generic IDE docs; SDK download needs
WeChat/DingTalk login; no AC791N/pi32v2 API detail) and **JiLi Home SDK** (Android app kit, irrelevant).
No Dexed/msfa/fm1 libraries. → Real docs live on GitHub (fm1_open, FM-1-RE, fm1-dev-wiki) and
doc.zh-jieli.com (Chinese). Do not expect Context7 to help here.

## 12. Open questions for next round

1. Which flash chip + stock version does Gary's unit have? (JEDEC ID via M-Flasher; gates everything.)
2. Exact FM1 Open SDK engine license text (fetch fm1_open LICENSE/THIRD_PARTY.md).
3. Total RAM + confirmed core count of AC791N (JieLi datasheet/dig deep).
4. Does the UC25HQ80 fix propagate to fm1-base/Dinghy/foma/FM1 Open (felucca-bsp commit 0201075)?
5. Chip key 0x980F: per-device or shared? (affects dump portability)
6. Felucca maintainer stepping back — impact on 1.9/bsp maintenance?
7. foma's `mvave` platform: does Docker wrap the JieLi toolchain too, or need Windows?
8. Official specs (battery mAh, dimensions) — product page didn't render; try manual PDF
   (Amazon A1WOydif9HL.pdf / manuals.plus).
9. What is Gary's actual goal for gmachine-fm1? (fork a firmware? own tool? hardware mod?) —
   determines starting point (foma/Dinghy vs fm1-base vs FM1 Open SDK).

## 13. Key URLs (quick index)

- Official: github.com/m-vave/fm1_open · open.m-vave.com/fm1-workbench · m-vave.com/download
- Curated: github.com/cicloid/awesome-fm-1 · github.com/aroum/fm1-custom-fw · thefirmwarehub.com ·
  fm1-editor.com/firmware · fwradar.com/p/m-vave-fm-1
- RE: github.com/AL-255/FM-1-RE · github.com/swe24-phon/fm1-mod-ref (REVERSE_ENGINEERING.md) ·
  github.com/TexasRADIO/fm1-custom-fw (same doc, fork) · github.com/sbegueria/fm1-dev-wiki
- Platform/firmwares: hugelton/Felucca · isod89/sloop-fm1 · charlesvestal/fm1-base · konsumer/foma ·
  zvenson/dinghy · ip2k/lunar-modulator
- Tools: jvitkauskas/m-flasher · jvitkauskas/m-bootloader · kurogedelic/FM-1-transporter ·
  Quixotic7/MvaveFM1Unbricker · kagaimiq/jl-uboot-tool · kagaimiq/ghidra-jieli
- JieLi SDK: gitee fw-AC79_AIoT_SDK (mirror: github amitv87/fw-AC79_AIoT_SDK) · doc.zh-jieli.com
- Dossier (very good working file): github.com/chancehouston/skiff-fm1 → m-vave-fm1-open-source-dossier.md
