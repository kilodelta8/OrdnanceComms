/**
 * @file        src/core/Storage.cpp
 * @brief       Thread-safe SQLite3 WAL persistence implementation for messages, peers, and outbox.
 * @author      John S. Durham
 * @date        2026-12-10
 * @version     0.2.0-alpha
 * @copyright   GNU General Public License v3.0 (GPL-3.0)
 *
 * @details
 * Implements RAII prepared-statement persistence with msg_id deduplication, default tactical
 * channel seeding, outbox retry tracking, and active peer roster upserts.
 *
 * @see         https://kilodelta8.github.io/OrdnanceComms/
 * @ingroup     OrdnanceComms
 */

#include "ordnance/comms/core/Storage.hpp"

#include <sqlite3.h>

#include <algorithm>
#include <filesystem>
#include <iostream>

namespace ordnance::comms {

namespace {

std::string colText(sqlite3_stmt* stmt, int col) {
    const unsigned char* txt = sqlite3_column_text(stmt, col);
    return txt ? std::string(reinterpret_cast<const char*>(txt)) : std::string{};
}

CommsMessage messageFromStmt(sqlite3_stmt* stmt) {
    CommsMessage m;
    m.msg_id = colText(stmt, 0);
    m.sender_callsign = colText(stmt, 1);
    m.recipient = colText(stmt, 2);
    m.channel = colText(stmt, 3);
    m.preferred_transport = transportFromString(colText(stmt, 4));
    m.actual_transport = transportFromString(colText(stmt, 5));
    m.priority = priorityFromString(colText(stmt, 6));
    m.state = deliveryStateFromString(colText(stmt, 7));
    m.timestamp_utc = sqlite3_column_int64(stmt, 8);
    m.payload = colText(stmt, 9);
    if (sqlite3_column_int(stmt, 10) != 0) {
        GeoPoint gp;
        gp.lat = sqlite3_column_double(stmt, 11);
        gp.lon = sqlite3_column_double(stmt, 12);
        gp.alt_m = sqlite3_column_double(stmt, 13);
        m.position = gp;
    }
    if (sqlite3_column_type(stmt, 14) != SQLITE_NULL) {
        m.rx_snr_db = static_cast<float>(sqlite3_column_double(stmt, 14));
    }
    if (sqlite3_column_type(stmt, 15) != SQLITE_NULL) {
        m.rx_rssi_dbm = sqlite3_column_int(stmt, 15);
    }
    m.hop_count = sqlite3_column_int(stmt, 16);
    m.is_inbound = (sqlite3_column_int(stmt, 17) != 0);
    return m;
}

struct StmtGuard {
    sqlite3_stmt* stmt{nullptr};
    ~StmtGuard() {
        if (stmt) {
            sqlite3_finalize(stmt);
        }
    }
};

}  // namespace

Storage::~Storage() {
    close();
}

bool Storage::open(const std::string& db_path) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (db_) {
        sqlite3_close(db_);
        db_ = nullptr;
    }

    if (db_path != ":memory:") {
        std::error_code ec;
        const auto parent = std::filesystem::path(db_path).parent_path();
        if (!parent.empty()) {
            std::filesystem::create_directories(parent, ec);
        }
    }

    const int rc = sqlite3_open(db_path.c_str(), &db_);
    if (rc != SQLITE_OK) {
        std::cerr << "[OrdnanceComms] SQLite open error (" << db_path << "): "
                  << (db_ ? sqlite3_errmsg(db_) : "unknown") << "\n";
        if (db_) {
            sqlite3_close(db_);
            db_ = nullptr;
        }
        return false;
    }

    db_path_ = db_path;
    sqlite3_busy_timeout(db_, 3000);
    return initSchema();
}

void Storage::close() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (db_) {
        sqlite3_close(db_);
        db_ = nullptr;
    }
}

bool Storage::isOpen() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return db_ != nullptr;
}

std::string Storage::dbPath() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return db_path_;
}

bool Storage::execUnlocked(const std::string& sql) {
    char* err_msg = nullptr;
    const int rc = sqlite3_exec(db_, sql.c_str(), nullptr, nullptr, &err_msg);
    if (rc != SQLITE_OK) {
        std::cerr << "[OrdnanceComms] SQLite exec error: " << (err_msg ? err_msg : "unknown") << "\n";
        sqlite3_free(err_msg);
        return false;
    }
    return true;
}

