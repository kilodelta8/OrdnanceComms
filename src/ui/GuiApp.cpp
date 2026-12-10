/**
 * @file        src/ui/GuiApp.cpp
 * @brief       Dear ImGui + SDL2/OpenGL desktop UI with structured Ctrl+B Brevity Composer modal.
 * @author      John S. Durham
 * @date        2026-12-10
 * @version     0.2.0-alpha
 * @copyright   GNU General Public License v3.0 (GPL-3.0)
 *
 * @details
 * Implements the OrdnanceOS olive-drab / phosphor-amber / slate tactical desktop interface
 * with real-time EMCON lockouts, transport health pills, peer telemetry roster, keyboard-first
 * shortcuts (Ctrl+0..4, Ctrl+B, Ctrl+Enter, Esc, Tab), and live BrevityCodec binary (<=180B)
 * & HF CW (<=120c) preview composer.
 *
 * @see         https://kilodelta8.github.io/OrdnanceComms/
 * @ingroup     OrdnanceComms
 */

#include "ordnance/comms/ui/GuiApp.hpp"

#include "ordnance/comms/protocol/BrevityCodec.hpp"
#include "ordnance/comms/ui/EmbeddedIcon.hpp"

#include <array>
#include <cstring>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#ifdef ORDNANCE_HAS_GUI
#include <SDL.h>
#if defined(__APPLE__)
#include <OpenGL/gl3.h>
#else
#include <GL/gl.h>
#endif
#include "imgui.h"
#include "imgui_impl_opengl3.h"
#include "imgui_impl_sdl2.h"
#endif

namespace ordnance::comms {

GuiApp::GuiApp(std::shared_ptr<PaceRouter> router) : router_(std::move(router)) {}

#ifndef ORDNANCE_HAS_GUI

int GuiApp::run() {
    std::cerr << "[OrdnanceComms] GUI support was disabled at build time (ORDNANCE_ENABLE_GUI=OFF).\n";
    return 1;
}

#else

namespace {

constexpr ImVec4 kColSlateBg{0.071f, 0.078f, 0.071f, 1.00f};       // #121412
constexpr ImVec4 kColSurface{0.110f, 0.129f, 0.110f, 1.00f};       // #1C211C
constexpr ImVec4 kColOliveDark{0.294f, 0.325f, 0.125f, 1.00f};     // #4B5320
constexpr ImVec4 kColOliveBright{0.333f, 0.420f, 0.184f, 1.00f};   // #556B2F
constexpr ImVec4 kColAmber{1.000f, 0.690f, 0.000f, 1.00f};         // #FFB000
constexpr ImVec4 kColGreen{0.200f, 0.800f, 0.400f, 1.00f};         // #33CC66
constexpr ImVec4 kColRed{0.800f, 0.133f, 0.133f, 1.00f};           // #CC2222
constexpr ImVec4 kColCyan{0.267f, 0.733f, 0.800f, 1.00f};          // #44BBCC
constexpr ImVec4 kColText{0.890f, 0.910f, 0.870f, 1.00f};
constexpr ImVec4 kColMuted{0.550f, 0.600f, 0.540f, 1.00f};

void applyOrdnanceStyle() {
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = 3.0f;
    style.FrameRounding = 3.0f;
    style.ChildRounding = 3.0f;
    style.FramePadding = ImVec2(8.0f, 6.0f);
    style.ItemSpacing = ImVec2(8.0f, 6.0f);
    style.WindowBorderSize = 1.0f;
    style.FrameBorderSize = 1.0f;

    ImVec4* c = style.Colors;
    c[ImGuiCol_Text] = kColText;
    c[ImGuiCol_TextDisabled] = kColMuted;
    c[ImGuiCol_WindowBg] = kColSlateBg;
    c[ImGuiCol_ChildBg] = kColSurface;
    c[ImGuiCol_PopupBg] = kColSurface;
    c[ImGuiCol_Border] = kColOliveDark;
    c[ImGuiCol_FrameBg] = ImVec4(0.14f, 0.17f, 0.14f, 1.00f);
    c[ImGuiCol_FrameBgHovered] = kColOliveDark;
    c[ImGuiCol_FrameBgActive] = kColOliveBright;
    c[ImGuiCol_TitleBg] = kColSurface;
    c[ImGuiCol_TitleBgActive] = kColOliveDark;
    c[ImGuiCol_Button] = kColOliveDark;
    c[ImGuiCol_ButtonHovered] = kColOliveBright;
    c[ImGuiCol_ButtonActive] = kColAmber;
    c[ImGuiCol_Header] = kColOliveDark;
    c[ImGuiCol_HeaderHovered] = kColOliveBright;
    c[ImGuiCol_HeaderActive] = kColOliveBright;
    c[ImGuiCol_Tab] = kColSurface;
    c[ImGuiCol_TabHovered] = kColOliveBright;
    c[ImGuiCol_TabSelected] = kColOliveDark;
    c[ImGuiCol_CheckMark] = kColAmber;
    c[ImGuiCol_Separator] = kColOliveDark;
}

ImVec4 colorForTransport(TransportType t) {
    switch (t) {
        case TransportType::IP_MANET: return kColGreen;
        case TransportType::MESHTASTIC: return kColCyan;
        case TransportType::MESHCORE: return kColOliveBright;
        case TransportType::HF_CW: return kColAmber;
        default: return kColMuted;
    }
}

void drawStatusPill(const char* label, bool connected, ImVec4 active_color) {
    const ImVec4 bg = connected ? active_color : ImVec4(0.18f, 0.20f, 0.18f, 1.0f);
    const ImVec4 fg = connected ? ImVec4(0.05f, 0.06f, 0.05f, 1.0f) : kColMuted;
    ImGui::PushStyleColor(ImGuiCol_Button, bg);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, bg);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, bg);
    ImGui::PushStyleColor(ImGuiCol_Text, fg);
    std::string txt = std::string(label) + (connected ? " [UP]" : " [OFF]");
    ImGui::SmallButton(txt.c_str());
    ImGui::PopStyleColor(4);
}

