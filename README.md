<!--
  @file        README.md
  @brief       OrdnanceComms v0.2.0-alpha architecture, brand showcase, hardware drivers, and build guide.
  @author      John S. Durham
  @date        2026-12-10
  @version     0.2.0-alpha
  @copyright   GNU General Public License v3.0 (GPL-3.0)
  @details     Main documentation page indexed by Doxygen (USE_MDFILE_AS_MAINPAGE) and GitHub.
-->

<p align="center">
  <img src="assets/logo/ordnance-comms-logo.png" alt="OrdnanceComms Emblem" width="280">&nbsp;&nbsp;&nbsp;&nbsp;
  <img src="assets/icons/ordnance-comms.png" alt="OrdnanceComms App Icon" width="72">
</p>

<h1 align="center">OrdnanceComms (<code>v0.2.0-alpha</code>)</h1>

<p align="center">
  <strong>Unified Multi-Transport Tactical Messaging, Telemetry &amp; P.A.C.E. Router for OrdnanceOS</strong>
</p>

<p align="center">
  <a href="https://github.com/kilodelta8/OrdnanceComms/releases/latest"><img src="https://img.shields.io/badge/Linux_.deb-amd64_%7C_arm64-4B5320?style=flat-square" alt="Linux .deb amd64/arm64"></a>
  <a href="https://github.com/kilodelta8/OrdnanceComms/releases/latest"><img src="https://img.shields.io/badge/macOS-arm64_%7C_x86__64-556B2F?style=flat-square" alt="macOS arm64/x86_64"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-GPL--3.0-FFB000?style=flat-square" alt="License GPL-3.0"></a>
  <a href="https://kilodelta8.github.io/OrdnanceComms/"><img src="https://img.shields.io/badge/Docs-GitHub_Pages-4B5320?style=flat-square" alt="GitHub Pages Docs"></a>
</p>

---

> **⚠️ UNDER DEVELOPMENT — USE / INSTALL AT YOUR OWN RISK**
> This software is actively under development. Features may be incomplete, unstable, or subject to breaking changes. Use, build, or install at your own risk.

> **🔄 CHECK BACK SOON AND OFTEN**
> Updates, fixes, and new features are regularly being pushed to new versions and Git release tags. Check back frequently for the latest releases.