bool Storage::initSchema() {
    if (!execUnlocked("PRAGMA journal_mode=WAL; PRAGMA synchronous=NORMAL; PRAGMA foreign_keys=ON;")) {
        return false;
    }

    const char* schema = R"SQL(
        CREATE TABLE IF NOT EXISTS channels (
            name TEXT PRIMARY KEY,
            description TEXT NOT NULL DEFAULT '',
            pinned_transport TEXT NOT NULL DEFAULT 'AUTO_PACE',
            unread_count INTEGER NOT NULL DEFAULT 0,
            last_activity_utc INTEGER NOT NULL DEFAULT 0
        );

        CREATE TABLE IF NOT EXISTS peers (
            peer_id TEXT PRIMARY KEY,
            callsign TEXT NOT NULL,
            transport TEXT NOT NULL,
            snr_db REAL NOT NULL DEFAULT 0.0,
            rssi_dbm INTEGER NOT NULL DEFAULT -100,
            hop_count INTEGER NOT NULL DEFAULT 0,
            has_position INTEGER NOT NULL DEFAULT 0,
            lat REAL NOT NULL DEFAULT 0.0,
            lon REAL NOT NULL DEFAULT 0.0,
            alt_m REAL NOT NULL DEFAULT 0.0,
            last_seen_utc INTEGER NOT NULL DEFAULT 0,
            status TEXT NOT NULL DEFAULT 'ONLINE'
        );

        CREATE TABLE IF NOT EXISTS messages (
            msg_id TEXT PRIMARY KEY,
            sender_callsign TEXT NOT NULL,
            recipient TEXT NOT NULL,
            channel TEXT NOT NULL,
            preferred_transport TEXT NOT NULL,
            actual_transport TEXT NOT NULL,
            priority TEXT NOT NULL,
            state TEXT NOT NULL,
            timestamp_utc INTEGER NOT NULL,
            payload TEXT NOT NULL,
            has_position INTEGER NOT NULL DEFAULT 0,
            lat REAL NOT NULL DEFAULT 0.0,
            lon REAL NOT NULL DEFAULT 0.0,
            alt_m REAL NOT NULL DEFAULT 0.0,
            rx_snr_db REAL,
            rx_rssi_dbm INTEGER,
            hop_count INTEGER NOT NULL DEFAULT 0,
            is_inbound INTEGER NOT NULL DEFAULT 0
        );

        CREATE INDEX IF NOT EXISTS idx_messages_channel_ts ON messages(channel, timestamp_utc);

        CREATE TABLE IF NOT EXISTS outbox (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            msg_id TEXT UNIQUE NOT NULL,
            attempts INTEGER NOT NULL DEFAULT 0,
            next_retry_utc INTEGER NOT NULL DEFAULT 0,
            last_error TEXT NOT NULL DEFAULT ''
        );

        INSERT OR IGNORE INTO channels (name, description, pinned_transport) VALUES
            ('PRIMARY', 'Primary tactical net', 'AUTO_PACE'),
            ('EMERGENCY', 'Emergency / FLASH traffic', 'AUTO_PACE'),
            ('OPSEC', 'Redacted operational channel', 'AUTO_PACE'),
            ('WX-INTEL', 'Weather & situational intel', 'AUTO_PACE'),
            ('LOGISTICS', 'Supply & movement coordination', 'AUTO_PACE'),
            ('KILOCW-HF', 'Long-range HF QRP Morse via KiloCW', 'HF_CW');
    )SQL";

    return execUnlocked(schema);
}

