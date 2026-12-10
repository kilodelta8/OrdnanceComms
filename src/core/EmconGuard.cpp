/**
 * @file        src/core/EmconGuard.cpp
 * @brief       Emission Control (EMCON) state file watcher and ZMQ override implementation.
 * @author      John S. Durham
 * @date        2026-12-10
 * @version     0.2.0-alpha
 * @copyright   GNU General Public License v3.0 (GPL-3.0)
 *
 * @details
 * Performs zero-race-window synchronous verification of /run/ordnance/emcon.state before
 * every transmit gate check and parses both plain-text and JSON EMCON payloads.
 *
 * @see         https://kilodelta8.github.io/OrdnanceComms/
 * @ingroup     OrdnanceComms
 */

#include "ordnance/comms/core/EmconGuard.hpp"

#include <chrono>
#include <fstream>
#include <sstream>

#include <nlohmann/json.hpp>

namespace ordnance::comms {

EmconGuard::EmconGuard(std::string state_file_path)
    : state_file_path_(std::move(state_file_path)) {
    last_updated_utc_ = nowUtcSeconds();
    refreshFromFile();
}

EmconGuard::~EmconGuard() {
    stopWatcher();
}

void EmconGuard::startWatcher(int poll_interval_ms) {
    if (running_.exchange(true)) {
        return;
    }
    watcher_thread_ = std::thread(&EmconGuard::watchLoop, this, poll_interval_ms);
}

void EmconGuard::stopWatcher() {
    if (!running_.exchange(false)) {
        return;
    }
    if (watcher_thread_.joinable()) {
        watcher_thread_.join();
    }
}

EmconLevel EmconGuard::parseStatePayload(const std::string& raw) {
    // Trim whitespace
    const auto first = raw.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) {
        return EmconLevel::NORMAL;
    }
    const auto last = raw.find_last_not_of(" \t\r\n");
    const std::string trimmed = raw.substr(first, last - first + 1);

    if (!trimmed.empty() && trimmed.front() == '{') {
        try {
            const auto j = nlohmann::json::parse(trimmed);
            if (j.contains("level") && j["level"].is_string()) {
                return emconLevelFromString(j["level"].get<std::string>());
            }
            if (j.contains("state") && j["state"].is_string()) {
                return emconLevelFromString(j["state"].get<std::string>());
            }
            if (j.contains("emcon") && j["emcon"].is_string()) {
                return emconLevelFromString(j["emcon"].get<std::string>());
            }
            if (j.contains("tx_allowed") && j["tx_allowed"].is_boolean()) {
                return j["tx_allowed"].get<bool>() ? EmconLevel::NORMAL : EmconLevel::SILENT;
            }
        } catch (...) {
            // Fall through to plain-text parsing
        }
    }
    return emconLevelFromString(trimmed);
}

EmconLevel EmconGuard::refreshFromFile() {
    if (state_file_path_.empty()) {
        return level_.load();
    }

    std::error_code ec;
    const bool exists = std::filesystem::exists(state_file_path_, ec);
    if (ec || !exists) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (last_file_existed_ && !has_ipc_override_) {
            last_file_existed_ = false;
            // State file removed; fall back to NORMAL only if no IPC override active
            level_.store(EmconLevel::NORMAL);
            last_source_ = "default(file_removed)";
            last_updated_utc_ = nowUtcSeconds();
        }
        return level_.load();
    }

    const auto mtime = std::filesystem::last_write_time(state_file_path_, ec);
    std::ifstream ifs(state_file_path_);
    if (!ifs.is_open()) {
        return level_.load();
    }
    std::ostringstream oss;
    oss << ifs.rdbuf();
    const std::string content = oss.str();
    const EmconLevel parsed = parseStatePayload(content);

    bool should_apply = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!last_file_existed_ || content != last_file_content_ || mtime != last_file_mtime_) {
            last_file_existed_ = true;
            last_file_mtime_ = mtime;
            last_file_content_ = content;
            has_ipc_override_ = false;
            should_apply = true;
        }
    }

    if (should_apply) {
        applyState(parsed, "file:" + state_file_path_);
    }
    return level_.load();
}

void EmconGuard::updateFromIpc(EmconLevel new_level, const std::string& source) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        has_ipc_override_ = true;
    }
    applyState(new_level, source);
}

void EmconGuard::updateFromRawPayload(const std::string& payload, const std::string& source) {
    updateFromIpc(parseStatePayload(payload), source);
}

void EmconGuard::applyState(EmconLevel new_level, const std::string& source) {
    std::vector<StateCallback> callbacks;
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        changed = (level_.load() != new_level);
        level_.store(new_level);
        last_source_ = source;
        last_updated_utc_ = nowUtcSeconds();
        if (changed) {
            callbacks = observers_;
        }
    }
    for (const auto& cb : callbacks) {
        if (cb) {
            cb(new_level, source);
        }
    }
}

bool EmconGuard::isTxAllowed() {
    // Always re-check the EMCON state file synchronously so external state
    // changes take effect immediately with zero race window.
    if (!state_file_path_.empty()) {
        refreshFromFile();
    }

    const EmconLevel cur = level_.load();
    return cur == EmconLevel::NORMAL || cur == EmconLevel::LOW;
}

bool EmconGuard::isLowPower() const {
    return level_.load() == EmconLevel::LOW;
}

EmconLevel EmconGuard::level() const {
    return level_.load();
}

std::string EmconGuard::levelString() const {
    return toString(level_.load());
}

std::string EmconGuard::lastSource() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return last_source_;
}

std::string EmconGuard::stateFilePath() const {
    return state_file_path_;
}

int64_t EmconGuard::lastUpdatedUtc() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return last_updated_utc_;
}

void EmconGuard::addObserver(StateCallback cb) {
    std::lock_guard<std::mutex> lock(mutex_);
    observers_.push_back(std::move(cb));
}

void EmconGuard::watchLoop(int poll_interval_ms) {
    const int sleep_ms = std::max(50, poll_interval_ms);
    while (running_.load()) {
        refreshFromFile();
        std::this_thread::sleep_for(std::chrono::milliseconds(sleep_ms));
    }
}

}  // namespace ordnance::comms
