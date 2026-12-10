/**
 * @file        src/main.cpp
 * @brief       Unified CLI, GUI, TUI, daemon, and --sitrep entrypoint for OrdnanceComms.
 * @author      John S. Durham
 * @date        2026-12-10
 * @version     0.2.0-alpha
 * @copyright   GNU General Public License v3.0 (GPL-3.0)
 *
 * @details
 * Boots Config, EmconGuard, SQLite Storage, OrdnancedClient ZMQ IPC, and all four
 * tactical transport drivers into PaceRouter. Dispatches --gui, --tui, --daemon,
 * --send, --sitrep, --scan-ports, and --status [--json] cleanly across Linux and macOS.
 *
 * @see         https://kilodelta8.github.io/OrdnanceComms/
 * @ingroup     OrdnanceComms
 */

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>

#include "ordnance/comms/core/Config.hpp"
#include "ordnance/comms/core/EmconGuard.hpp"
#include "ordnance/comms/core/Message.hpp"
#include "ordnance/comms/core/PaceRouter.hpp"
#include "ordnance/comms/core/Storage.hpp"
#include "ordnance/comms/hal/PosixSerialPort.hpp"
#include "ordnance/comms/ipc/OrdnancedClient.hpp"
#include "ordnance/comms/protocol/BrevityCodec.hpp"
#include "ordnance/comms/transports/IpManetTransport.hpp"
#include "ordnance/comms/transports/KiloCwTransport.hpp"
#include "ordnance/comms/transports/MeshCoreTransport.hpp"
#include "ordnance/comms/transports/MeshtasticTransport.hpp"
#include "ordnance/comms/ui/GuiApp.hpp"
#include "ordnance/comms/ui/TuiApp.hpp"

namespace {

std::atomic<bool> g_daemon_running{true};

void handleSignal(int) {
    g_daemon_running.store(false);
}

enum class RunMode {
    AUTO,
    GUI,
    TUI,
    DAEMON,
    SEND,
    SITREP,
    STATUS,
    SCAN_PORTS
};

struct CliOptions {
    RunMode mode{RunMode::AUTO};
    bool json_output{false};
    bool attach_gps{false};
    std::string channel{"PRIMARY"};
    std::string recipient{"ALL"};
    std::string transport{"AUTO"};
    std::string priority{"ROUTINE"};
    std::string message;
    std::string config_path;
    std::string operator_config_path;
    std::string db_override;
    std::string emcon_override;
    std::string zmq_sub_override;
    std::string zmq_pub_override;

    // Structured --sitrep parameters
    std::string sitrep_status{"GREEN"};
    std::string sitrep_grid;
    int sitrep_pers{1};
    int sitrep_fuel{100};
    int sitrep_water{100};
    int sitrep_battery{100};
    std::string sitrep_comms{"P-OK A-OK"};
    std::string sitrep_notes;
};

void printHelp() {
    std::cout << "OrdnanceComms v" ORDNANCE_COMMS_VERSION
              << " — OrdnanceOS Tactical Multi-Transport Messaging & PACE Router\n\n"
              << "Usage:\n"
              << "  ordnance-comms [OPTIONS]\n\n"
              << "Modes:\n"
              << "  (default)             Launch GUI (auto-falls back to --tui when headless)\n"
              << "  --gui                 Force Dear ImGui + SDL2 desktop interface\n"
              << "  --tui                 Force FTXUI terminal interface\n"
              << "  --daemon              Run headless background router + ZeroMQ bridge\n"
              << "  --send <MESSAGE>      One-shot transmit and exit\n"
              << "  --sitrep              Compose and transmit a structured tactical SITREP\n"
              << "  --status              Print transport, EMCON, and queue health report\n"
              << "  --scan-ports          Enumerate connected LoRa/USB serial radio devices\n\n"
              << "Options:\n"
              << "  --json                Output machine-readable JSON\n"
              << "  --channel <NAME>      Target tactical channel (default: PRIMARY)\n"
              << "  --recipient <ID>      Recipient callsign/node or ALL (default: ALL)\n"
              << "  --transport <TYPE>    AUTO|IP_MANET|MESHTASTIC|MESHCORE|HF_CW|LOCAL_BUS\n"
              << "  --priority <LEVEL>    ROUTINE|PRIORITY|IMMEDIATE|FLASH\n"
              << "  --attach-gps          Attach latest GPS fix (honors OPSEC redaction)\n"
              << "  --status-code <CODE>  SITREP status: GREEN|AMBER|RED|BLACK (also --sitrep-status)\n"
              << "  --grid <GRID>         Maidenhead/MGRS grid square (e.g., EM79PR)\n"
              << "  --pers <N>            Personnel count (for --sitrep)\n"
              << "  --fuel <PCT>          Fuel percentage 0-100 (for --sitrep)\n"
              << "  --water <PCT>         Water percentage 0-100 (for --sitrep)\n"
              << "  --notes <TEXT>        Short tactical remarks (for --sitrep)\n"
              << "  --config <PATH>       Path to comms.toml override\n"
              << "  --operator-config <P> Path to operator.toml override\n"
              << "  --db <PATH>           Override SQLite database path\n"
              << "  --emcon-file <PATH>   Override EMCON state file (/run/ordnance/emcon.state)\n"
              << "  --zmq-sub <ENDPOINT>  Override ordnanced ZMQ SUB endpoint\n"
              << "  --zmq-pub <ENDPOINT>  Override ordnanced ZMQ PUB endpoint\n"
              << "  --version             Show version and exit\n"
              << "  -h, --help            Show this help message\n";
}

bool hasDisplaySession() {
#if defined(__APPLE__)
    const char* ssh_tty = std::getenv("SSH_TTY");
    const char* ssh_conn = std::getenv("SSH_CONNECTION");
    return (ssh_tty == nullptr || *ssh_tty == '\0') &&
           (ssh_conn == nullptr || *ssh_conn == '\0');
#else
    const char* disp = std::getenv("DISPLAY");
    const char* wayland = std::getenv("WAYLAND_DISPLAY");
    return (disp && *disp) || (wayland && *wayland);
#endif
}

}  // namespace