bool Storage::saveMessage(const CommsMessage& msg) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return false;

    const char* sql = R"SQL(
        INSERT OR IGNORE INTO messages (
            msg_id, sender_callsign, recipient, channel,
            preferred_transport, actual_transport, priority, state,
            timestamp_utc, payload, has_position, lat, lon, alt_m,
            rx_snr_db, rx_rssi_dbm, hop_count, is_inbound
        ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?);
    )SQL";

    StmtGuard g;
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) {
        return false;
    }

    const std::string pref = toString(msg.preferred_transport);
    const std::string act = toString(msg.actual_transport);
    const std::string prio = toString(msg.priority);
    const std::string st = toString(msg.state);

    sqlite3_bind_text(g.stmt, 1, msg.msg_id.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(g.stmt, 2, msg.sender_callsign.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(g.stmt, 3, msg.recipient.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(g.stmt, 4, msg.channel.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(g.stmt, 5, pref.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(g.stmt, 6, act.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(g.stmt, 7, prio.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(g.stmt, 8, st.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(g.stmt, 9, msg.timestamp_utc);
    sqlite3_bind_text(g.stmt, 10, msg.payload.c_str(), -1, SQLITE_TRANSIENT);
    if (msg.position.has_value()) {
        sqlite3_bind_int(g.stmt, 11, 1);
        sqlite3_bind_double(g.stmt, 12, msg.position->lat);
        sqlite3_bind_double(g.stmt, 13, msg.position->lon);
        sqlite3_bind_double(g.stmt, 14, msg.position->alt_m);
    } else {
        sqlite3_bind_int(g.stmt, 11, 0);
        sqlite3_bind_double(g.stmt, 12, 0.0);
        sqlite3_bind_double(g.stmt, 13, 0.0);
        sqlite3_bind_double(g.stmt, 14, 0.0);
    }
    if (msg.rx_snr_db.has_value()) {
        sqlite3_bind_double(g.stmt, 15, static_cast<double>(*msg.rx_snr_db));
    } else {
        sqlite3_bind_null(g.stmt, 15);
    }
    if (msg.rx_rssi_dbm.has_value()) {
        sqlite3_bind_int(g.stmt, 16, *msg.rx_rssi_dbm);
    } else {
        sqlite3_bind_null(g.stmt, 16);
    }
    sqlite3_bind_int(g.stmt, 17, msg.hop_count);
    sqlite3_bind_int(g.stmt, 18, msg.is_inbound ? 1 : 0);

    if (sqlite3_step(g.stmt) != SQLITE_DONE) {
        return false;
    }
    return sqlite3_changes(db_) > 0;
}

bool Storage::hasMessage(const std::string& msg_id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return false;

    StmtGuard g;
    if (sqlite3_prepare_v2(db_, "SELECT 1 FROM messages WHERE msg_id = ? LIMIT 1;", -1, &g.stmt, nullptr) != SQLITE_OK) {
        return false;
    }
    sqlite3_bind_text(g.stmt, 1, msg_id.c_str(), -1, SQLITE_TRANSIENT);
    return sqlite3_step(g.stmt) == SQLITE_ROW;
}

bool Storage::updateMessageState(
    const std::string& msg_id,
    DeliveryState new_state,
    std::optional<TransportType> actual_transport) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return false;

    const std::string st = toString(new_state);
    StmtGuard g;
    if (actual_transport.has_value()) {
        const std::string act = toString(*actual_transport);
        if (sqlite3_prepare_v2(
                db_,
                "UPDATE messages SET state = ?, actual_transport = ? WHERE msg_id = ?;",
                -1,
                &g.stmt,
                nullptr) != SQLITE_OK) {
            return false;
        }
        sqlite3_bind_text(g.stmt, 1, st.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(g.stmt, 2, act.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(g.stmt, 3, msg_id.c_str(), -1, SQLITE_TRANSIENT);
    } else {
        if (sqlite3_prepare_v2(
                db_,
                "UPDATE messages SET state = ? WHERE msg_id = ?;",
                -1,
                &g.stmt,
                nullptr) != SQLITE_OK) {
            return false;
        }
        sqlite3_bind_text(g.stmt, 1, st.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(g.stmt, 2, msg_id.c_str(), -1, SQLITE_TRANSIENT);
    }

    return sqlite3_step(g.stmt) == SQLITE_DONE && sqlite3_changes(db_) > 0;
}

std::optional<CommsMessage> Storage::getMessage(const std::string& msg_id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return std::nullopt;

    const char* sql = R"SQL(
        SELECT msg_id, sender_callsign, recipient, channel,
               preferred_transport, actual_transport, priority, state,
               timestamp_utc, payload, has_position, lat, lon, alt_m,
               rx_snr_db, rx_rssi_dbm, hop_count, is_inbound
        FROM messages WHERE msg_id = ? LIMIT 1;
    )SQL";

    StmtGuard g;
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) {
        return std::nullopt;
    }
    sqlite3_bind_text(g.stmt, 1, msg_id.c_str(), -1, SQLITE_TRANSIENT);
    if (sqlite3_step(g.stmt) == SQLITE_ROW) {
        return messageFromStmt(g.stmt);
    }
    return std::nullopt;
}

std::vector<CommsMessage> Storage::getMessagesByChannel(const std::string& channel, std::size_t limit) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<CommsMessage> out;
    if (!db_) return out;

    const char* sql = R"SQL(
        SELECT msg_id, sender_callsign, recipient, channel,
               preferred_transport, actual_transport, priority, state,
               timestamp_utc, payload, has_position, lat, lon, alt_m,
               rx_snr_db, rx_rssi_dbm, hop_count, is_inbound
        FROM messages
        WHERE channel = ?
        ORDER BY timestamp_utc DESC, rowid DESC
        LIMIT ?;
    )SQL";

    StmtGuard g;
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) {
        return out;
    }
    sqlite3_bind_text(g.stmt, 1, channel.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(g.stmt, 2, static_cast<int64_t>(limit));

    while (sqlite3_step(g.stmt) == SQLITE_ROW) {
        out.push_back(messageFromStmt(g.stmt));
    }
    std::reverse(out.begin(), out.end());
    return out;
}

std::vector<CommsMessage> Storage::getRecentMessages(std::size_t limit) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<CommsMessage> out;
    if (!db_) return out;

    const char* sql = R"SQL(
        SELECT msg_id, sender_callsign, recipient, channel,
               preferred_transport, actual_transport, priority, state,
               timestamp_utc, payload, has_position, lat, lon, alt_m,
               rx_snr_db, rx_rssi_dbm, hop_count, is_inbound
        FROM messages
        ORDER BY timestamp_utc DESC, rowid DESC
        LIMIT ?;
    )SQL";

    StmtGuard g;
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) {
        return out;
    }
    sqlite3_bind_int64(g.stmt, 1, static_cast<int64_t>(limit));

    while (sqlite3_step(g.stmt) == SQLITE_ROW) {
        out.push_back(messageFromStmt(g.stmt));
    }
    std::reverse(out.begin(), out.end());
    return out;
}

std::size_t Storage::messageCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return 0;

    StmtGuard g;
    if (sqlite3_prepare_v2(db_, "SELECT COUNT(*) FROM messages;", -1, &g.stmt, nullptr) != SQLITE_OK) {
        return 0;
    }
    if (sqlite3_step(g.stmt) == SQLITE_ROW) {
        return static_cast<std::size_t>(sqlite3_column_int64(g.stmt, 0));
    }
    return 0;
}

bool Storage::enqueueOutbox(const std::string& msg_id, const std::string& error) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return false;

    const char* sql = R"SQL(
        INSERT INTO outbox (msg_id, attempts, next_retry_utc, last_error)
        VALUES (?, 0, ?, ?)
        ON CONFLICT(msg_id) DO UPDATE SET last_error = excluded.last_error;
    )SQL";

    StmtGuard g;
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) {
        return false;
    }
    sqlite3_bind_text(g.stmt, 1, msg_id.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(g.stmt, 2, nowUtcSeconds());
    sqlite3_bind_text(g.stmt, 3, error.c_str(), -1, SQLITE_TRANSIENT);
    return sqlite3_step(g.stmt) == SQLITE_DONE;
}

