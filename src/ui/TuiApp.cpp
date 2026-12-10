/**
 * @file        src/ui/TuiApp.cpp
 * @brief       FTXUI reactive terminal UI with Ctrl+B Brevity Composer and EMCON lockout banner.
 * @author      John S. Durham
 * @date        2026-12-10
 * @version     0.2.0-alpha
 * @copyright   GNU General Public License v3.0 (GPL-3.0)
 *
 * @details
 * Mirrors the desktop GUI 3-pane tactical layout for headless Raspberry Pi field nodes,
 * SSH sessions, and TTY consoles, featuring live EMCON badges, transport pills, active peer
 * roster, and Ctrl+B BrevityCodec live binary (<=180B) & HF CW (<=120c) preview composer.
 *
 * @see         https://kilodelta8.github.io/OrdnanceComms/
 * @ingroup     OrdnanceComms
 */

#include "ordnance/comms/ui/TuiApp.hpp"

#include "ordnance/comms/protocol/BrevityCodec.hpp"

#include <atomic>
#include <chrono>
#include <iostream>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#ifdef ORDNANCE_HAS_TUI
#include <ftxui/component/component.hpp>
#include <ftxui/component/event.hpp>
#include <ftxui/component/screen_interactive.hpp>
#include <ftxui/dom/elements.hpp>
#include <ftxui/screen/color.hpp>
#endif

