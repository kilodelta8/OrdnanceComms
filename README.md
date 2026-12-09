# OrdnanceComms (`v0.1.0-alpha`)

**OrdnanceComms** is the unified multi-transport tactical messaging, telemetry, and **P.A.C.E.** (Primary, Alternate, Contingency, Emergency) packet router for **OrdnanceOS**. Built in modern **C++20** with zero cloud dependencies, it provides a single low-light, keyboard-first operator interface (both desktop GUI and headless TUI) across heterogeneous off-grid RF and IP networks.

---

## Architecture Overview

```text
+-----------------------------------------------------------------------+
|  Operator Interfaces:  Dear ImGui + SDL2 (--gui)  |  FTXUI (--tui)    |
|                        CLI (--send / --status)    |  Daemon (--daemon)|
+-----------------------------------+-----------------------------------+
                                    |
                    +---------------v---------------+
                    |          PaceRouter           |
                    |  Auto-PACE Failover & Manual  |
                    |  Dedup | OPSEC GPS Redaction  |
                    +-------+---------------+-------+
                            |               |
          +-----------------+               +-----------------+
          v                                                   v
+--------------------+                              +--------------------+
|     EmconGuard     |                              |  SQLite3 Storage   |
| /run/ordnance/     |                              |  Channels / Peers  |
|   emcon.state      |                              |  Messages / Outbox |
| + ZMQ emcon events |                              +--------------------+
+---------+----------+
          | (Hard TX Lockout Gate inside Router AND every Driver)
          v
+-----------------------------------------------------------------------+
|                      Transport Driver Layer                           |
|  [P] IpManetTransport   : UDP Multicast + Unicast (Doodle/Microhard)  |
|  [A] MeshtasticTransport: POSIX Serial (0x94C3) / OrdnanceMesh ZMQ    |
|  [C] MeshCoreTransport  : POSIX Serial Companion Framing (0x3C/0x3E)  |
|  [E] KiloCwTransport    : HF QRP CW via ordnanced (ordnance.rf.*)     |
+-----------------------------------------------------------------------+
```

### Strict Emission Control (EMCON) Compliance
Before any outbound packet leaves the router **and** again inside every transport driver's `send()` method, `EmconGuard` synchronously verifies `/run/ordnance/emcon.state` and live `ordnance.sys.emcon` ZeroMQ updates. Under `EMCON_SILENT` or `RECEIVE_ONLY`:
- All RF/IP transmissions are hard-blocked (`DeliveryState::BLOCKED_EMCON`).
- Both GUI and TUI display a high-visibility red **EMCON LOCKOUT** banner and disable transmit triggers.
- CLI `--send` exits with status code `3` and logs `BLOCKED_EMCON` in SQLite.

---

## `ordnanced` ZeroMQ IPC Specification

Default Linux sockets use Unix Domain Sockets under `/run/ordnance/` with automatic TCP loopback fallback (`127.0.0.1:5555` / `5556`) on macOS and development hosts:

| Direction | Topic | Description |
|---|---|---|
| **SUB** | `ordnance.sys.emcon` | Real-time EMCON state updates (`EMCON_NORMAL`, `EMCON_LOW`, `RECEIVE_ONLY`, `EMCON_SILENT` or JSON) |
| **SUB** | `ordnance.rf.decoded` | Decoded Morse code frames from `KiloCW` routed into `#KILOCW-HF` |
| **SUB** | `ordnance.mesh.rx` | Inbound LoRa packets forwarded by `OrdnanceMesh` |
| **SUB** | `ordnance.gps.fix` | Live node GPS fix (`lat`, `lon`, `alt_m`) for optional position beacons |
| **PUB** | `ordnance.comms.tx` | Outbound message telemetry for `OrdnanceControlCenter` |
| **PUB** | `ordnance.rf.tx` | Sanitized, prosign-framed CW bursts (`AR` / `K`) dispatched to `KiloCW` |
| **PUB** | `ordnance.mesh.tx` | Outbound LoRa frames dispatched to `OrdnanceMesh` |

---

## Configuration

1. **Operator Identity:** `/etc/ordnance/operator.toml` (override with `ORDNANCE_OPERATOR_CONFIG` or `--operator-config`)
2. **Comms Profile:** `/etc/ordnance/comms.toml` and `~/.config/ordnance/comms.toml` (see [comms.example.toml](config/comms.example.toml))

---

## CLI, GUI, TUI & Daemon Usage

```bash
# Auto-launch desktop GUI (falls back to TUI if DISPLAY/WAYLAND_DISPLAY is unset)
ordnance-comms

# Force Dear ImGui + SDL2 desktop interface
ordnance-comms --gui

# Force FTXUI terminal interface (SSH / Raspberry Pi headless / TTY)
ordnance-comms --tui

# Run headless background PACE router + ordnanced ZeroMQ bridge
ordnance-comms --daemon

# One-shot scriptable transmit
ordnance-comms --send --channel PRIMARY --transport AUTO "BASECAMP ESTABLISHED GRID EM79"

# Machine-readable JSON health & queue report (for OrdnanceControlCenter)
ordnance-comms --status --json
```

### Tactical Keyboard Shortcuts
- `Tab` — Cycle focus across channels, message feed, and compose deck
- `Ctrl+0` / `F5` — Select `AUTO PACE`
- `Ctrl+1..4` / `F1..F4` — Lock transport (`IP MANET`, `MESHTASTIC`, `MESHCORE`, `HF CW`)
- `Ctrl+Enter` (GUI) / `Enter` (TUI) — Transmit message
- `Esc` — Abort compose & force immediate EMCON state verification

---

## Building from Source

### Ubuntu / Debian (x86_64 & ARM64 Raspberry Pi 5)
```bash
sudo apt-get update
sudo apt-get install -y build-essential cmake ninja-build pkg-config \
  libzmq3-dev libsqlite3-dev libsdl2-dev libgl-dev nlohmann-json3-dev

cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)

# Run unit & end-to-end integration tests
ctest --test-dir build --output-on-failure
./tests/verify_all.sh build
```

### macOS (Development Parity)
```bash
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(sysctl -n hw.ncpu)
ctest --test-dir build --output-on-failure
./tests/verify_all.sh build
```

*(Note: `CMakeLists.txt` links system `libzmq`, `SQLite3`, and `SDL2` when present, and automatically uses `FetchContent` — with offline `vendor/` cache support via `-DORDNANCE_VENDOR_DIR=...` — for `nlohmann_json`, `tomlplusplus`, `Dear ImGui`, `FTXUI`, and any missing dev libraries.)*

### Building a Debian Package (`.deb`)
```bash
dpkg-buildpackage -us -uc -b
sudo dpkg -i ../ordnance-comms_0.1.0~alpha1-1_*.deb
```

---

## License
Licensed under **GNU GPL-3.0** — see [LICENSE](LICENSE).