bool Storage::recordOutboxAttempt(const std::string& msg_id, int64_t next_retry_utc, const std::string& error) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return false;

    const char* sql = R"SQL(
        UPDATE outbox SET attempts = attempts + 1, next_retry_utc = ?, last_error = ?
        WHERE msg_id = ?;
    )SQL";

    StmtGuard g;
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) {
        return false;
    }
    sqlite3_bind_int64(g.stmt, 1, next_retry_utc);
    sqlite3_bind_text(g.stmt, 2, error.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(g.stmt, 3, msg_id.c_str(), -1, SQLITE_TRANSIENT);
    return sqlite3_step(g.stmt) == SQLITE_DONE;
}

bool Storage::dequeueOutbox(const std::string& msg_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return false;

    StmtGuard g;
    if (sqlite3_prepare_v2(db_, "DELETE FROM outbox WHERE msg_id = ?;", -1, &g.stmt, nullptr) != SQLITE_OK) {
        return false;
    }
    sqlite3_bind_text(g.stmt, 1, msg_id.c_str(), -1, SQLITE_TRANSIENT);
    return sqlite3_step(g.stmt) == SQLITE_DONE;
}

std::vector<OutboxEntry> Storage::getPendingOutbox(int64_t now_utc) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<OutboxEntry> out;
    if (!db_) return out;

    const char* sql = R"SQL(
        SELECT msg_id, attempts, next_retry_utc, last_error
        FROM outbox WHERE next_retry_utc <= ? ORDER BY id ASC;
    )SQL";

    StmtGuard g;
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) {
        return out;
    }
    sqlite3_bind_int64(g.stmt, 1, now_utc);
    while (sqlite3_step(g.stmt) == SQLITE_ROW) {
        OutboxEntry e;
        e.msg_id = colText(g.stmt, 0);
        e.attempts = sqlite3_column_int(g.stmt, 1);
        e.next_retry_utc = sqlite3_column_int64(g.stmt, 2);
        e.last_error = colText(g.stmt, 3);
        out.push_back(std::move(e));
    }
    return out;
}

