/**
 * @file        include/ordnance/comms/core/EmconGuard.hpp
 * @brief       Emission Control (EMCON) state monitor and hard transmit lockout gate.
 * @author      John S. Durham
 * @date        2026-12-10
 * @version     0.2.0-alpha
 * @copyright   GNU General Public License v3.0 (GPL-3.0)
 *
 * @details
 * Monitors /run/ordnance/emcon.state and ordnanced ZMQ ordnance.sys.emcon events.
 * Guarantees synchronous TX hard-blocking under EMCON_SILENT and RECEIVE_ONLY across
 * both PaceRouter and every hardware transport driver boundary.
 *
 * @see         https://kilodelta8.github.io/OrdnanceComms/
 * @ingroup     OrdnanceComms
 */

#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "ordnance/comms/core/Message.hpp"

namespace ordnance::comms {

class EmconGuard {
public:
    using StateCallback = std::function<void(EmconLevel, const std::string& source)>;

    explicit EmconGuard(std::string state_file_path = "/run/ordnance/emcon.state");
    ~EmconGuard();

    EmconGuard(const EmconGuard&) = delete;
    EmconGuard& operator=(const EmconGuard&) = delete;

    // Starts/stops background watcher thread polling state_file_path.
    void startWatcher(int poll_interval_ms = 250);
    void stopWatcher();

    // Immediately re-reads the EMCON state file from disk (if present).
    EmconLevel refreshFromFile();

    // Applies an EMCON update received over ZeroMQ (ordnance.sys.emcon).
    void updateFromIpc(EmconLevel level, const std::string& source = "zmq:ordnance.sys.emcon");
    void updateFromRawPayload(const std::string& payload, const std::string& source = "zmq:ordnance.sys.emcon");

    // Authoritative transmit gate: returns false under SILENT or RECEIVE_ONLY.
    // Re-verifies the state file synchronously so external state changes take effect immediately.
    [[nodiscard]] bool isTxAllowed();
    [[nodiscard]] bool isLowPower() const;

    [[nodiscard]] EmconLevel level() const;
    [[nodiscard]] std::string levelString() const;
    [[nodiscard]] std::string lastSource() const;
    [[nodiscard]] std::string stateFilePath() const;
    [[nodiscard]] int64_t lastUpdatedUtc() const;

    void addObserver(StateCallback cb);

    // Parses either plain text ("EMCON_SILENT") or JSON ({"level":"EMCON_SILENT"}).
    static EmconLevel parseStatePayload(const std::string& raw);

private:
    void applyState(EmconLevel new_level, const std::string& source);
    void watchLoop(int poll_interval_ms);

    std::string state_file_path_;
    mutable std::mutex mutex_;
    std::atomic<EmconLevel> level_{EmconLevel::NORMAL};
    std::string last_source_{"default"};
    int64_t last_updated_utc_{0};
    bool has_ipc_override_{false};
    std::filesystem::file_time_type last_file_mtime_{};
    std::string last_file_content_;
    bool last_file_existed_{false};

    std::vector<StateCallback> observers_;

    std::atomic<bool> running_{false};
    std::thread watcher_thread_;
};

}  // namespace ordnance::comms