struct BrevityModalState {
    bool open_requested{false};
    int active_tab{0};  // 0=SITREP, 1=SALUTE, 2=MEDEVAC9, 3=WXOBS, 4=COMMSCHK
    int status_idx{0};
    int pers{4};
    int fuel{80};
    int water{90};
    int battery{95};
    int wx_temp{18};
    int wx_baro{1016};
    int wx_wind_deg{270};
    int wx_wind_kt{12};
    std::array<char, 16> grid{};
    std::array<char, 32> comms{"P-OK A-OK"};
    std::array<char, 24> salute_size{"2VEH"};
    std::array<char, 32> salute_act{"CONVOY"};
    std::array<char, 24> salute_unit{"UNK"};
    std::array<char, 32> salute_equip{"NONE"};
    std::array<char, 24> med_urg{"URGENT"};
    std::array<char, 24> med_equip{"NONE"};
    std::array<char, 24> med_pat{"1L"};
    std::array<char, 16> wx_sky{"OVC"};
    std::array<char, 96> notes{"BASECAMP SECURE"};
};

}  // namespace

int GuiApp::run() {
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER) != 0) {
        std::cerr << "[OrdnanceComms] SDL_Init failed: " << SDL_GetError() << "\n";
        return 1;
    }

#if defined(__APPLE__)
    const char* glsl_version = "#version 150";
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
#else
    const char* glsl_version = "#version 130";
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, 0);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
#endif

    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);

    SDL_Window* window = SDL_CreateWindow(
        "OrdnanceComms v" ORDNANCE_COMMS_VERSION " — Tactical Multi-Transport Router",
        SDL_WINDOWPOS_CENTERED,
        SDL_WINDOWPOS_CENTERED,
        1280,
        820,
        SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
    if (!window) {
        std::cerr << "[OrdnanceComms] SDL_CreateWindow failed: " << SDL_GetError() << "\n";
        SDL_Quit();
        return 1;
    }

    // Apply embedded 64x64 RGBA native OS window/dock/taskbar icon (zero external file dependency)
    {
        SDL_Surface* icon_surf = SDL_CreateRGBSurfaceWithFormatFrom(
            const_cast<uint8_t*>(ui::kAppIconRgba64x64),
            ui::kAppIconWidth,
            ui::kAppIconHeight,
            32,
            ui::kAppIconWidth * 4,
            SDL_PIXELFORMAT_RGBA32);
        if (icon_surf) {
            SDL_SetWindowIcon(window, icon_surf);
            SDL_FreeSurface(icon_surf);
        }
    }

    SDL_GLContext gl_ctx = SDL_GL_CreateContext(window);
    SDL_GL_MakeCurrent(window, gl_ctx);
    SDL_GL_SetSwapInterval(1);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    applyOrdnanceStyle();

    ImGui_ImplSDL2_InitForOpenGL(window, gl_ctx);
    ImGui_ImplOpenGL3_Init(glsl_version);

    const std::vector<std::string> channels = {
        "PRIMARY", "EMERGENCY", "OPSEC", "WX-INTEL", "LOGISTICS", "KILOCW-HF"
    };
    int active_channel = 0;

    const char* transport_items[] = {"AUTO PACE", "IP MANET", "MESHTASTIC", "MESHCORE", "HF CW"};
    const TransportType transport_vals[] = {
        TransportType::AUTO_PACE,
        TransportType::IP_MANET,
        TransportType::MESHTASTIC,
        TransportType::MESHCORE,
        TransportType::HF_CW
    };
    int selected_transport = 0;

    const char* priority_items[] = {"ROUTINE", "PRIORITY", "IMMEDIATE", "FLASH"};
    const Priority priority_vals[] = {
        Priority::ROUTINE, Priority::PRIORITY, Priority::IMMEDIATE, Priority::FLASH
    };
    int selected_priority = 0;

    bool attach_gps = false;
    BrevityModalState brevity;
    std::snprintf(brevity.grid.data(), brevity.grid.size(), "%s", router_->config().op.grid_square.c_str());

    std::array<char, 1024> compose_buf{};
    std::string footer_notice = "Keyboard: Ctrl+1..4 Transport | Ctrl+B Brevity Modal | Ctrl+Enter TX | Esc EMCON Check";

    Uint64 last_poll_ticks = SDL_GetTicks64();
    bool running = true;

    auto sendCurrent = [&]() {
        if (compose_buf[0] == '\0') return;
        CommsMessage msg;
        msg.sender_callsign = router_->config().op.callsign;
        msg.recipient = "ALL";
        msg.channel = channels[static_cast<std::size_t>(active_channel)];
        msg.preferred_transport = transport_vals[selected_transport];
        msg.priority = priority_vals[selected_priority];
        msg.payload = std::string(compose_buf.data());
        if (attach_gps && !router_->opsecRedactGps()) {
            msg.position = router_->currentGpsFix();
        }
        const CommsMessage res = router_->sendMessage(std::move(msg));
        if (res.state == DeliveryState::BLOCKED_EMCON) {
            footer_notice = "TX HARD-BLOCKED: EMCON LOCKOUT (" + router_->emconGuard()->levelString() + ")";
        } else if (res.state == DeliveryState::FAILED) {
            footer_notice = "TX QUEUED IN OUTBOX — NO LINK AVAILABLE";
        } else {
            footer_notice = "TRANSMITTED VIA " + toString(res.actual_transport) + " (" + res.msg_id + ")";
            compose_buf.fill('\0');
        }
    };

    while (running) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            ImGui_ImplSDL2_ProcessEvent(&event);
            if (event.type == SDL_QUIT) {
                running = false;
            }
            if (event.type == SDL_KEYDOWN) {
                const bool ctrl = (event.key.keysym.mod & (KMOD_CTRL | KMOD_GUI)) != 0;
                if (ctrl && event.key.keysym.sym == SDLK_0) selected_transport = 0;
                if (ctrl && event.key.keysym.sym == SDLK_1) selected_transport = 1;
                if (ctrl && event.key.keysym.sym == SDLK_2) selected_transport = 2;
                if (ctrl && event.key.keysym.sym == SDLK_3) selected_transport = 3;
                if (ctrl && event.key.keysym.sym == SDLK_4) selected_transport = 4;
                if (ctrl && event.key.keysym.sym == SDLK_b) brevity.open_requested = true;
                if (ctrl && (event.key.keysym.sym == SDLK_RETURN || event.key.keysym.sym == SDLK_KP_ENTER)) {
                    sendCurrent();
                }
                if (event.key.keysym.sym == SDLK_ESCAPE) {
                    compose_buf.fill('\0');
                    if (auto em = router_->emconGuard()) {
                        em->refreshFromFile();
                        footer_notice = "EMCON VERIFIED: " + em->levelString();
                    }
                }
            }
        }

        const Uint64 now_ticks = SDL_GetTicks64();
        if (now_ticks - last_poll_ticks >= 250) {
            router_->pollAll();
            if (auto em = router_->emconGuard()) {
                em->refreshFromFile();
            }
            last_poll_ticks = now_ticks;
        }

        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplSDL2_NewFrame();
        ImGui::NewFrame();

        const ImGuiViewport* vp = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(vp->WorkPos);
        ImGui::SetNextWindowSize(vp->WorkSize);

        constexpr ImGuiWindowFlags root_flags =
            ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse |
            ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
            ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNavFocus;

        ImGui::Begin("OrdnanceCommsRoot", nullptr, root_flags);

        const auto& cfg = router_->config();
        const auto emcon = router_->emconGuard();
        const bool tx_allowed = emcon ? emcon->isTxAllowed() : true;
        const EmconLevel emcon_lvl = emcon ? emcon->level() : EmconLevel::NORMAL;
        const auto metrics = router_->allTransportMetrics();

        ImGui::TextColored(kColAmber, "ORDNANCE COMMS v%s", ORDNANCE_COMMS_VERSION);
        ImGui::SameLine(0.0f, 16.0f);
        ImGui::Text("OP: %s [%s]", cfg.op.callsign.c_str(), cfg.op.grid_square.c_str());
        ImGui::SameLine(0.0f, 16.0f);

        ImVec4 emcon_bg = kColGreen;
        std::string emcon_label = "EMCON-NORMAL";
        if (emcon_lvl == EmconLevel::SILENT || emcon_lvl == EmconLevel::RECEIVE_ONLY) {
            emcon_bg = kColRed;
            emcon_label = toString(emcon_lvl) + " [TX LOCKED]";
        } else if (emcon_lvl == EmconLevel::LOW) {
            emcon_bg = kColAmber;
            emcon_label = "EMCON-LOW";
        }
        ImGui::PushStyleColor(ImGuiCol_Button, emcon_bg);
        ImGui::PushStyleColor(ImGuiCol_Text, emcon_lvl == EmconLevel::SILENT || emcon_lvl == EmconLevel::RECEIVE_ONLY
                                                 ? ImVec4(1, 1, 1, 1)
                                                 : ImVec4(0.05f, 0.05f, 0.05f, 1.0f));
        if (ImGui::SmallButton(emcon_label.c_str()) && emcon) {
            emcon->refreshFromFile();
        }
        ImGui::PopStyleColor(2);

        ImGui::SameLine(0.0f, 24.0f);
        auto isUp = [&](TransportType t) {
            auto it = metrics.find(t);
            return it != metrics.end() && it->second.is_enabled && it->second.is_connected;
        };
        drawStatusPill("IP-MANET", isUp(TransportType::IP_MANET), kColGreen);
        ImGui::SameLine();
        drawStatusPill("MESHTASTIC", isUp(TransportType::MESHTASTIC), kColCyan);
        ImGui::SameLine();
        drawStatusPill("MESHCORE", isUp(TransportType::MESHCORE), kColOliveBright);
        ImGui::SameLine();
        drawStatusPill("KiloCW (HF)", isUp(TransportType::HF_CW), kColAmber);

        ImGui::Separator();

        const float compose_height = 170.0f;
        const float body_height = std::max(180.0f, ImGui::GetContentRegionAvail().y - compose_height);

        // --- LEFT SIDEBAR ---
        ImGui::BeginChild("Sidebar", ImVec2(270.0f, body_height), true);
        ImGui::TextColored(kColAmber, "TACTICAL CHANNELS");
        ImGui::Separator();
        for (int i = 0; i < static_cast<int>(channels.size()); ++i) {
            const std::string label = "#" + channels[static_cast<std::size_t>(i)];
            if (ImGui::Selectable(label.c_str(), active_channel == i)) {
                active_channel = i;
                if (router_->storage()) {
                    router_->storage()->markChannelRead(channels[static_cast<std::size_t>(i)]);
                }
            }
        }

        ImGui::Spacing();
        ImGui::Separator();
        const auto peers = router_->storage() ? router_->storage()->getPeers() : std::vector<PeerInfo>{};
        ImGui::TextColored(kColAmber, "ACTIVE PEER ROSTER (%zu)", peers.size());
        ImGui::Separator();
        if (peers.empty()) {
            ImGui::TextDisabled("Listening for peers...");
        } else {
            for (const auto& p : peers) {
                ImGui::TextColored(colorForTransport(p.transport), "%s [%s]",
                                   p.callsign.c_str(), toString(p.transport).c_str());
                ImGui::TextDisabled("  SNR %.1fdB | %ddBm | %d hops",
                                    p.snr_db, p.rssi_dbm, p.hop_count);
            }
        }
        ImGui::EndChild();

        ImGui::SameLine();

        // --- CENTER MESSAGE FEED ---
        const std::string cur_ch = channels[static_cast<std::size_t>(active_channel)];
        ImGui::BeginChild("MessageFeed", ImVec2(0.0f, body_height), true);
        ImGui::TextColored(kColAmber, "#%s — MESSAGE LOG", cur_ch.c_str());
        ImGui::Separator();

        const auto messages = router_->storage()
                                  ? router_->storage()->getMessagesByChannel(cur_ch, 200)
                                  : std::vector<CommsMessage>{};
        if (messages.empty()) {
            ImGui::TextDisabled("No messages recorded on #%s.", cur_ch.c_str());
        } else {
            for (const auto& m : messages) {
                ImGui::PushID(m.msg_id.c_str());
                ImGui::TextDisabled("[%s]", formatUtcTimestamp(m.timestamp_utc).c_str());
                ImGui::SameLine();
                ImGui::TextColored(m.is_inbound ? kColCyan : kColAmber, "%s", m.sender_callsign.c_str());
                ImGui::SameLine();
                ImGui::TextDisabled("-> %s", m.recipient.c_str());
                ImGui::SameLine();
                ImGui::TextColored(colorForTransport(m.actual_transport), "[%s]",
                                   toString(m.actual_transport).c_str());
                ImGui::SameLine();

                ImVec4 st_col = kColMuted;
                if (m.state == DeliveryState::ACKED || m.state == DeliveryState::RX_RECEIVED) st_col = kColGreen;
                else if (m.state == DeliveryState::TX_SENT) st_col = kColAmber;
                else if (m.state == DeliveryState::BLOCKED_EMCON || m.state == DeliveryState::FAILED) st_col = kColRed;
                ImGui::TextColored(st_col, "(%s)", toString(m.state).c_str());

                if (m.rx_snr_db.has_value()) {
                    ImGui::SameLine();
                    ImGui::TextDisabled("SNR:%.1fdB", *m.rx_snr_db);
                }

                ImGui::Indent(14.0f);
                ImGui::TextWrapped("%s", m.payload.c_str());
                if (m.position.has_value()) {
                    ImGui::TextDisabled("POS: %.5f, %.5f (%.0fm)",
                                        m.position->lat, m.position->lon, m.position->alt_m);
                }
                ImGui::Unindent(14.0f);
                ImGui::Separator();
                ImGui::PopID();
            }
        }
        ImGui::EndChild();

        // --- BOTTOM COMPOSE DECK ---
        ImGui::BeginChild("ComposeDeck", ImVec2(0.0f, 0.0f), true);

        if (!tx_allowed) {
            ImGui::PushStyleColor(ImGuiCol_ChildBg, kColRed);
            ImGui::BeginChild("EmconLockBanner", ImVec2(0.0f, 30.0f), false);
            ImGui::SetCursorPosY(6.0f);
            ImGui::TextColored(ImVec4(1, 1, 1, 1),
                               "  !! EMCON LOCKOUT ACTIVE (%s) — ALL OUTBOUND TRANSMISSIONS HARD-BLOCKED !!",
                               toString(emcon_lvl).c_str());
            ImGui::EndChild();
            ImGui::PopStyleColor();
        }

        ImGui::SetNextItemWidth(150.0f);
        ImGui::Combo("Transport", &selected_transport, transport_items, IM_ARRAYSIZE(transport_items));
        ImGui::SameLine();
        ImGui::SetNextItemWidth(130.0f);
        ImGui::Combo("Priority", &selected_priority, priority_items, IM_ARRAYSIZE(priority_items));
        ImGui::SameLine();

        bool opsec_redact = router_->opsecRedactGps();
        if (ImGui::Checkbox("OPSEC Redact GPS", &opsec_redact)) {
            router_->setOpsecRedactGps(opsec_redact);
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(opsec_redact);
        ImGui::Checkbox("Attach GPS", &attach_gps);
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Brevity Composer (Ctrl+B)")) {
            brevity.open_requested = true;
        }

        ImGui::InputTextMultiline(
            "##compose",
            compose_buf.data(),
            compose_buf.size(),
            ImVec2(ImGui::GetContentRegionAvail().x - 135.0f, 56.0f));
        ImGui::SameLine();
        ImGui::BeginDisabled(!tx_allowed);
        if (ImGui::Button("TRANSMIT\n(Ctrl+Enter)", ImVec2(125.0f, 56.0f))) {
            sendCurrent();
        }
        ImGui::EndDisabled();

        ImGui::TextDisabled("%s", footer_notice.c_str());
        ImGui::EndChild();

        // --- STRUCTURED BREVITY COMPOSER MODAL (Ctrl+B) ---
        if (brevity.open_requested) {
            ImGui::OpenPopup("Tactical Brevity Composer");
            brevity.open_requested = false;
        }
        ImGui::SetNextWindowSize(ImVec2(720.0f, 470.0f), ImGuiCond_FirstUseEver);
        if (ImGui::BeginPopupModal("Tactical Brevity Composer", nullptr, ImGuiWindowFlags_None)) {
            const char* status_names[] = {"GREEN", "AMBER", "RED", "BLACK"};
            if (ImGui::BeginTabBar("BrevityTabs")) {
                if (ImGui::BeginTabItem("SITREP")) {
                    brevity.active_tab = 0;
                    ImGui::InputText("Grid Square", brevity.grid.data(), brevity.grid.size());
                    ImGui::Combo("Status", &brevity.status_idx, status_names, 4);
                    ImGui::InputInt("Personnel", &brevity.pers);
                    ImGui::SliderInt("Fuel %", &brevity.fuel, 0, 100);
                    ImGui::SliderInt("Water %", &brevity.water, 0, 100);
                    ImGui::InputText("Comms", brevity.comms.data(), brevity.comms.size());
                    ImGui::InputText("Notes", brevity.notes.data(), brevity.notes.size());
                    ImGui::EndTabItem();
                }
                if (ImGui::BeginTabItem("SALUTE")) {
                    brevity.active_tab = 1;
                    ImGui::InputText("Size", brevity.salute_size.data(), brevity.salute_size.size());
                    ImGui::InputText("Activity", brevity.salute_act.data(), brevity.salute_act.size());
                    ImGui::InputText("Location Grid", brevity.grid.data(), brevity.grid.size());
                    ImGui::InputText("Unit", brevity.salute_unit.data(), brevity.salute_unit.size());
                    ImGui::InputText("Equipment", brevity.salute_equip.data(), brevity.salute_equip.size());
                    ImGui::EndTabItem();
                }
                if (ImGui::BeginTabItem("MEDEVAC-9")) {
                    brevity.active_tab = 2;
                    ImGui::InputText("L1 Grid", brevity.grid.data(), brevity.grid.size());
                    ImGui::InputText("L3 Urgency", brevity.med_urg.data(), brevity.med_urg.size());
                    ImGui::InputText("L4 Equip", brevity.med_equip.data(), brevity.med_equip.size());
                    ImGui::InputText("L5 Patients", brevity.med_pat.data(), brevity.med_pat.size());
                    ImGui::InputText("Remarks", brevity.notes.data(), brevity.notes.size());
                    ImGui::EndTabItem();
                }
                if (ImGui::BeginTabItem("WX-OBS")) {
                    brevity.active_tab = 3;
                    ImGui::InputText("Grid", brevity.grid.data(), brevity.grid.size());
                    ImGui::InputInt("Temp (C)", &brevity.wx_temp);
                    ImGui::InputInt("Baro (hPa)", &brevity.wx_baro);
                    ImGui::InputInt("Wind Dir (deg)", &brevity.wx_wind_deg);
                    ImGui::InputInt("Wind Speed (kt)", &brevity.wx_wind_kt);
                    ImGui::InputText("Sky", brevity.wx_sky.data(), brevity.wx_sky.size());
                    ImGui::EndTabItem();
                }
                if (ImGui::BeginTabItem("COMMS-CHECK")) {
                    brevity.active_tab = 4;
                    ImGui::InputText("Grid", brevity.grid.data(), brevity.grid.size());
                    ImGui::Combo("Status", &brevity.status_idx, status_names, 4);
                    ImGui::InputText("Comms", brevity.comms.data(), brevity.comms.size());
                    ImGui::InputText("Remarks", brevity.notes.data(), brevity.notes.size());
                    ImGui::EndTabItem();
                }
                ImGui::EndTabBar();
            }

            // Build live BrevityReport preview
            BrevityReport rep;
            constexpr BrevityType tab_types[] = {
                BrevityType::SITREP, BrevityType::SALUTE, BrevityType::MEDEVAC9,
                BrevityType::WXOBS, BrevityType::COMMSCHK
            };
            rep.type = tab_types[brevity.active_tab];
            rep.priority = priority_vals[selected_priority];
            rep.callsign = cfg.op.callsign;
            rep.grid_square = brevity.grid.data();
            rep.position = router_->currentGpsFix();
            rep.opsec_redacted = router_->opsecRedactGps();
            rep.status = static_cast<TacticalStatus>(brevity.status_idx);
            rep.personnel_count = static_cast<uint16_t>(std::max(0, brevity.pers));
            rep.fuel_pct = static_cast<uint8_t>(std::clamp(brevity.fuel, 0, 100));
            rep.water_pct = static_cast<uint8_t>(std::clamp(brevity.water, 0, 100));
            rep.battery_pct = static_cast<uint8_t>(std::clamp(brevity.battery, 0, 100));
            rep.comms_status = brevity.comms.data();
            rep.salute_size = brevity.salute_size.data();
            rep.salute_activity = brevity.salute_act.data();
            rep.salute_unit = brevity.salute_unit.data();
            rep.salute_equip = brevity.salute_equip.data();
            rep.medevac_urgency = brevity.med_urg.data();
            rep.medevac_equip = brevity.med_equip.data();
            rep.medevac_patients = brevity.med_pat.data();
            rep.wx_temp_c = static_cast<int16_t>(brevity.wx_temp);
            rep.wx_baro_hpa = static_cast<uint16_t>(std::clamp(brevity.wx_baro, 800, 1100));
            rep.wx_wind_deg = static_cast<uint16_t>(std::clamp(brevity.wx_wind_deg, 0, 360));
            rep.wx_wind_kt = static_cast<uint8_t>(std::clamp(brevity.wx_wind_kt, 0, 200));
            rep.wx_sky = brevity.wx_sky.data();
            rep.notes = brevity.notes.data();

            const auto bin_preview = BrevityCodec::encodeBinary(rep, rep.opsec_redacted);
            const std::string cw_preview = BrevityCodec::encodeCwBrevity(rep, rep.opsec_redacted);

            ImGui::Separator();
            ImGui::TextColored(kColAmber, "LIVE WIRE PREVIEW  |  Binary: %zu / 180 B  |  HF CW: %zu / 120 chars",
                               bin_preview.size(), cw_preview.size());
            ImGui::TextWrapped("%s", cw_preview.c_str());
            ImGui::Separator();

            ImGui::BeginDisabled(!tx_allowed);
            if (ImGui::Button("TRANSMIT BREVITY REPORT")) {
                const CommsMessage res = router_->sendBrevityReport(
                    rep, cur_ch, transport_vals[selected_transport]);
                footer_notice = "BREVITY [" + toString(res.state) + "] VIA " + toString(res.actual_transport);
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::Button("Copy to Compose Box")) {
                std::snprintf(compose_buf.data(), compose_buf.size(), "%s", cw_preview.c_str());
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel")) {
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }

        ImGui::End();

        ImGui::Render();
        int fb_w = 0, fb_h = 0;
        SDL_GL_GetDrawableSize(window, &fb_w, &fb_h);
        glViewport(0, 0, fb_w, fb_h);
        glClearColor(kColSlateBg.x, kColSlateBg.y, kColSlateBg.z, kColSlateBg.w);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        SDL_GL_SwapWindow(window);
    }

    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplSDL2_Shutdown();
    ImGui::DestroyContext();
    SDL_GL_DeleteContext(gl_ctx);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}

#endif

}  // namespace ordnance::comms
