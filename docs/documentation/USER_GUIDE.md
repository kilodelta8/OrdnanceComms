<!--
  @file        docs/USER_GUIDE.md
  @brief       Super-Simple Visual User Guide for OrdnanceComms
  @author      John S. Durham
  @date        2026-12-12
  @version     0.2.0-alpha
  @copyright   GNU General Public License v3.0 (GPL-3.0)
-->

# OrdnanceComms — Super-Simple User Guide

> **⚠️ UNDER DEVELOPMENT — USE / INSTALL AT YOUR OWN RISK**
> This software is actively under development. Features may be incomplete, unstable, or subject to breaking changes. Use, build, or install at your own risk.

> **🔄 CHECK BACK SOON AND OFTEN**
> Updates, fixes, and new features are regularly being pushed to new versions and Git release tags. Check back frequently for the latest releases.

> **🧪 LOOKING FOR TESTERS**
> We are actively looking for community testers to help break, verify, and improve the Ordnance Ecosystem. If you'd like to contribute test reports, explore the projects here:
> - **OrdnanceOS:** [https://kilodelta8.github.io/OrdnanceOS/](https://kilodelta8.github.io/OrdnanceOS/) (Source: [github.com/kilodelta8/OrdnanceOS](https://github.com/kilodelta8/OrdnanceOS))
> - **KiloCW:** [https://kilodelta8.github.io/KiloCW/](https://kilodelta8.github.io/KiloCW/) (Source: [github.com/kilodelta8/KiloCW](https://github.com/kilodelta8/KiloCW))

Think of **OrdnanceComms** like a **walkie-talkie switchboard** on your computer.  
You type a message once, and OrdnanceComms picks the best radio or network to send it through.

---

## 1. What Are the 4 Radios (Transports)?

```text
+-----------------------------------------------------------------------+
|                       YOUR MESSAGE ("HELLO!")                         |
+-----------------------------------------------------------------------+
         |                  |                  |                  |
         v                  v                  v                  v
  [ 1. IP MANET ]   [ 2. MESHTASTIC ]   [ 3. MESHCORE ]    [ 4. HF CW ]
  Fast Wi-Fi/Mesh    Long-Range LoRa     LoRa Mesh Net     Morse Code
  (Short/Medium)     (Miles away)        (Miles away)      (Hundreds of mi)
```

1. **IP MANET (Blue/Green):** Like super-strong Wi-Fi between computers and tactical IP radios. Best for fast messages when close by.
2. **MESHTASTIC (Green):** Uses a small USB LoRa radio (`~$11` board) to bounce text messages mile-by-mile without cell towers or internet.
3. **MESHCORE (Green):** Another LoRa radio network using a USB LoRa stick for hopping text messages across nodes.
4. **HF CW (Amber):** Connects to **KiloCW** to turn your words into **Morse code beeps** over ham radio so they can travel hundreds of miles.

---

## 2. The Traffic Light at the Top (EMCON)

At the top of the screen is your **EMCON** safety light. It tells your radios whether they are allowed to talk out loud:

* **GREEN (`EMCON-NORMAL`):** **Go!** All radios can send and receive normally.
* **YELLOW (`EMCON-LOW`):** **Whisper!** Automatic background pings stop, so you only transmit when you press Send.
* **RED (`EMCON-SILENT`):** **Shhh! Radio Silence!** Every transmitter is locked. You can still *listen*, but nothing leaves your computer.

---

## 3. Map of the Screen

```text
+------------------------------------------------------------------------+
| [KD8UFZ]  [EMCON: GREEN]   [IP-MANET] [MESHTASTIC] [MESHCORE] [HF-CW]  |
+-------------------+----------------------------------------------------+
| CHANNELS          | MESSAGE SCREEN                                     |
|  # PRIMARY        |                                                    |
|  # EMERGENCY      |  KD8UFZ -> ALL [IP_MANET]  12:01 UTC               |
|  # INTEL          |  "BASECAMP SET UP AND READY"   [ACKED ✓]           |
|  # KILOCW-HF      |                                                    |
|                   |  N8ABC -> ALL [MESHTASTIC] 12:03 UTC               |
| PEOPLE NEARBY     |  "COPY THAT, ON MY WAY"                            |
|  * N8ABC (-6 dB)  |                                                    |
+-------------------+----------------------------------------------------+
| Route: [AUTO PACE v]   [SITREP (Ctrl+B)]   [ Type message... ] [SEND]  |
+------------------------------------------------------------------------+
```

* **Top Bar:** Shows your Callsign, your Traffic Light (`EMCON`), and which radios are plugged in (bright green = ready; dark green = unplugged or turned off).
* **Left Box:**
  * **Channels:** Pick `#PRIMARY` for normal talk or `#EMERGENCY` for urgent help.
  * **People Nearby:** Shows other radios around you. Click a person's name to message *only* them.
* **Middle Box:** Shows every message sent and received, plus a checkmark (`ACKED`) when the other radio got it.
* **Bottom Box:** Where you pick your radio (`AUTO PACE`), type your message, and press **Send** (or `Ctrl + Enter`).

---

## 4. How to Send Your First Message (3 Easy Steps)

1. **Click `#PRIMARY`** on the left side.
2. **Type your message** in the bottom box (example: `HELLO WORLD`).
3. **Press `Ctrl + Enter`** (or click **Send**).

That's it! If **AUTO PACE** is selected, OrdnanceComms automatically picks the best working radio for you.

---

## 5. How to Send a Quick Report (`SITREP`)

Instead of typing a long story, press **`Ctrl + B`** to open the **Quick Report Box**:

1. Pick **SITREP** (Situation Report).
2. Type your map grid (like `EM79PR`), pick **GREEN** (all good), and write a short note (`ALL CLEAR`).
3. Click **Transmit**. OrdnanceComms automatically shrinks it into a tiny packet so even a weak radio can send it!

---

## 6. Magic Keyboard Shortcuts

| Keys to Press | What It Does |
| :--- | :--- |
| **`Ctrl + Enter`** | **Send** your message right now |
| **`Ctrl + B`** | Open the **Quick Report (`SITREP`)** box |
| **`Ctrl + 0`** | Let **AUTO PACE** pick the best radio for you |
| **`Ctrl + 1`** | Use **IP MANET** only |
| **`Ctrl + 2`** | Use **Meshtastic** only |
| **`Ctrl + 3`** | Use **MeshCore** only |
| **`Ctrl + 4`** | Use **HF CW (Morse Code)** only |
| **`Esc`** | Close a pop-up box |