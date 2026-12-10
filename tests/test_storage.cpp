/**
 * @file        tests/test_storage.cpp
 * @brief       Unit tests for SQLite3 Storage persistence, deduplication, outbox, and CBOR.
 * @author      John S. Durham
 * @date        2026-12-10
 * @version     0.2.0-alpha
 * @copyright   GNU General Public License v3.0 (GPL-3.0)
 *
 * @details
 * Validates default channel seeding, message state transitions (QUEUED -> TX_SENT -> ACKED),
 * duplicate msg_id suppression, outbox retry tracking, peer upserts, and CBOR round-trip.
 *
 * @see         https://kilodelta8.github.io/OrdnanceComms/
 * @ingroup     OrdnanceComms
 */

#include <cstdlib>
#include <iostream>

#include "ordnance/comms/core/Message.hpp"
#include "ordnance/comms/core/Storage.hpp"

#define REQUIRE(cond)                                                              \
    do {                                                                           \
        if (!(cond)) {                                                             \
            std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << ": " #cond "\n"; \
            std::exit(1);                                                          \
        }                                                                          \
    } while (0)

using namespace ordnance::comms;

int main() {
    Storage storage;
    REQUIRE(storage.open(":memory:"));
    REQUIRE(storage.isOpen());

    // Default channels seeded
    const auto channels = storage.getChannels();
    REQUIRE(channels.size() >= 6);

    // Save message & check deduplication
    CommsMessage m;
    m.msg_id = "KD8STOR-1000-0001";
    m.sender_callsign = "KD8STOR";
    m.recipient = "ALL";
    m.channel = "PRIMARY";
    m.preferred_transport = TransportType::AUTO_PACE;
    m.actual_transport = TransportType::AUTO_PACE;
    m.priority = Priority::IMMEDIATE;
    m.state = DeliveryState::QUEUED;
    m.timestamp_utc = nowUtcSeconds();
    m.payload = "SQLITE STORAGE CHECK GRID EM79";
    m.position = GeoPoint{39.1031, -84.5120, 147.0};

    REQUIRE(storage.saveMessage(m));
    REQUIRE(!storage.saveMessage(m));  // Duplicate ignored
    REQUIRE(storage.hasMessage(m.msg_id));
    REQUIRE(storage.messageCount() == 1);

    // State transitions: QUEUED -> TX_SENT -> ACKED
    REQUIRE(storage.updateMessageState(m.msg_id, DeliveryState::TX_SENT, TransportType::MESHTASTIC));
    auto loaded = storage.getMessage(m.msg_id);
    REQUIRE(loaded.has_value());
    REQUIRE(loaded->state == DeliveryState::TX_SENT);
    REQUIRE(loaded->actual_transport == TransportType::MESHTASTIC);
    REQUIRE(loaded->position.has_value());

    REQUIRE(storage.updateMessageState(m.msg_id, DeliveryState::ACKED));
    loaded = storage.getMessage(m.msg_id);
    REQUIRE(loaded.has_value());
    REQUIRE(loaded->state == DeliveryState::ACKED);

    // Outbox lifecycle
    REQUIRE(storage.enqueueOutbox(m.msg_id, "Temporary link drop"));
    REQUIRE(storage.outboxDepth() == 1);
    const auto pending = storage.getPendingOutbox(nowUtcSeconds() + 5);
    REQUIRE(pending.size() == 1);
    REQUIRE(pending[0].msg_id == m.msg_id);

    REQUIRE(storage.recordOutboxAttempt(m.msg_id, nowUtcSeconds() + 30, "Retry 1"));
    REQUIRE(storage.dequeueOutbox(m.msg_id));
    REQUIRE(storage.outboxDepth() == 0);

    // Peer persistence
    PeerInfo peer;
    peer.peer_id = "W8OPS@MESHTASTIC";
    peer.callsign = "W8OPS";
    peer.transport = TransportType::MESHTASTIC;
    peer.snr_db = 9.5f;
    peer.rssi_dbm = -74;
    peer.hop_count = 1;
    peer.last_seen_utc = nowUtcSeconds();
    REQUIRE(storage.upsertPeer(peer));
    REQUIRE(storage.peerCount() == 1);
    const auto peers = storage.getPeers();
    REQUIRE(peers.size() == 1 && peers[0].callsign == "W8OPS");

    // CBOR round-trip verification
    const auto cbor = m.toCbor();
    const CommsMessage decoded = CommsMessage::fromCbor(cbor);
    REQUIRE(decoded.msg_id == m.msg_id);
    REQUIRE(decoded.payload == m.payload);
    REQUIRE(decoded.position.has_value());

    storage.close();
    std::cout << "[PASS] test_storage\n";
    return 0;
}
