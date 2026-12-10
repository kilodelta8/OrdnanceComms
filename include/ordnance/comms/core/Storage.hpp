/**
 * @file        include/ordnance/comms/core/Storage.hpp
 * @brief       Thread-safe SQLite3 WAL persistence layer for messages, peers, channels, and outbox.
 * @author      John S. Durham
 * @date        2026-12-10
 * @version     0.2.0-alpha
 * @copyright   GNU General Public License v3.0 (GPL-3.0)
 *
 * @details
 * Manages durable local storage with msg_id deduplication, outbox retry tracking,
 * unread channel counters, and active RF/MANET peer telemetry rosters.
 *
 * @see         https://kilodelta8.github.io/OrdnanceComms/
 * @ingroup     OrdnanceComms
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "ordnance/comms/core/Message.hpp"

struct sqlite3;

namespace ordnance::comms {

struct OutboxEntry {
    std::string msg_id;
    int attempts{0};
    int64_t next_retry_utc{0};
    std::string last_error;
};

class Storage {
public:
    Storage() = default;
    ~Storage();

    Storage(const Storage&) = delete;
    Storage& operator=(const Storage&) = delete;

    // Opens SQLite DB (supports ":memory:" for tests) and runs schema migrations.
    bool open(const std::string& db_path);
    void close();
    [[nodiscard]] bool isOpen() const;
    [[nodiscard]] std::string dbPath() const;

    // Messages (returns false if msg_id already existed — deduplication)
    bool saveMessage(const CommsMessage& msg);
    [[nodiscard]] bool hasMessage(const std::string& msg_id) const;
    bool updateMessageState(
        const std::string& msg_id,
        DeliveryState new_state,
        std::optional<TransportType> actual_transport = std::nullopt);
    [[nodiscard]] std::optional<CommsMessage> getMessage(const std::string& msg_id) const;
    [[nodiscard]] std::vector<CommsMessage> getMessagesByChannel(
        const std::string& channel,
        std::size_t limit = 200) const;
    [[nodiscard]] std::vector<CommsMessage> getRecentMessages(std::size_t limit = 100) const;
    [[nodiscard]] std::size_t messageCount() const;

    // Outbox queue
    bool enqueueOutbox(const std::string& msg_id, const std::string& error = "");
    bool recordOutboxAttempt(const std::string& msg_id, int64_t next_retry_utc, const std::string& error);
    bool dequeueOutbox(const std::string& msg_id);
    [[nodiscard]] std::vector<OutboxEntry> getPendingOutbox(int64_t now_utc) const;
    [[nodiscard]] std::size_t outboxDepth() const;

    // Peers
    bool upsertPeer(const PeerInfo& peer);
    [[nodiscard]] std::vector<PeerInfo> getPeers() const;
    [[nodiscard]] std::size_t peerCount() const;

    // Channels
    bool ensureChannel(const std::string& name, const std::string& description = "");
    bool setChannelPinnedTransport(const std::string& name, TransportType transport);
    bool incrementChannelUnread(const std::string& name, int64_t activity_utc);
    bool markChannelRead(const std::string& name);
    [[nodiscard]] std::vector<ChannelInfo> getChannels() const;

private:
    bool initSchema();
    bool execUnlocked(const std::string& sql);

    mutable std::mutex mutex_;
    sqlite3* db_{nullptr};
    std::string db_path_;
};

}  // namespace ordnance::comms