std::size_t Storage::outboxDepth() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return 0;

    StmtGuard g;
    if (sqlite3_prepare_v2(db_, "SELECT COUNT(*) FROM outbox;", -1, &g.stmt, nullptr) != SQLITE_OK) {
        return 0;
    }
    if (sqlite3_step(g.stmt) == SQLITE_ROW) {
        return static_cast<std::size_t>(sqlite3_column_int64(g.stmt, 0));
    }
    return 0;
}

bool Storage::upsertPeer(const PeerInfo& peer) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return false;

    const char* sql = R"SQL(
        INSERT INTO peers (
            peer_id, callsign, transport, snr_db, rssi_dbm, hop_count,
            has_position, lat, lon, alt_m, last_seen_utc, status
        ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
        ON CONFLICT(peer_id) DO UPDATE SET
            callsign = excluded.callsign,
            transport = excluded.transport,
            snr_db = excluded.snr_db,
            rssi_dbm = excluded.rssi_dbm,
            hop_count = excluded.hop_count,
            has_position = excluded.has_position,
            lat = excluded.lat,
            lon = excluded.lon,
            alt_m = excluded.alt_m,
            last_seen_utc = excluded.last_seen_utc,
            status = excluded.status;
    )SQL";

    StmtGuard g;
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) {
        return false;
    }
    const std::string tr = toString(peer.transport);
    sqlite3_bind_text(g.stmt, 1, peer.peer_id.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(g.stmt, 2, peer.callsign.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(g.stmt, 3, tr.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_double(g.stmt, 4, static_cast<double>(peer.snr_db));
    sqlite3_bind_int(g.stmt, 5, peer.rssi_dbm);
    sqlite3_bind_int(g.stmt, 6, peer.hop_count);
    if (peer.position.has_value()) {
        sqlite3_bind_int(g.stmt, 7, 1);
        sqlite3_bind_double(g.stmt, 8, peer.position->lat);
        sqlite3_bind_double(g.stmt, 9, peer.position->lon);
        sqlite3_bind_double(g.stmt, 10, peer.position->alt_m);
    } else {
        sqlite3_bind_int(g.stmt, 7, 0);
        sqlite3_bind_double(g.stmt, 8, 0.0);
        sqlite3_bind_double(g.stmt, 9, 0.0);
        sqlite3_bind_double(g.stmt, 10, 0.0);
    }
    sqlite3_bind_int64(g.stmt, 11, peer.last_seen_utc > 0 ? peer.last_seen_utc : nowUtcSeconds());
    sqlite3_bind_text(g.stmt, 12, peer.status.c_str(), -1, SQLITE_TRANSIENT);
    return sqlite3_step(g.stmt) == SQLITE_DONE;
}

std::vector<PeerInfo> Storage::getPeers() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<PeerInfo> out;
    if (!db_) return out;

    const char* sql = R"SQL(
        SELECT peer_id, callsign, transport, snr_db, rssi_dbm, hop_count,
               has_position, lat, lon, alt_m, last_seen_utc, status
        FROM peers ORDER BY last_seen_utc DESC;
    )SQL";

    StmtGuard g;
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) {
        return out;
    }
    while (sqlite3_step(g.stmt) == SQLITE_ROW) {
        PeerInfo p;
        p.peer_id = colText(g.stmt, 0);
        p.callsign = colText(g.stmt, 1);
        p.transport = transportFromString(colText(g.stmt, 2));
        p.snr_db = static_cast<float>(sqlite3_column_double(g.stmt, 3));
        p.rssi_dbm = sqlite3_column_int(g.stmt, 4);
        p.hop_count = sqlite3_column_int(g.stmt, 5);
        if (sqlite3_column_int(g.stmt, 6) != 0) {
            GeoPoint gp;
            gp.lat = sqlite3_column_double(g.stmt, 7);
            gp.lon = sqlite3_column_double(g.stmt, 8);
            gp.alt_m = sqlite3_column_double(g.stmt, 9);
            p.position = gp;
        }
        p.last_seen_utc = sqlite3_column_int64(g.stmt, 10);
        p.status = colText(g.stmt, 11);
        out.push_back(std::move(p));
    }
    return out;
}

