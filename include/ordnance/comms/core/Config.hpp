#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "ordnance/comms/core/Message.hpp"

namespace ordnance::comms {

struct OperatorConfig {
    std::string callsign{"NOCALL"};
    std::string grid_square{"AA00aa"};
    std::string tactical_unit{"ORDNANCE-1"};
    bool opsec_redact_gps{false};
};

struct IpcConfig {
    bool enabled{true};
    // Daemon PUB socket that OrdnanceComms subscribes to (ordnance.sys.emcon, ordnance.rf.decoded, etc.)
    std::string sub_endpoint{"ipc:///run/ordnance/bus.pub.sock"};
    // Daemon SUB socket that OrdnanceComms publishes to (ordnance.comms.tx, ordnance.rf.tx, etc.)
    std::string pub_endpoint{"ipc:///run/ordnance/bus.sub.sock"};
    // Optional REQ/REP control endpoint
    std::string req_endpoint{"ipc:///run/ordnance/control.req.sock"};
    // Fallback TCP endpoints when UDS /run/ordnance is unavailable (macOS/dev)
    std::string fallback_sub_endpoint{"tcp://127.0.0.1:5555"};
    std::string fallback_pub_endpoint{"tcp://127.0.0.1:5556"};
    int reconnect_interval_ms{1000};
};

struct PaceConfig {
    std::vector<TransportType> order{
        TransportType::IP_MANET,
        TransportType::MESHTASTIC,
        TransportType::MESHCORE,
        TransportType::HF_CW
    };
    int ack_timeout_sec{15};
    int max_retries{2};
    bool failover_enabled{true};
};

struct IpManetConfig {
    bool enabled{true};
    std::string interface_name{"bat0"};
    std::string multicast_group{"239.255.73.88"};
    uint16_t port{47388};
    std::vector<std::string> peers;
    int beacon_interval_sec{30};
    bool enable_loopback{true};
};

struct MeshtasticConfig {
    bool enabled{true};
    std::string serial_device{"/dev/ttyUSB0"};
    int baud_rate{115200};
    bool use_ordnance_mesh_bridge{true};
    int channel_index{0};
};

struct MeshCoreConfig {
    bool enabled{true};
    std::string serial_device{"/dev/ttyACM0"};
    int baud_rate{115200};
    bool companion_mode{true};
};

struct HfCwConfig {
    bool enabled{true};
    int wpm{18};
    std::size_t max_burst_chars{120};
    bool prosign_framing{true};
    bool prefix_callsign{true};
};

struct Config {
    OperatorConfig op;
    IpcConfig ipc;
    PaceConfig pace;
    IpManetConfig ip_manet;
    MeshtasticConfig meshtastic;
    MeshCoreConfig meshcore;
    HfCwConfig hf_cw;

    std::string db_path;
    std::string emcon_state_file{"/run/ordnance/emcon.state"};
    std::string default_channel{"PRIMARY"};

    // Loads defaults, then /etc/ordnance/operator.toml, /etc/ordnance/comms.toml,
    // ~/.config/ordnance/comms.toml, and any explicitly specified override files.
    static Config load(
        const std::string& comms_override_path = "",
        const std::string& operator_override_path = "");

    static std::string defaultDbPath();
    static std::string defaultUserConfigPath();
};

}  // namespace ordnance::comms