int main(int argc, char* argv[]) {
    using namespace ordnance::comms;

    CliOptions opt;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        auto nextVal = [&](std::string& dst) -> bool {
            if (i + 1 >= argc) {
                std::cerr << "Error: missing value for " << arg << "\n";
                return false;
            }
            dst = argv[++i];
            return true;
        };

        if (arg == "-h" || arg == "--help") {
            printHelp();
            return 0;
        } else if (arg == "--version") {
            std::cout << "ordnance-comms " ORDNANCE_COMMS_VERSION "\n";
            return 0;
        } else if (arg == "--gui") {
            opt.mode = RunMode::GUI;
        } else if (arg == "--tui") {
            opt.mode = RunMode::TUI;
        } else if (arg == "--daemon") {
            opt.mode = RunMode::DAEMON;
        } else if (arg == "--send") {
            opt.mode = RunMode::SEND;
        } else if (arg == "--sitrep") {
            opt.mode = RunMode::SITREP;
        } else if (arg == "--scan-ports") {
            opt.mode = RunMode::SCAN_PORTS;
        } else if (arg == "--status") {
            // Context-aware: if --sitrep was already set and next arg is GREEN/AMBER/RED/BLACK,
            // treat `--status GREEN` as the SITREP status code (matching CLI spec).
            if (opt.mode == RunMode::SITREP && i + 1 < argc && argv[i + 1][0] != '-') {
                opt.sitrep_status = argv[++i];
            } else {
                opt.mode = RunMode::STATUS;
            }
        } else if (arg == "--status-code" || arg == "--sitrep-status") {
            if (!nextVal(opt.sitrep_status)) return 2;
        } else if (arg == "--grid") {
            if (!nextVal(opt.sitrep_grid)) return 2;
        } else if (arg == "--pers") {
            std::string tmp;
            if (!nextVal(tmp)) return 2;
            opt.sitrep_pers = std::atoi(tmp.c_str());
        } else if (arg == "--fuel") {
            std::string tmp;
            if (!nextVal(tmp)) return 2;
            opt.sitrep_fuel = std::atoi(tmp.c_str());
        } else if (arg == "--water") {
            std::string tmp;
            if (!nextVal(tmp)) return 2;
            opt.sitrep_water = std::atoi(tmp.c_str());
        } else if (arg == "--battery") {
            std::string tmp;
            if (!nextVal(tmp)) return 2;
            opt.sitrep_battery = std::atoi(tmp.c_str());
        } else if (arg == "--comms") {
            if (!nextVal(opt.sitrep_comms)) return 2;
        } else if (arg == "--notes") {
            if (!nextVal(opt.sitrep_notes)) return 2;
        } else if (arg == "--json") {
            opt.json_output = true;
        } else if (arg == "--attach-gps") {
            opt.attach_gps = true;
        } else if (arg == "--channel") {
            if (!nextVal(opt.channel)) return 2;
        } else if (arg == "--recipient") {
            if (!nextVal(opt.recipient)) return 2;
        } else if (arg == "--transport") {
            if (!nextVal(opt.transport)) return 2;
        } else if (arg == "--priority") {
            if (!nextVal(opt.priority)) return 2;
        } else if (arg == "--message") {
            if (!nextVal(opt.message)) return 2;
        } else if (arg == "--config") {
            if (!nextVal(opt.config_path)) return 2;
        } else if (arg == "--operator-config") {
            if (!nextVal(opt.operator_config_path)) return 2;
        } else if (arg == "--db") {
            if (!nextVal(opt.db_override)) return 2;
        } else if (arg == "--emcon-file") {
            if (!nextVal(opt.emcon_override)) return 2;
        } else if (arg == "--zmq-sub") {
            if (!nextVal(opt.zmq_sub_override)) return 2;
        } else if (arg == "--zmq-pub") {
            if (!nextVal(opt.zmq_pub_override)) return 2;
        } else if (!arg.empty() && arg[0] != '-') {
            if (!opt.message.empty()) opt.message += " ";
            opt.message += arg;
        } else {
            std::cerr << "Unknown option: " << arg << "\n";
            return 2;
        }
    }

    if (opt.mode == RunMode::SCAN_PORTS) {
        const auto ports = SerialEnumerator::scanPorts();
        if (opt.json_output) {
            nlohmann::json arr = nlohmann::json::array();
            for (const auto& p : ports) {
                arr.push_back({
                    {"device", p.device_path},
                    {"vid", p.vid},
                    {"pid", p.pid},
                    {"chip", p.chip_family},
                    {"description", p.description},
                    {"known_lora_bridge", p.is_known_lora_bridge}
                });
            }
            std::cout << arr.dump(2) << "\n";
        } else if (ports.empty()) {
            std::cout << "No USB serial LoRa radio ports detected.\n";
        } else {
            for (const auto& p : ports) {
                std::cout << p.device_path << "  [" << p.description << "]\n";
            }
        }
        return 0;
    }

    Config cfg = Config::load(opt.config_path, opt.operator_config_path);
    if (!opt.db_override.empty()) cfg.db_path = opt.db_override;
    if (!opt.emcon_override.empty()) cfg.emcon_state_file = opt.emcon_override;
    if (!opt.zmq_sub_override.empty()) {
        cfg.ipc.sub_endpoint = opt.zmq_sub_override;
        cfg.ipc.fallback_sub_endpoint = opt.zmq_sub_override;
    }
    if (!opt.zmq_pub_override.empty()) {
        cfg.ipc.pub_endpoint = opt.zmq_pub_override;
        cfg.ipc.fallback_pub_endpoint = opt.zmq_pub_override;
    }

    auto emcon = std::make_shared<EmconGuard>(cfg.emcon_state_file);
    auto storage = std::make_shared<Storage>();
    if (!storage->open(cfg.db_path)) {
        std::cerr << "[OrdnanceComms] Failed to open SQLite database: " << cfg.db_path << "\n";
        return 1;
    }

    auto ipc = std::make_shared<OrdnancedClient>(cfg.ipc);
    if (cfg.ipc.enabled) {
        ipc->start();
    }

    auto router = std::make_shared<PaceRouter>(cfg, emcon, storage, ipc);
    router->registerTransport(std::make_shared<IpManetTransport>());
    router->registerTransport(std::make_shared<MeshtasticTransport>(ipc));
    router->registerTransport(std::make_shared<MeshCoreTransport>());
    router->registerTransport(std::make_shared<KiloCwTransport>(ipc));
    router->initializeTransports();

    int exit_code = 0;

    if (opt.mode == RunMode::STATUS) {
        router->pollAll();
        const nlohmann::json st = router->statusJson();
        if (opt.json_output) {
            std::cout << st.dump(2) << "\n";
        } else {
            std::cout << "OrdnanceComms v" ORDNANCE_COMMS_VERSION "\n"
                      << "  Operator : " << cfg.op.callsign << " [" << cfg.op.grid_square << "]\n"
                      << "  EMCON    : " << emcon->levelString()
                      << (emcon->isTxAllowed() ? " (TX ALLOWED)" : " (TX LOCKED)") << "\n"
                      << "  Messages : " << storage->messageCount()
                      << " (Outbox: " << storage->outboxDepth()
                      << ", Peers: " << storage->peerCount() << ")\n"
                      << "  Transports:\n";
            for (const auto& [t, m] : router->allTransportMetrics()) {
                std::cout << "    - " << toString(t) << ": "
                          << (m.is_connected ? "UP" : "OFFLINE")
                          << " (" << m.status_detail << ", Q=" << m.linkQualityPercent() << "%)\n";
            }
        }
    } else if (opt.mode == RunMode::SITREP) {
        BrevityReport rep;
        rep.type = BrevityType::SITREP;
        rep.priority = priorityFromString(opt.priority);
        rep.callsign = cfg.op.callsign;
        rep.grid_square = opt.sitrep_grid.empty() ? cfg.op.grid_square : opt.sitrep_grid;
        rep.status = BrevityCodec::tacticalStatusFromString(opt.sitrep_status);
        rep.personnel_count = static_cast<uint16_t>(std::max(0, opt.sitrep_pers));
        rep.fuel_pct = static_cast<uint8_t>(std::clamp(opt.sitrep_fuel, 0, 100));
        rep.water_pct = static_cast<uint8_t>(std::clamp(opt.sitrep_water, 0, 100));
        rep.battery_pct = static_cast<uint8_t>(std::clamp(opt.sitrep_battery, 0, 100));
        rep.comms_status = opt.sitrep_comms;
        rep.notes = !opt.sitrep_notes.empty() ? opt.sitrep_notes : opt.message;
        rep.opsec_redacted = router->opsecRedactGps();

        const auto bin = BrevityCodec::encodeBinary(rep, rep.opsec_redacted);
        const CommsMessage result = router->sendBrevityReport(
            rep,
            opt.channel,
            transportFromString(opt.transport));

        if (opt.json_output) {
            nlohmann::json out = result.toJson();
            out["brevity_binary_bytes"] = bin.size();
            out["brevity_cw_chars"] = result.payload.size();
            std::cout << out.dump(2) << "\n";
        } else {
            std::cout << "[" << toString(result.state) << "] SITREP " << result.msg_id
                      << " via " << toString(result.actual_transport)
                      << " (bin=" << bin.size() << "/180B, cw=" << result.payload.size() << "/120c)\n"
                      << "  " << result.payload << "\n";
        }
        if (result.state == DeliveryState::BLOCKED_EMCON) exit_code = 3;
        else if (result.state == DeliveryState::FAILED) exit_code = 1;
    } else if (opt.mode == RunMode::SEND) {
        if (opt.message.empty()) {
            std::cerr << "Error: --send requires a message payload.\n";
            exit_code = 2;
        } else {
            CommsMessage msg;
            msg.sender_callsign = cfg.op.callsign;
            msg.recipient = opt.recipient;
            msg.channel = opt.channel;
            msg.preferred_transport = transportFromString(opt.transport);
            msg.priority = priorityFromString(opt.priority);
            msg.payload = opt.message;
            if (opt.attach_gps && !router->opsecRedactGps()) {
                msg.position = router->currentGpsFix();
            }

            const CommsMessage result = router->sendMessage(std::move(msg));
            if (opt.json_output) {
                std::cout << result.toJson().dump(2) << "\n";
            } else {
                std::cout << "[" << toString(result.state) << "] "
                          << result.msg_id << " via " << toString(result.actual_transport)
                          << " on #" << result.channel << "\n";
            }
            if (result.state == DeliveryState::BLOCKED_EMCON) exit_code = 3;
            else if (result.state == DeliveryState::FAILED) exit_code = 1;
        }
    } else if (opt.mode == RunMode::DAEMON) {
        std::signal(SIGINT, handleSignal);
        std::signal(SIGTERM, handleSignal);
        emcon->startWatcher(250);
        std::cout << "[OrdnanceComms] Daemon running (callsign=" << cfg.op.callsign
                  << ", emcon=" << emcon->levelString()
                  << ", sub=" << ipc->activeSubEndpoint() << ")\n"
                  << std::flush;
        while (g_daemon_running.load()) {
            router->pollAll();
            router->processOutbox();
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        emcon->stopWatcher();
        std::cout << "[OrdnanceComms] Daemon shutting down cleanly.\n";
    } else {
        RunMode effective = opt.mode;
        if (effective == RunMode::AUTO) {
#ifdef ORDNANCE_HAS_GUI
            effective = hasDisplaySession() ? RunMode::GUI : RunMode::TUI;
#else
            effective = RunMode::TUI;
#endif
        }

        emcon->startWatcher(250);
        if (effective == RunMode::GUI) {
            GuiApp gui(router);
            exit_code = gui.run();
        } else {
            TuiApp tui(router);
            exit_code = tui.run();
        }
        emcon->stopWatcher();
    }

    router->shutdownTransports();
    ipc->stop();
    storage->close();
    return exit_code;
}