std::size_t Storage::peerCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return 0;

    StmtGuard g;
    if (sqlite3_prepare_v2(db_, "SELECT COUNT(*) FROM peers;", -1, &g.stmt, nullptr) != SQLITE_OK) {
        return 0;
    }
    if (sqlite3_step(g.stmt) == SQLITE_ROW) {
        return static_cast<std::size_t>(sqlite3_column_int64(g.stmt, 0));
    }
    return 0;
}

bool Storage::ensureChannel(const std::string& name, const std::string& description) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return false;

    StmtGuard g;
    if (sqlite3_prepare_v2(
            db_,
            "INSERT OR IGNORE INTO channels (name, description) VALUES (?, ?);",
            -1,
            &g.stmt,
            nullptr) != SQLITE_OK) {
        return false;
    }
    sqlite3_bind_text(g.stmt, 1, name.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(g.stmt, 2, description.c_str(), -1, SQLITE_TRANSIENT);
    return sqlite3_step(g.stmt) == SQLITE_DONE;
}

bool Storage::setChannelPinnedTransport(const std::string& name, TransportType transport) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return false;

    const std::string tr = toString(transport);
    StmtGuard g;
    if (sqlite3_prepare_v2(
            db_,
            "UPDATE channels SET pinned_transport = ? WHERE name = ?;",
            -1,
            &g.stmt,
            nullptr) != SQLITE_OK) {
        return false;
    }
    sqlite3_bind_text(g.stmt, 1, tr.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(g.stmt, 2, name.c_str(), -1, SQLITE_TRANSIENT);
    return sqlite3_step(g.stmt) == SQLITE_DONE;
}

bool Storage::incrementChannelUnread(const std::string& name, int64_t activity_utc) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return false;

    const char* sql = R"SQL(
        INSERT INTO channels (name, unread_count, last_activity_utc)
        VALUES (?, 1, ?)
        ON CONFLICT(name) DO UPDATE SET
            unread_count = unread_count + 1,
            last_activity_utc = excluded.last_activity_utc;
    )SQL";

    StmtGuard g;
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) {
        return false;
    }
    sqlite3_bind_text(g.stmt, 1, name.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(g.stmt, 2, activity_utc);
    return sqlite3_step(g.stmt) == SQLITE_DONE;
}

bool Storage::markChannelRead(const std::string& name) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return false;

    StmtGuard g;
    if (sqlite3_prepare_v2(db_, "UPDATE channels SET unread_count = 0 WHERE name = ?;", -1, &g.stmt, nullptr) != SQLITE_OK) {
        return false;
    }
    sqlite3_bind_text(g.stmt, 1, name.c_str(), -1, SQLITE_TRANSIENT);
    return sqlite3_step(g.stmt) == SQLITE_DONE;
}

std::vector<ChannelInfo> Storage::getChannels() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<ChannelInfo> out;
    if (!db_) return out;

    const char* sql = R"SQL(
        SELECT name, description, pinned_transport, unread_count, last_activity_utc
        FROM channels ORDER BY rowid ASC;
    )SQL";

    StmtGuard g;
    if (sqlite3_prepare_v2(db_, sql, -1, &g.stmt, nullptr) != SQLITE_OK) {
        return out;
    }
    while (sqlite3_step(g.stmt) == SQLITE_ROW) {
        ChannelInfo ch;
        ch.name = colText(g.stmt, 0);
        ch.description = colText(g.stmt, 1);
        ch.pinned_transport = transportFromString(colText(g.stmt, 2));
        ch.unread_count = sqlite3_column_int(g.stmt, 3);
        ch.last_activity_utc = sqlite3_column_int64(g.stmt, 4);
        out.push_back(std::move(ch));
    }
    return out;
}

}  // namespace ordnance::comms
