# 🎮 GhostPad

**Your controller, seen as an official Xbox Wireless Controller.**

![Android Min SDK](https://img.shields.io/badge/Android-8.0%2B-3DDC84?style=for-the-badge&logo=android&logoColor=white)
![Shizuku Required](https://img.shields.io/badge/Shizuku-Required-FF6F00?style=for-the-badge)
![License](https://img.shields.io/badge/License-MIT-blue?style=for-the-badge)
[![GitHub](https://img.shields.io/badge/GitHub-Foxnet%20Lab-181717?style=for-the-badge&logo=github)](https://github.com/Foxnet-Lab/GhostPad)

Never buy a second controller just because a game is picky. GhostPad intercepts the
gamepad you already own — a wired **PowerA / Xbox Series X|S** controller, a generic
**Bluetooth HID** pad, a Valve **Steam Controller** — and re-presents it to Android as an
official **Xbox Wireless Controller** (`BUS_BLUETOOTH`, `0x045E:0x02FD`) through
[Shizuku](https://shizuku.rikka.app/) — **rootless**.

Games that refuse `uinput`'s `BUS_VIRTUAL` devices (notably **Call of Duty: Mobile**)
accept the real thing: a `/dev/uhid` device with the authentic Xbox Wireless HID report
descriptor. Native button prompts, native aiming, no mapping hacks.

---

## About

GhostPad is an open-source Android app maintained by **Foxnet-Lab**. It sits between a
physical gamepad and Android, translating that controller's inputs into the exact HID
reports an official **Xbox Wireless Controller** sends through `/dev/uhid`. The result is a
real `BUS_BLUETOOTH` device with VID/PID `0x045E:0x02FD`, so picky games see a genuine
console controller instead of a virtual `uinput` pad.

- **Rootless:** uses [Shizuku](https://shizuku.rikka.app/) for shell-UID access — no root, custom ROM, or second controller required.
- **Supported inputs:** wired PowerA / Xbox GIP controllers, generic Bluetooth HID pads, and Valve Steam Controllers.
- **Current release:** `v3.2` (versionCode `5`), signed with the XNet key and 16 KB aligned.
- **Source & releases:** [Foxnet-Lab/GhostPad](https://github.com/Foxnet-Lab/GhostPad) · [Releases](https://github.com/Foxnet-Lab/GhostPad/releases)
- **License:** MIT — see [LICENSE](LICENSE).

Why it exists, how the translation works, and what's supported are covered below.

---

## Why GhostPad Exists

Android's gamepad support is uneven: many flagship mobile games ship official controller
support, yet only recognize *bona fide* console controllers. A perfectly good 20–30 €
Bluetooth pad — or the wired PowerA you already use on your Xbox — gets ignored, or worse,
half-mapped through a vendor's proprietary overlay.

GhostPad stands between your physical controller and Android, translating its inputs into
the exact HID reports an official Xbox Wireless Controller sends. To the OS **and** to the
game, your controller *is* one.

Games this unlocks or improves include:

| | | | |
|---|---|---|---|
| Call of Duty: Mobile | Apex Legends Mobile | Alien: Isolation | GRID Autosport |
| GTA: The Trilogy – DE | Dead Cells | Castlevania: SoTN | Pascal's Wager |
| Bloodstained: RotN | Minecraft | Genshin Impact | Arknights: Endfield |

…and essentially any title that gates controller support on a recognized VID/PID or on
`BUS_BLUETOOTH` devices.

---

## How It Works

```
Physical controller (USB GIP / Bluetooth HID / Steam Controller)
        │
        ▼
Exclusive grab — USB interrupt endpoint (claimInterface) or EVIOCGRAB
        │         (physical inputs never leak to Android twice)
        ▼
ControllerService — GIP/XInput/HID report parsing → SteamControllerState
        │
        ▼
Shizuku UserService (shell UID, no root) — input translation & mapping
        │
        ▼
/dev/uhid  ──UHID_CREATE2──▶  Xbox Wireless Controller
                              bus = BUS_BLUETOOTH (0x05)
                              vid = 0x045E · pid = 0x02FD · ver = 0x0903
                              └──── UHID_INPUT2 ▶ 17/21-byte Xbox HID reports
```

1. **Intercept** – Wired PowerA controllers are claimed at the USB level (GIP protocol:
   power-on, button/trigger/stick reports, guide-button ACK, rumble). Bluetooth pad input
   is grabbed exclusively via `EVIOCGRAB` on its `/dev/input/event*` node.
2. **Translate** – Raw reports become a normalized controller state (sticks, triggers,
   hat switch, buttons — with a 3-frame debounce for Steam's capacitive sensors).
3. **Re-present** – A `/dev/uhid` device registers an *Xbox Wireless Controller* — the
   same HID report descriptor, axes and button usages as the real 1708 pad, plus
   `Rx`/`Ry` duplicates so Android exposes `AXIS_RX`/`AXIS_RY` (games use those to detect
   the right stick; without them the camera can "snap back to center").
4. **Play** – Games see an official wireless Xbox pad. The 50 Hz rumble thread forwards
   `UHID_OUTPUT` force-feedback back to the physical controller.

### Why `/dev/uhid` instead of `/dev/uinput`?

`uinput` devices register as `BUS_VIRTUAL`, which many games (CODM included) ignore by
design. `/dev/uhid` delivers the raw HID report descriptor to the kernel — Android
classifies the device exactly like a physical Bluetooth pad: `bus=0x0005, vendor=0x045e,
product=0x02fd`, with the stock `Vendor_045e_Product_02fd.kl` key layout.

---

## Features

### Supported controllers
- **PowerA / Xbox Series X|S wired (GIP over USB, VID `0x20D6`)** — e.g. PowerA Advantage
  Wired; no PID hardcoding, any PowerA GIP pad matches. Exclusive interface claim, GIP
  power-on, rumble, Guide-button handling.
- **Generic Bluetooth HID gamepads** — iPega, 8BitDo, MOGA, any paired pad; grab-and-route
  with `EVIOCGRAB`.
- **Valve Steam Controller** — USB OTG (Puck) and Bluetooth LE, full Valve GATT/Steam HID
  protocol, lizard-mode management, battery status.

### Emulation & routing
- Virtual **Xbox Wireless Controller** (`0x045E:0x02FD`) — the one gamepad identity every
  supported controller is translated into (Bus Bluetooth, `/dev/uhid`).
- **Desktop mode** — controller drives a real mouse cursor + keyboard keys (Android TV
  friendly, with an IME-hard-keyboard fix).
- **Foreground-app profile auto-switch** — a game bound to an output loads automatically.
- **Notification quick-switch** — toggle between Gamepad and Desktop without opening the app.

### Tuning & diagnostics
- **Stick calibration** — dead zone, center offset, Y inversion, 2-D visualizer.
- **Button remapping** — face/shoulder/system buttons to Xbox targets, keyboard keys, or
  system actions (screenshot).
- **Rumble** — adjustable intensity, forwarded to the physical pad.
- **Live Indicators** — 2-D stick pads, raw/normalized readouts, trigger/button rows and a
  per-frame session log (pause / mark / copy / stream to logcat).
- **Guided capture** — an 8-direction scripted sweep (3 s each) that dumps per-axis
  min/max/final values to a copyable list — invaluable when a game misbehaves on a new pad.

---

## Requirements

- **Android 8.0+** (API 26) — phone, tablet, or Android TV
- **[Shizuku](https://shizuku.rikka.app/)** running (Wireless ADB or one-time PC ADB)
- A compatible controller:
  - wired **PowerA / Xbox** GIP pad over USB OTG, **or**
  - any paired **Bluetooth** gamepad, **or**
  - a Valve **Steam Controller** (USB OTG / Puck / BT LE)

---

## Setup & Quick Start

1. Install and start **Shizuku** (Wireless ADB is enough).
2. **USB:** plug in your PowerA pad, grant the USB-access prompt, pick the **USB**
   transport and (optionally) the output (Gamepad Xbox Wireless, or Desktop), tap **Start Service**.
   **Bluetooth:** pair the pad in Android Settings, pick it (or *Any Connected Bluetooth
   Controller*) under the **Bluetooth** transport, tap **Start Service**.
3. Grant Shizuku and notification permissions when prompted.
4. Launch your game. GhostPad's "Xbox Wireless Controller" is already registered — with
   hardware button prompts and full L/R stick aiming.

### Verify it registered

```bash
adb shell dumpsys input | grep -A 12 "Xbox Wireless Controller"
```

Expect:

```
Identifier: bus=0x0005, vendor=0x045e, product=0x02fd, version=0x0903
KeyLayoutFile: /system/usr/keylayout/Vendor_045e_Product_02fd.kl
Classes: KEYBOARD | GAMEPAD | JOYSTICK | VIBRATOR | EXTERNAL
```

---

## Building

```bash
git clone https://github.com/Foxnet-Lab/GhostPad.git
cd GhostPad

# Requires JDK 17, Android SDK with platform 35 + NDK (CMake builds the JNI layer)
./gradlew assembleDebug
# Output: app/build/outputs/apk/debug/app-debug.apk
```

Key build facts:
- `compileSdk 35`, `minSdk 26`, `targetSdk 35`, Java/Kotlin 17.
- The native layer (`app/src/main/cpp/uinput_jni.cpp`) is compiled with CMake and linked
  at **16 KB page alignment** for Android 15+ devices.
- Shizuku binds `UInputService` as an untrusted *user service* — the app itself needs no
  privileged permissions.
- The debug build installs as `com.virtualcontroller.android.debug` alongside a release
  install; the package id is stable because Shizuku/USB permission grants are keyed to it.

### Debugging a new controller

1. Open **Settings → Live position indicators**.
2. Wiggle each control and watch the pads/values; enable **Log to logcat** if needed.
3. Run **Guided capture** for a normalized baseline, then **Copy results**.
4. Pull the frame log: `adb logcat -s ControllerLive uinput_jni PowerAReportReader`

---

## Roadmap

- [x] Bluetooth + generic-HID routing to a virtual Xbox pad
- [x] Wired PowerA / Xbox GIP support (`/dev/uhid`, bus=5, 0x045E:0x02FD)
- [x] Live indicators + guided capture diagnostics
- [x] Game-detection fix: `AXIS_RX`/`AXIS_RY` for the right stick
- [ ] In-app axis *and* button remapping for non-standard pads
- [ ] Bluetooth paired-device filtering (gamepad-class only)
- [ ] Gyro aiming to DualShock 4 / DualSense motion controls

---

## Credits

GhostPad stands on the shoulders of previous projects and open-source research — thank you
to every maintainer below.

### Upstream & forks
- **[misakidebugged/Virtual-Xbox-Controller-Android](https://github.com/misakidebugged/Virtual-Xbox-Controller-Android)** — the direct upstream this fork grew from; its
  maintainers built the original generic-Bluetooth-to-virtual-Xbox routing and app UI.
- **[SonicDX12/SteamController-Android](https://github.com/SonicDX12/SteamController-Android)** — the original Steam Controller project GhostPad (previously this fork chain)
  was forked from; foundational Steam Controller driver, mapping pipeline and uinput
  architecture from SonicDX12 and contributors.

### Protocol & research
- **[lukas-schier/android-virtual-xbox-controller](https://github.com/lukas-schier/android-virtual-xbox-controller)** — reference for the Xbox Wireless HID report
  descriptor and `/dev/uhid` initialisation approach.
- **[ddeverill/SteamlessController](https://github.com/ddeverill/SteamlessController)** &
  the Linux `hid-steam` driver — Steam Controller HID report parsing reference.
- Microsoft’s **MS-GIPUSB** specification and the Linux `xpad`/`xone` drivers — the basis
  for PowerA wired GIP handling.

### Tooling
- **[Shizuku](https://github.com/RikkaApps/Shizuku)** by RikkaApps — rootless access to
  `/dev/uhid` and `/dev/uinput` via the `shell` UID. The keystone of this app.
- Android Studio + AI-assisted development (JNI/evdev architecture) for earlier iterations.

---

## License

MIT — see [LICENSE](LICENSE).