<!--
  @file        docs/prompts/01-foundation-master-prompt.md
  @brief       Archived Master Prompt 01 specification for OrdnanceComms v0.1.0-alpha foundation.
  @author      John S. Durham
  @date        2026-12-10
  @version     0.2.0-alpha
  @copyright   GNU General Public License v3.0 (GPL-3.0)
  @details     Historical architectural record of the initial OrdnanceComms foundation build.
-->

# ANTIGRAVITY MASTER PROMPT — `kilodelta8/OrdnanceComms` (v0.1.0-alpha)
**Role:** Principal C++20 Systems & Tactical Communications Engineer  
**Target Repository:** `https://github.com/kilodelta8/OrdnanceComms`  
**Ecosystem:** OrdnanceOS (`ordnanced` ZeroMQ IPC bus, `OrdnanceMesh`, `KiloCW`, `OrdnanceControlCenter`)  
**Platforms:** Ubuntu Linux (x86_64 Desktop/Laptop, ARM64 Raspberry Pi 5), macOS (dev/build parity)

---

## 1. MISSION & ARCHITECTURAL MANDATE
Build the complete foundational codebase, build system, IPC integration layer, multi-transport abstraction engine, SQLite local store, CLI/TUI interface, GUI shell, Debian packaging (`debian/`), and CI/CD release pipeline for **`OrdnanceComms`** (`v0.1.0-alpha`).

**OrdnanceComms** is the unified multi-transport tactical messaging, telemetry, and packet router for OrdnanceOS. It provides a single operator interface and intelligent routing engine across heterogeneous off-grid transports:
1. **LoRa Mesh (`meshtastic` & `meshcore`):** Serial/USB (`/dev/ttyUSB*`, `/dev/ttyACM*`) and BLE/TCP bridges via `OrdnanceMesh` or direct serial framing.
2. **Broadband IP MANET (`ip_manet`):** Tactical IP radios (Doodle Labs Smart Radio, Microhard pMDDL, AREDN / Batman-adv / 802.11s) over UDP/TCP multicast and unicast peers.
3. **HF / QRP CW & Digital (`hf_cw`):** Zero-configuration IPC bridge to **`KiloCW`** over `ordnanced` (`ordnance.rf.decoded` / `ordnance.rf.tx`) for ultra-long-range text and structured brevity/PACE bursts.
4. **Local Loopback / IPC (`local_bus`):** Direct intra-node message injection and telemetry logging for `OrdnanceControlCenter` and field scripts.

### Hard Constraints & Engineering Standards
- **Language & Build:** Modern **C++20**, built with **CMake** (`>= 3.20`) and **Ninja/Make**. Zero proprietary cloud dependencies; 100% offline-first operation.
- **Tactile & Keyboard-First UX:** Optimized for field operators wearing gloves or operating under red/low-light conditions (olive-drab `#4B5320` / `#556B2F`, phosphor amber `#FFB000`, tactical slate `#121412`). Full keyboard navigation (`Tab`, `Ctrl+1..4` transport switch, `Ctrl+Enter` transmit, `Esc` abort/EMCON check).
- **Strict EMCON Compliance:** Before *any* outbound packet leaves the router, `OrdnanceComms` MUST verify the system Emission Control state (`/run/ordnance/emcon.state` and `ordnance.sys.emcon` ZMQ topic). Under `EMCON_SILENT` / `RECEIVE_ONLY`, all TX queues are hard-blocked at the transport driver level with clear visual/CLI lockouts.
- **No Unapproved Hardware Assumptions:** Support standard POSIX serial, USB audio/CAT, and Linux network interfaces (`eth0`, `wlan0`, `bat0`, `usb0`).

---

## 2. SPECIFICATIONS SUMMARY
- **Canonical Schema:** `CommsMessage` / `OrdnancePacket` with JSON & CBOR serialization, OPSEC GPS redaction, deduplication, and Morse CW prosign burst formatting (`AR` / `K`).
- **IPC Integration:** `OrdnancedClient` over ZeroMQ UDS (`/run/ordnance/bus.pub.sock`, `/run/ordnance/bus.sub.sock`) with automatic TCP loopback fallback (`127.0.0.1:5555` / `5556`) for macOS/dev parity.
- **PACE Router:** Configurable Primary -> Alternate -> Contingency -> Emergency automatic failover and manual transport lock.
- **Dual UI + CLI:** Dear ImGui + SDL2 desktop GUI (`--gui`), FTXUI terminal UI (`--tui`), headless router daemon (`--daemon`), one-shot `--send`, and `--status --json`.
- **Packaging & CI:** Debian packaging (`debian/`) and GitHub Actions (`build-deb.yml`) producing `amd64` and `arm64` `.deb` packages.
