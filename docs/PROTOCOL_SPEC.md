<!--
  @file        docs/PROTOCOL_SPEC.md
  @brief       Tactical SITREP, PACE Brevity, and Hardware Framing Wire Specification.
  @author      John S. Durham
  @date        2026-12-10
  @version     0.2.0-alpha
  @copyright   GNU General Public License v3.0 (GPL-3.0)
  @details     Defines the OrdnanceComms v0.2.0-alpha compact binary wire format (<= 180B),
               HF CW prosign brevity format (<= 120 chars), Meshtastic/MeshCore serial framing,
               and IP MANET UDP multicast discovery and reliable ACK protocol.
-->

# OrdnanceComms Wire & Tactical Brevity Protocol Specification (`v0.2.0-alpha`)

> **⚠️ UNDER DEVELOPMENT — USE / INSTALL AT YOUR OWN RISK**
> This software is actively under development. Features may be incomplete, unstable, or subject to breaking changes. Use, build, or install at your own risk.

> **🔄 CHECK BACK SOON AND OFTEN**
> Updates, fixes, and new features are regularly being pushed to new versions and Git release tags. Check back frequently for the latest releases.

> **🧪 LOOKING FOR TESTERS**
> We are actively looking for community testers to help break, verify, and improve the Ordnance Ecosystem. If you'd like to contribute test reports, explore the projects here:
> - **OrdnanceOS:** [https://kilodelta8.github.io/OrdnanceOS/](https://kilodelta8.github.io/OrdnanceOS/) (Source: [github.com/kilodelta8/OrdnanceOS](https://github.com/kilodelta8/OrdnanceOS))
> - **KiloCW:** [https://kilodelta8.github.io/KiloCW/](https://kilodelta8.github.io/KiloCW/) (Source: [github.com/kilodelta8/KiloCW](https://github.com/kilodelta8/KiloCW))

**Author:** John S. Durham  
**License:** GPL-3.0  
**Scope:** Compact Binary Brevity Frames (`<= 180 B`), HF CW Brevity Bursts (`<= 120 chars`), Serial Radio Framing, and IP MANET UDP Framing.

---

## 1. Dual-Mode Tactical Brevity Format (`BrevityCodec`)

Every structured operational report (`SITREP`, `SALUTE`, `MEDEVAC9`, `WXOBS`, `COMMSCHK`, `BEACON`) compiles deterministically from a single `BrevityReport` struct into both a compact binary frame and an uppercase HF CW burst.

### 1.1 Compact Binary Wire Frame (`MESHTASTIC`, `MESHCORE`, `IP_MANET` — Max 180 Bytes)

```text
+--------+---------+----------+-----------+------------+-------------+----------+---------+
| Magic  | Version | MsgType  | Priority  | Flags/OPSEC| Timestamp   | Payload  | CRC-16  |
| 2B     | 1B      | 1B       | 1B        | 1B         | 4B (uint32) | 0..168B  | 2B      |
| "OC"   | 0x01    | 0x01..06 | 0x00..03  | bitfield   | epoch_sec   | packed   | CCITT   |
+--------+---------+----------+-----------+------------+-------------+----------+---------+
```

| Offset | Field | Size | Encoding | Notes |
|---|---|---|---|---|
| `0..1` | `Magic` | 2 B | ASCII `"OC"` (`0x4F 0x43`) | Frame identifier |
| `2` | `Version` | 1 B | `0x01` | Protocol version 1 |
| `3` | `MsgType` | 1 B | `0x01`..`0x06` | `0x01=SITREP`, `0x02=SALUTE`, `0x03=MEDEVAC9`, `0x04=WXOBS`, `0x05=COMMSCHK`, `0x06=BEACON` |
| `4` | `Priority` | 1 B | `0x00`..`0x03` | `0=ROUTINE`, `1=PRIORITY`, `2=IMMEDIATE`, `3=FLASH` |
| `5` | `Flags` | 1 B | Bitfield | `bit 0`: OPSEC Position Redacted (`0x01`); `bit 1`: Lat/Lon Present (`0x02`) |
| `6..9` | `Timestamp` | 4 B | `uint32_t` big-endian | UTC Unix epoch seconds |
| `10..17` | `Lat / Lon` | 8 B | 2x `int32_t` big-endian | Fixed-point `deg * 1e7`; **zeroed (`0, 0`) when OPSEC bit 0 is set** |
| `18..N` | `Packed Fields` | Variable | Length-prefixed strings + compact ints | `uint16_t` personnel, `uint8_t` fuel/water/battery %, status byte |
| `N+1..N+2` | `CRC-16` | 2 B | `uint16_t` big-endian | CRC-16-CCITT (`poly=0x1021`, `init=0xFFFF`) over bytes `[0..N]` |

### 1.2 HF CW / Plain-Text Brevity Format (`HF_CW` via `KiloCW` — Max 120 Chars)

Strictly uppercase ASCII, zero slow Morse punctuation, terminated with `AR K`:

- **SITREP:**
  `DE KD8UFZ SITREP P1 GRD EM79PR PERS 04 STAT GREEN FUEL 80 H2O 90 COMMS P-OK A-OK MSG BASECAMP SECURE AR K`
- **SALUTE:**
  `DE KD8UFZ SALUTE S-2VEH A-CONVOY L-EM79PR U-UNK T-1230Z E-NONE AR K`
- **WXOBS:**
  `DE KD8UFZ WXOBS GRD EM79PR TEMP 18C BARO 1016MB WIND 270/12KT SKY OVC AR K`
- **MEDEVAC9:**
  `DE KD8UFZ MEDEVAC9 L1 EM79PR L2 KD8UFZ L3 URGENT L4 NONE L5 1L AR K`

---

## 2. Serial Radio Framing

### 2.1 Meshtastic Streaming Serial (`0x94 0xC3`)
- Frame layout: `[0x94][0xC3][LEN_MSB][LEN_LSB][PAYLOAD <= 512B]`
- Encodes Protobuf-lite `ToRadio { packet: MeshPacket { to, channel, decoded: Data { portnum=TEXT_MESSAGE_APP(1), payload } } }`.
- Decodes `FromRadio` frames containing `MeshPacket` (text/binary payload + `rx_snr`, `rx_rssi`, `hop_limit`) and `NodeInfo` (`long_name`, `short_name`, `battery_level`).

### 2.2 MeshCore Companion Serial (`0x3C` / `0x3E`)
- Outbound (App -> Radio): `[0x3C '<'][LEN_LSB][LEN_MSB][CMD_BYTE][PAYLOAD]`
  - `0x01`: `CMD_APP_START`
  - `0x02`: `CMD_SEND_TXT_MSG`
  - `0x03`: `CMD_SEND_CHANNEL_TXT_MSG`
  - `0x04`: `CMD_GET_CONTACTS`
  - `0x0A`: `CMD_SYNC_NEXT_MESSAGE`
- Inbound (Radio -> App): `[0x3E '>'][LEN_LSB][LEN_MSB][RESP_BYTE][PAYLOAD]`

---

## 3. IP MANET UDP Protocol (`239.255.77.88:57788`)

- **Discovery Beacons:** Sent every 10s (hard-suppressed under `EMCON_SILENT` / `RECEIVE_ONLY`) with `{type:"BEACON", callsign, node_id, role, ip, link_snr, emcon_level, crc32}`.
- **Reliable Messaging:** Sequence-numbered `MSG` envelopes with IEEE `CRC32` checksum; receivers immediately reply with `ACK {seq, msg_id}`; senders retry up to 3 times with backoff before triggering `PaceRouter` failover.