namespace ordnance::comms {

TuiApp::TuiApp(std::shared_ptr<PaceRouter> router) : router_(std::move(router)) {}

#ifndef ORDNANCE_HAS_TUI

int TuiApp::run() {
    std::cerr << "[OrdnanceComms] TUI support was disabled at build time (ORDNANCE_ENABLE_TUI=OFF).\n";
    return 1;
}

#else

namespace {

const ftxui::Color kSlateBg = ftxui::Color::RGB(0x12, 0x14, 0x12);
const ftxui::Color kOlivePrimary = ftxui::Color::RGB(0x55, 0x6B, 0x2F);
const ftxui::Color kOliveDark = ftxui::Color::RGB(0x4B, 0x53, 0x20);
const ftxui::Color kAmber = ftxui::Color::RGB(0xFF, 0xB0, 0x00);
const ftxui::Color kGreen = ftxui::Color::RGB(0x33, 0xCC, 0x66);
const ftxui::Color kRed = ftxui::Color::RGB(0xCC, 0x22, 0x22);
const ftxui::Color kCyan = ftxui::Color::RGB(0x44, 0xBB, 0xCC);
const ftxui::Color kMuted = ftxui::Color::RGB(0x8A, 0x94, 0x86);

ftxui::Color transportColor(TransportType t) {
    switch (t) {
        case TransportType::IP_MANET: return kGreen;
        case TransportType::MESHTASTIC: return kCyan;
        case TransportType::MESHCORE: return kOlivePrimary;
        case TransportType::HF_CW: return kAmber;
        default: return kMuted;
    }
}

}  // namespace

int TuiApp::run() {
    using namespace ftxui;

    auto screen = ScreenInteractive::Fullscreen();

    std::vector<std::string> channel_names = {
        "PRIMARY", "EMERGENCY", "OPSEC", "WX-INTEL", "LOGISTICS", "KILOCW-HF"
    };
    int selected_channel_idx = 0;

    std::vector<std::string> transport_labels = {
        "AUTO PACE", "IP MANET", "MESHTASTIC", "MESHCORE", "HF CW"
    };
    std::vector<TransportType> transport_values = {
        TransportType::AUTO_PACE,
        TransportType::IP_MANET,
        TransportType::MESHTASTIC,
        TransportType::MESHCORE,
        TransportType::HF_CW
    };
    int selected_transport_idx = 0;

    std::vector<std::string> priority_labels = {"ROUTINE", "PRIORITY", "IMMEDIATE", "FLASH"};
    std::vector<Priority> priority_values = {
        Priority::ROUTINE, Priority::PRIORITY, Priority::IMMEDIATE, Priority::FLASH
    };
    int selected_priority_idx = 0;

    bool attach_gps = false;
    bool show_brevity = false;
    int brevity_type_idx = 0;
    std::vector<std::string> brevity_tabs = {"SITREP", "SALUTE", "MEDEVAC-9", "WX-OBS", "COMMS-CHECK"};
    std::string brevity_notes = "BASECAMP SECURE";
    std::string compose_text;
    std::string status_banner = "READY — [Tab] Focus | [F1-F5] Transport | [Ctrl+B] Brevity | [Enter] TX | [Esc] EMCON | [Ctrl+Q] Quit";

    auto buildActiveBrevity = [&]() {
        constexpr BrevityType map_types[] = {
            BrevityType::SITREP, BrevityType::SALUTE, BrevityType::MEDEVAC9,
            BrevityType::WXOBS, BrevityType::COMMSCHK
        };
        BrevityReport rep;
        rep.type = map_types[static_cast<std::size_t>(brevity_type_idx)];
        rep.priority = priority_values[static_cast<std::size_t>(selected_priority_idx)];
        rep.callsign = router_->config().op.callsign;
        rep.grid_square = router_->config().op.grid_square;
        rep.position = router_->currentGpsFix();
        rep.opsec_redacted = router_->opsecRedactGps();
        rep.personnel_count = 4;
        rep.fuel_pct = 80;
        rep.water_pct = 90;
        rep.notes = brevity_notes;
        return rep;
    };

    auto doSend = [&]() {
        if (compose_text.empty()) return;
        const std::string ch = channel_names[static_cast<std::size_t>(selected_channel_idx)];
        CommsMessage msg;
        msg.sender_callsign = router_->config().op.callsign;
        msg.recipient = "ALL";
        msg.channel = ch;
        msg.preferred_transport = transport_values[static_cast<std::size_t>(selected_transport_idx)];
        msg.priority = priority_values[static_cast<std::size_t>(selected_priority_idx)];
        msg.payload = compose_text;
        if (attach_gps && !router_->opsecRedactGps()) {
            msg.position = router_->currentGpsFix();
        }
        const CommsMessage result = router_->sendMessage(std::move(msg));
        if (result.state == DeliveryState::BLOCKED_EMCON) {
            status_banner = "TX HARD-BLOCKED: EMCON LOCKOUT ACTIVE (" + router_->emconGuard()->levelString() + ")";
        } else if (result.state == DeliveryState::FAILED) {
            status_banner = "TX QUEUED IN OUTBOX — NO AVAILABLE TRANSPORT";
        } else {
            status_banner = "TX SENT VIA " + toString(result.actual_transport) + " [" + result.msg_id + "]";
            compose_text.clear();
        }
    };

    auto channel_menu = Menu(&channel_names, &selected_channel_idx);
    auto transport_toggle = Toggle(&transport_labels, &selected_transport_idx);
    auto priority_toggle = Toggle(&priority_labels, &selected_priority_idx);
    auto brevity_toggle = Toggle(&brevity_tabs, &brevity_type_idx);

    InputOption input_opt;
    input_opt.on_enter = doSend;
    input_opt.placeholder = "Enter tactical message (Enter to TX)...";
    auto compose_input = Input(&compose_text, input_opt);

    auto send_btn = Button(" [TX SEND] ", doSend);
    auto gps_cb = Checkbox("GPS", &attach_gps);
    auto brevity_btn = Button(" BREVITY(Ctrl+B) ", [&] { show_brevity = !show_brevity; });
    auto brevity_send_btn = Button(" [TX BREVITY] ", [&] {
        const auto rep = buildActiveBrevity();
        const std::string ch = channel_names[static_cast<std::size_t>(selected_channel_idx)];
        const auto res = router_->sendBrevityReport(
            rep, ch, transport_values[static_cast<std::size_t>(selected_transport_idx)]);
        status_banner = "BREVITY [" + toString(res.state) + "] VIA " + toString(res.actual_transport);
        show_brevity = false;
    });
    auto brevity_load_btn = Button(" [LOAD] ", [&] {
        compose_text = BrevityCodec::encodeCwBrevity(buildActiveBrevity(), router_->opsecRedactGps());
        show_brevity = false;
    });
    auto brevity_bar = Container::Horizontal({brevity_toggle, brevity_load_btn, brevity_send_btn});

    auto controls_row = Container::Horizontal({
        transport_toggle,
        priority_toggle,
        gps_cb,
        brevity_btn,
        send_btn
    });

    auto root_container = Container::Vertical({
        channel_menu,
        controls_row,
        brevity_bar,
        compose_input
    });

    std::atomic<bool> alive{true};
    std::thread bg_poll([&]() {
        while (alive.load()) {
            router_->pollAll();
            if (auto emcon = router_->emconGuard()) {
                emcon->refreshFromFile();
            }
            screen.PostEvent(Event::Custom);
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
        }
    });

    auto renderer = Renderer(root_container, [&]() {
        const auto& cfg = router_->config();
        const auto emcon = router_->emconGuard();
        const bool tx_ok = emcon ? emcon->isTxAllowed() : true;
        const EmconLevel lvl = emcon ? emcon->level() : EmconLevel::NORMAL;

        Element emcon_badge;
        if (lvl == EmconLevel::SILENT || lvl == EmconLevel::RECEIVE_ONLY) {
            emcon_badge = text(" " + toString(lvl) + " [TX LOCKED] ") | bold | color(Color::White) | bgcolor(kRed);
        } else if (lvl == EmconLevel::LOW) {
            emcon_badge = text(" EMCON-LOW ") | bold | color(Color::Black) | bgcolor(kAmber);
        } else {
            emcon_badge = text(" EMCON-NORMAL ") | bold | color(Color::Black) | bgcolor(kGreen);
        }

        const auto metrics = router_->allTransportMetrics();
        auto makePill = [&](TransportType t, const std::string& label) {
            auto it = metrics.find(t);
            const bool up = (it != metrics.end() && it->second.is_connected && it->second.is_enabled);
            return text(" " + label + (up ? ":UP " : ":OFF ")) |
                   bold |
                   color(up ? Color::Black : kMuted) |
                   bgcolor(up ? transportColor(t) : Color::RGB(0x22, 0x26, 0x22));
        };

        auto top_bar = hbox({
            text(" ORDNANCE COMMS v" ORDNANCE_COMMS_VERSION " ") | bold | color(kAmber) | bgcolor(kOliveDark),
            text("  "),
            text(cfg.op.callsign + " [" + cfg.op.grid_square + "] ") | bold | color(Color::White),
            emcon_badge,
            filler(),
            makePill(TransportType::IP_MANET, "IP-MANET"),
            text(" "),
            makePill(TransportType::MESHTASTIC, "MESHTASTIC"),
            text(" "),
            makePill(TransportType::MESHCORE, "MESHCORE"),
            text(" "),
            makePill(TransportType::HF_CW, "KiloCW")
        }) | bgcolor(Color::RGB(0x1A, 0x1E, 0x1A));

        Elements peer_lines;
        const auto peers = router_->storage() ? router_->storage()->getPeers() : std::vector<PeerInfo>{};
        if (peers.empty()) {
            peer_lines.push_back(text(" (no active peers)") | color(kMuted));
        } else {
            for (const auto& p : peers) {
                std::ostringstream oss;
                oss << " " << p.callsign << " [" << toString(p.transport) << "] "
                    << static_cast<int>(p.snr_db) << "dB " << p.rssi_dbm << "dBm";
                peer_lines.push_back(text(oss.str()) | color(transportColor(p.transport)));
            }
        }

        auto sidebar = vbox({
            text(" CHANNELS") | bold | color(kAmber),
            separator(),
            channel_menu->Render() | size(HEIGHT, EQUAL, 7),
            separator(),
            text(" ACTIVE PEERS (" + std::to_string(peers.size()) + ")") | bold | color(kAmber),
            separator(),
            vbox(std::move(peer_lines)) | flex
        }) | borderStyled(LIGHT, kOlivePrimary) | size(WIDTH, EQUAL, 28);

        const std::string active_ch = channel_names[static_cast<std::size_t>(selected_channel_idx)];
        const auto messages = router_->storage()
                                  ? router_->storage()->getMessagesByChannel(active_ch, 50)
                                  : std::vector<CommsMessage>{};

        Elements msg_rows;
        if (messages.empty()) {
            msg_rows.push_back(text(" No traffic logged on #" + active_ch) | color(kMuted));
        } else {
            for (const auto& m : messages) {
                Color state_col = kMuted;
                if (m.state == DeliveryState::ACKED || m.state == DeliveryState::RX_RECEIVED) state_col = kGreen;
                else if (m.state == DeliveryState::TX_SENT) state_col = kAmber;
                else if (m.state == DeliveryState::BLOCKED_EMCON || m.state == DeliveryState::FAILED) state_col = kRed;

                auto header = hbox({
                    text("[" + formatUtcTimestamp(m.timestamp_utc) + "] ") | color(kMuted),
                    text(m.sender_callsign) | bold | color(m.is_inbound ? kCyan : kAmber),
                    text(" -> " + m.recipient + " "),
                    text("[" + toString(m.actual_transport) + "]") | bold | color(transportColor(m.actual_transport)),
                    text(" "),
                    text("(" + toString(m.state) + ")") | color(state_col)
                });
                auto body = text("  " + m.payload) | color(Color::White);
                msg_rows.push_back(vbox({header, body}));
            }
        }

        auto feed = vbox({
            hbox({
                text(" #" + active_ch) | bold | color(kAmber),
                filler(),
                text("PACE: "),
                text(toString(transport_values[static_cast<std::size_t>(selected_transport_idx)])) | bold | color(kGreen)
            }),
            separator(),
            vbox(std::move(msg_rows)) | yframe | flex
        }) | borderStyled(LIGHT, kOlivePrimary) | flex;

        Elements compose_elems;
        if (!tx_ok) {
            compose_elems.push_back(
                text(" !! EMCON TX LOCKOUT ACTIVE (" + toString(lvl) + ") — OUTBOUND TRANSMISSIONS HARD-BLOCKED !! ") |
                bold | center | color(Color::White) | bgcolor(kRed));
        }
        compose_elems.push_back(hbox({
            text(" TX: ") | bold | color(kAmber),
            transport_toggle->Render(),
            text(" | PRI: ") | bold | color(kAmber),
            priority_toggle->Render(),
            text(" | "),
            gps_cb->Render(),
            text(" "),
            brevity_btn->Render(),
            filler(),
            send_btn->Render()
        }));
        if (show_brevity) {
            const auto rep = buildActiveBrevity();
            const auto bin = BrevityCodec::encodeBinary(rep, router_->opsecRedactGps());
            const std::string cw = BrevityCodec::encodeCwBrevity(rep, router_->opsecRedactGps());
            compose_elems.push_back(hbox({
                text(" BREVITY: ") | bold | color(kAmber),
                brevity_bar->Render(),
                text("  BIN:" + std::to_string(bin.size()) + "/180B  CW:" + std::to_string(cw.size()) + "/120c") | color(kCyan)
            }));
            compose_elems.push_back(text(" PREVIEW: " + cw) | color(kAmber));
        }
        compose_elems.push_back(hbox({
            text(" MSG> ") | bold | color(kGreen),
            compose_input->Render() | flex
        }));
        compose_elems.push_back(text(" " + status_banner) | color(kMuted));

        auto compose_deck = vbox(std::move(compose_elems)) | borderStyled(LIGHT, tx_ok ? kOlivePrimary : kRed);

        return vbox({
            top_bar,
            hbox({sidebar, feed}) | flex,
            compose_deck
        }) | bgcolor(kSlateBg);
    });

    auto app = CatchEvent(renderer, [&](Event event) {
        if (event == Event::Character('\x11')) {  // Ctrl+Q
            screen.Exit();
            return true;
        }
        if (event == Event::Character('\x02')) {  // Ctrl+B
            show_brevity = !show_brevity;
            return true;
        }
        if (event == Event::Escape) {
            compose_text.clear();
            show_brevity = false;
            if (auto emcon = router_->emconGuard()) {
                emcon->refreshFromFile();
                status_banner = "EMCON CHECK: " + emcon->levelString() +
                                (emcon->isTxAllowed() ? " (TX ALLOWED)" : " (TX LOCKED)");
            }
            return true;
        }
        if (event == Event::F1) { selected_transport_idx = 1; return true; }
        if (event == Event::F2) { selected_transport_idx = 2; return true; }
        if (event == Event::F3) { selected_transport_idx = 3; return true; }
        if (event == Event::F4) { selected_transport_idx = 4; return true; }
        if (event == Event::F5) { selected_transport_idx = 0; return true; }
        return false;
    });

    screen.Loop(app);
    alive.store(false);
    if (bg_poll.joinable()) {
        bg_poll.join();
    }
    return 0;
}

#endif

}  // namespace ordnance::comms
