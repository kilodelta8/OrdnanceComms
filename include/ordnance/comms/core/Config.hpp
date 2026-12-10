/**
 * @file        include/ordnance/comms/core/Config.hpp
 * @brief       TOML configuration loader for operator identity, PACE order, IPC, and hardware drivers.
 * @author      John S. Durham
 * @date        2026-12-10
 * @version     0.2.0-alpha
 * @copyright   GNU General Public License v3.0 (GPL-3.0)
 *
 * @details
 * Parses /etc/ordnance/operator.toml, /etc/ordnance/comms.toml, and ~/.config/ordnance/comms.toml
 * with environment variable and CLI override support. Defaults are 100% offline-first and safe
 * when hardware devices or configuration files are absent.
 *
 * @see         https://kilodelta8.github.io/OrdnanceComms/
 * @ingroup     OrdnanceComms
 */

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
    std::string sub_endpoint{"ipc:///run/ordnance/bus.pub.sock"};
    std::string pub_endpoint{"ipc:///run/ordnance/bus.sub.sock"};
    std::string req_endpoint{"ipc:///run/ordnance/control.req.sock"};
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
    std::string bind_address{"0.0.0.0"};
    std::string multicast_group{"239.255.77.88"};
    uint16_t port{57788};
    std::vector<std::string> peers;
    int beacon_interval_sec{10};
    bool enable_loopback{true};
    bool require_ack{false};
    int ack_timeout_ms{250};
    int max_retries{3};
    std::string mgmt_ip;  // Optional Doodle Labs / Microhard management IP for RSSI polling
};

struct MeshtasticConfig {
    bool enabled{true};
    std::string serial_device{"/dev/ttyUSB0"};  // Supports "auto" for VID/PID discovery
    int baud_rate{115200};
    bool use_ordnance_mesh_bridge{true};
    int channel_index{0};
};

struct MeshCoreConfig {
    bool enabled{true};
    std::string serial_device{"/dev/ttyACM0"};  // Supports "auto" for VID/PID discovery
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

    static Config load(
        const std::string& comms_override_path = "",
        const std::string& operator_override_path = "");

    static std::string defaultDbPath();
    static std::string defaultUserConfigPath();
};

}  // namespace ordnance::comms