> **🧪 LOOKING FOR TESTERS**
> We are actively looking for community testers to help break, verify, and improve the Ordnance Ecosystem. If you'd like to contribute test reports, explore the projects here:
> - **OrdnanceOS:** [https://kilodelta8.github.io/OrdnanceOS/](https://kilodelta8.github.io/OrdnanceOS/) (Source: [github.com/kilodelta8/OrdnanceOS](https://github.com/kilodelta8/OrdnanceOS))
> - **KiloCW:** [https://kilodelta8.github.io/KiloCW/](https://kilodelta8.github.io/KiloCW/) (Source: [github.com/kilodelta8/KiloCW](https://github.com/kilodelta8/KiloCW))

**OrdnanceComms** is the unified multi-transport tactical messaging, telemetry, and **P.A.C.E.** (Primary, Alternate, Contingency, Emergency) packet router for **OrdnanceOS**. Built in modern **C++20** with zero cloud dependencies, it delivers a single low-light, keyboard-first operator interface (desktop GUI + headless TUI) across off-grid IP MANET, LoRa Mesh, and HF QRP CW links.

**Project Portal & Interactive PACE Simulator:** [https://kilodelta8.github.io/OrdnanceComms/](https://kilodelta8.github.io/OrdnanceComms/)

---

## Key Capabilities (`v0.2.0-alpha`)

- **Cross-Platform Hardware Serial HAL (`PosixSerialPort`):** Zero-dependency POSIX `termios` + `poll()` raw 8N1 driver supporting `9600..921600` baud, exponential backoff hot-plug reconnection, and USB VID/PID discovery (`CP210x`, `CH340/CH9102`, `FTDI`, `ESP32-S3`, `RAK/nRF52`) across Linux and macOS.
- **Real Radio Framing Drivers:**
  - **IP MANET (`IpManetTransport`):** UDP multicast discovery beacons (`239.255.77.88:57788` every 10s, suppressed under `EMCON_SILENT`), sequence-numbered CRC32 envelopes, selective ACK + 3x retry backoff, and optional Doodle Labs / Microhard management telemetry polling.
  - **Meshtastic (`MeshtasticTransport`):** Direct serial framing (`0x94 0xC3` + Protobuf-lite `ToRadio`/`FromRadio` `MeshPacket` & `NodeInfo` decoder) OR `OrdnanceMesh` ZeroMQ daemon bridge mode.
  - **MeshCore (`MeshCoreTransport`):** Companion serial protocol (`0x3C` / `0x3E` + `CMD_APP_START`, `CMD_SEND_TXT_MSG`, `CMD_SEND_CHANNEL_TXT_MSG`, `CMD_SYNC_NEXT_MESSAGE`, `CMD_GET_CONTACTS`).
  - **HF QRP CW (`KiloCwTransport`):** Zero-config IPC bridge to `KiloCW` over `ordnanced` (`ordnance.rf.decoded` / `ordnance.rf.tx`).
- **Tactical SITREP & PACE Brevity Protocol (`BrevityCodec`):** Dual-mode deterministic encoding into compact binary (`<= 180 B`, `"OC"` v1 + CRC-16-CCITT + OPSEC coordinate zeroing) and HF CW uppercase prosign bursts (`<= 120 chars`, `AR K`), integrated into the GUI/TUI `Ctrl+B` composer modal and CLI `--sitrep`. See [docs/PROTOCOL_SPEC.md](docs/PROTOCOL_SPEC.md).
- **Strict Emission Control (`EmconGuard`):** Synchronously checks `/run/ordnance/emcon.state` and `ordnance.sys.emcon` ZMQ events before routing **and** inside every hardware driver's `send()` call.

---

## CLI, GUI, TUI & Daemon Usage

```bash
# Auto-launch desktop GUI (falls back to TUI when DISPLAY/WAYLAND_DISPLAY is unset)
ordnance-comms

# Force Dear ImGui + SDL2 desktop interface or FTXUI terminal UI
ordnance-comms --gui
ordnance-comms --tui

# Run headless background PACE router + ordnanced ZeroMQ bridge
ordnance-comms --daemon

# Transmit a freeform message via PACE failover
ordnance-comms --send --channel PRIMARY --transport AUTO "BASECAMP ESTABLISHED GRID EM79"

# Transmit a structured tactical SITREP (<=180B binary / <=120c HF CW)
ordnance-comms --sitrep --status GREEN --grid EM79PR --pers 4 --fuel 80 --water 90 --notes "CP ESTABLISHED" --transport AUTO

# Inspect connected LoRa USB-UART bridges or JSON health status
ordnance-comms --scan-ports
ordnance-comms --status --json
```

---

## Building, Testing, Assets & Packaging

```bash
# Regenerate or verify multi-platform brand assets (hicolor PNGs, .icns, favicons, EmbeddedIcon.hpp)
./scripts/build_assets.sh
./scripts/build_assets.sh --verify

# Verify standardized Doxygen headers across all repository files
./scripts/check_headers.sh

# Build with CMake + Ninja (Ubuntu Linux x86_64/arm64 & macOS)
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc 2>/dev/null || sysctl -n hw.ncpu)

# Run unit tests & end-to-end integration verification
ctest --test-dir build --output-on-failure
./tests/verify_all.sh build

# Build Debian package (.deb)
dpkg-buildpackage -us -uc -b
sudo dpkg -i ../ordnance-comms_0.2.0~alpha1-1_*.deb
```

---

## License
Copyright (C) 2026 John S. Durham — Licensed under **GNU GPL-3.0**. See [LICENSE](LICENSE).
