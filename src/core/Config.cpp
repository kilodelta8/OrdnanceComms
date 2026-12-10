/**
 * @file        src/core/Config.cpp
 * @brief       Implementation of TOML configuration parsing for operator and comms profiles.
 * @author      John S. Durham
 * @date        2026-12-10
 * @version     0.2.0-alpha
 * @copyright   GNU General Public License v3.0 (GPL-3.0)
 *
 * @details
 * Uses toml++ to layer system (/etc/ordnance/), user (~/.config/ordnance/), environment,
 * and CLI configuration overrides cleanly with offline-first fallbacks.
 *
 * @see         https://kilodelta8.github.io/OrdnanceComms/
 * @ingroup     OrdnanceComms
 */

#include "ordnance/comms/core/Config.hpp"

#include <cstdlib>
#include <filesystem>
#include <iostream>

#include <toml++/toml.hpp>

namespace ordnance::comms {

namespace {

std::string homeDir() {
    const char* home = std::getenv("HOME");
    return (home && *home) ? std::string(home) : "/tmp";
}

void loadOperatorToml(const std::filesystem::path& path, OperatorConfig& op) {
    if (!std::filesystem::exists(path)) {
        return;
    }
    try {
        auto tbl = toml::parse_file(path.string());
        const toml::table* section = tbl["operator"].as_table();
        const toml::table& src = section ? *section : tbl;

        if (auto v = src["callsign"].value<std::string>()) {
            op.callsign = *v;
        }
        if (auto v = src["grid_square"].value<std::string>()) {
            op.grid_square = *v;
        } else if (auto v2 = src["grid"].value<std::string>()) {
            op.grid_square = *v2;
        }
        if (auto v = src["tactical_unit"].value<std::string>()) {
            op.tactical_unit = *v;
        } else if (auto v2 = src["unit"].value<std::string>()) {
            op.tactical_unit = *v2;
        }
        if (auto v = src["opsec_redact_gps"].value<bool>()) {
            op.opsec_redact_gps = *v;
        }
    } catch (const toml::parse_error& err) {
        std::cerr << "[OrdnanceComms] Warning: failed to parse operator config "
                  << path << ": " << err.description() << "\n";
    }
}

void loadCommsToml(const std::filesystem::path& path, Config& cfg) {
    if (!std::filesystem::exists(path)) {
        return;
    }
    try {
        auto tbl = toml::parse_file(path.string());

        if (auto* general = tbl["general"].as_table()) {
            if (auto v = (*general)["db_path"].value<std::string>()) cfg.db_path = *v;
            if (auto v = (*general)["emcon_state_file"].value<std::string>()) cfg.emcon_state_file = *v;
            if (auto v = (*general)["default_channel"].value<std::string>()) cfg.default_channel = *v;
            if (auto v = (*general)["opsec_redact_gps"].value<bool>()) cfg.op.opsec_redact_gps = *v;
        }

        if (auto* op_tbl = tbl["operator"].as_table()) {
            if (auto v = (*op_tbl)["callsign"].value<std::string>()) cfg.op.callsign = *v;
            if (auto v = (*op_tbl)["grid_square"].value<std::string>()) cfg.op.grid_square = *v;
            if (auto v = (*op_tbl)["tactical_unit"].value<std::string>()) cfg.op.tactical_unit = *v;
            if (auto v = (*op_tbl)["opsec_redact_gps"].value<bool>()) cfg.op.opsec_redact_gps = *v;
        }

        if (auto* ipc = tbl["ipc"].as_table()) {
            if (auto v = (*ipc)["enabled"].value<bool>()) cfg.ipc.enabled = *v;
            if (auto v = (*ipc)["sub_endpoint"].value<std::string>()) cfg.ipc.sub_endpoint = *v;
            if (auto v = (*ipc)["pub_endpoint"].value<std::string>()) cfg.ipc.pub_endpoint = *v;
            if (auto v = (*ipc)["req_endpoint"].value<std::string>()) cfg.ipc.req_endpoint = *v;
            if (auto v = (*ipc)["fallback_sub_endpoint"].value<std::string>()) cfg.ipc.fallback_sub_endpoint = *v;
            if (auto v = (*ipc)["fallback_pub_endpoint"].value<std::string>()) cfg.ipc.fallback_pub_endpoint = *v;
            if (auto v = (*ipc)["reconnect_interval_ms"].value<int64_t>()) {
                cfg.ipc.reconnect_interval_ms = static_cast<int>(*v);
            }
        }

        if (auto* pace = tbl["pace"].as_table()) {
            if (auto* arr = (*pace)["order"].as_array()) {
                std::vector<TransportType> parsed;
                for (const auto& elem : *arr) {
                    if (auto s = elem.value<std::string>()) {
                        const TransportType t = transportFromString(*s);
                        if (t != TransportType::AUTO_PACE) {
                            parsed.push_back(t);
                        }
                    }
                }
                if (!parsed.empty()) {
                    cfg.pace.order = std::move(parsed);
                }
            }
            if (auto v = (*pace)["ack_timeout_sec"].value<int64_t>()) {
                cfg.pace.ack_timeout_sec = static_cast<int>(*v);
            }
            if (auto v = (*pace)["max_retries"].value<int64_t>()) {
                cfg.pace.max_retries = static_cast<int>(*v);
            }
            if (auto v = (*pace)["failover_enabled"].value<bool>()) {
                cfg.pace.failover_enabled = *v;
            }
        }

        if (auto* transports = tbl["transports"].as_table()) {
            if (auto* manet = (*transports)["ip_manet"].as_table()) {
                if (auto v = (*manet)["enabled"].value<bool>()) cfg.ip_manet.enabled = *v;
                if (auto v = (*manet)["interface"].value<std::string>()) cfg.ip_manet.interface_name = *v;
                if (auto v = (*manet)["bind_address"].value<std::string>()) cfg.ip_manet.bind_address = *v;
                if (auto v = (*manet)["multicast_group"].value<std::string>()) cfg.ip_manet.multicast_group = *v;
                if (auto v = (*manet)["port"].value<int64_t>()) cfg.ip_manet.port = static_cast<uint16_t>(*v);
                if (auto v = (*manet)["beacon_interval_sec"].value<int64_t>()) {
                    cfg.ip_manet.beacon_interval_sec = static_cast<int>(*v);
                }
                if (auto v = (*manet)["enable_loopback"].value<bool>()) cfg.ip_manet.enable_loopback = *v;
                if (auto v = (*manet)["require_ack"].value<bool>()) cfg.ip_manet.require_ack = *v;
                if (auto v = (*manet)["ack_timeout_ms"].value<int64_t>()) {
                    cfg.ip_manet.ack_timeout_ms = static_cast<int>(*v);
                }
                if (auto v = (*manet)["max_retries"].value<int64_t>()) {
                    cfg.ip_manet.max_retries = static_cast<int>(*v);
                }
                if (auto v = (*manet)["mgmt_ip"].value<std::string>()) cfg.ip_manet.mgmt_ip = *v;
                if (auto* peers = (*manet)["peers"].as_array()) {
                    cfg.ip_manet.peers.clear();
                    for (const auto& p : *peers) {
                        if (auto s = p.value<std::string>()) {
                            cfg.ip_manet.peers.push_back(*s);
                        }
                    }
                }
            }

            if (auto* mesh = (*transports)["meshtastic"].as_table()) {
                if (auto v = (*mesh)["enabled"].value<bool>()) cfg.meshtastic.enabled = *v;
                if (auto v = (*mesh)["serial_device"].value<std::string>()) cfg.meshtastic.serial_device = *v;
                if (auto v = (*mesh)["baud_rate"].value<int64_t>()) cfg.meshtastic.baud_rate = static_cast<int>(*v);
                if (auto v = (*mesh)["use_ordnance_mesh_bridge"].value<bool>()) {
                    cfg.meshtastic.use_ordnance_mesh_bridge = *v;
                }
                if (auto v = (*mesh)["channel_index"].value<int64_t>()) {
                    cfg.meshtastic.channel_index = static_cast<int>(*v);
                }
            }

            if (auto* mc = (*transports)["meshcore"].as_table()) {
                if (auto v = (*mc)["enabled"].value<bool>()) cfg.meshcore.enabled = *v;
                if (auto v = (*mc)["serial_device"].value<std::string>()) cfg.meshcore.serial_device = *v;
                if (auto v = (*mc)["baud_rate"].value<int64_t>()) cfg.meshcore.baud_rate = static_cast<int>(*v);
                if (auto v = (*mc)["companion_mode"].value<bool>()) cfg.meshcore.companion_mode = *v;
            }

            if (auto* cw = (*transports)["hf_cw"].as_table()) {
                if (auto v = (*cw)["enabled"].value<bool>()) cfg.hf_cw.enabled = *v;
                if (auto v = (*cw)["wpm"].value<int64_t>()) cfg.hf_cw.wpm = static_cast<int>(*v);
                if (auto v = (*cw)["max_burst_chars"].value<int64_t>()) {
                    cfg.hf_cw.max_burst_chars = static_cast<std::size_t>(*v);
                }
                if (auto v = (*cw)["prosign_framing"].value<bool>()) cfg.hf_cw.prosign_framing = *v;
                if (auto v = (*cw)["prefix_callsign"].value<bool>()) cfg.hf_cw.prefix_callsign = *v;
            }
        }
    } catch (const toml::parse_error& err) {
        std::cerr << "[OrdnanceComms] Warning: failed to parse comms config "
                  << path << ": " << err.description() << "\n";
    }
}

}  // namespace

std::string Config::defaultDbPath() {
    const char* xdg = std::getenv("XDG_DATA_HOME");
    if (xdg && *xdg) {
        return (std::filesystem::path(xdg) / "ordnance" / "comms.sqlite3").string();
    }
    return (std::filesystem::path(homeDir()) / ".local" / "share" / "ordnance" / "comms.sqlite3").string();
}

std::string Config::defaultUserConfigPath() {
    const char* xdg = std::getenv("XDG_CONFIG_HOME");
    if (xdg && *xdg) {
        return (std::filesystem::path(xdg) / "ordnance" / "comms.toml").string();
    }
    return (std::filesystem::path(homeDir()) / ".config" / "ordnance" / "comms.toml").string();
}

Config Config::load(
    const std::string& comms_override_path,
    const std::string& operator_override_path) {
    Config cfg;
    cfg.db_path = defaultDbPath();

    loadOperatorToml("/etc/ordnance/operator.toml", cfg.op);
    if (const char* env_op = std::getenv("ORDNANCE_OPERATOR_CONFIG"); env_op && *env_op) {
        loadOperatorToml(env_op, cfg.op);
    }
    if (!operator_override_path.empty()) {
        loadOperatorToml(operator_override_path, cfg.op);
    }

    loadCommsToml("/etc/ordnance/comms.toml", cfg);
    loadCommsToml(defaultUserConfigPath(), cfg);
    if (const char* env_comms = std::getenv("ORDNANCE_COMMS_CONFIG"); env_comms && *env_comms) {
        loadCommsToml(env_comms, cfg);
    }
    if (!comms_override_path.empty()) {
        loadCommsToml(comms_override_path, cfg);
    }

    if (const char* env_emcon = std::getenv("ORDNANCE_EMCON_FILE"); env_emcon && *env_emcon) {
        cfg.emcon_state_file = env_emcon;
    }

    return cfg;
}

}  // namespace ordnance::comms
