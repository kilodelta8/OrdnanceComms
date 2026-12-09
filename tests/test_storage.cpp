#include <cassert>
#include <iostream>

#include "ordnance/comms/core/Message.hpp"
#include "ordnance/comms/core/Storage.hpp"

using namespace ordnance::comms;

int main() {
    Storage storage;
    assert(storage.open(":memory:"));
    assert(storage.isOpen());

    // Default channels seeded
    const auto channels = storage.getChannels();
    assert(channels.size() >= 6);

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

    assert(storage.saveMessage(m));
    assert(!storage.saveMessage(m));  // Duplicate ignored
    assert(storage.hasMessage(m.msg_id));
    assert(storage.messageCount() == 1);

    // State transitions: QUEUED -> TX_SENT -> ACKED
    assert(storage.updateMessageState(m.msg_id, DeliveryState::TX_SENT, TransportType::MESHTASTIC));
    auto loaded = storage.getMessage(m.msg_id);
    assert(loaded.has_value());
    assert(loaded->state == DeliveryState::TX_SENT);
    assert(loaded->actual_transport == TransportType::MESHTASTIC);
    assert(loaded->position.has_value());

    assert(storage.updateMessageState(m.msg_id, DeliveryState::ACKED));
    loaded = storage.getMessage(m.msg_id);
    assert(loaded.has_value());
    assert(loaded->state == DeliveryState::ACKED);

    // Outbox lifecycle
    assert(storage.enqueueOutbox(m.msg_id, "Temporary link drop"));
    assert(storage.outboxDepth() == 1);
    const auto pending = storage.getPendingOutbox(nowUtcSeconds() + 5);
    assert(pending.size() == 1);
    assert(pending[0].msg_id == m.msg_id);

    assert(storage.recordOutboxAttempt(m.msg_id, nowUtcSeconds() + 30, "Retry 1"));
    assert(storage.dequeueOutbox(m.msg_id));
    assert(storage.outboxDepth() == 0);

    // Peer persistence
    PeerInfo peer;
    peer.peer_id = "W8OPS@MESHTASTIC";
    peer.callsign = "W8OPS";
    peer.transport = TransportType::MESHTASTIC;
    peer.snr_db = 9.5f;
    peer.rssi_dbm = -74;
    peer.hop_count = 1;
    peer.last_seen_utc = nowUtcSeconds();
    assert(storage.upsertPeer(peer));
    assert(storage.peerCount() == 1);
    const auto peers = storage.getPeers();
    assert(peers.size() == 1 && peers[0].callsign == "W8OPS");

    // CBOR round-trip verification
    const auto cbor = m.toCbor();
    const CommsMessage decoded = CommsMessage::fromCbor(cbor);
    assert(decoded.msg_id == m.msg_id);
    assert(decoded.payload == m.payload);
    assert(decoded.position.has_value());

    storage.close();
    std::cout << "[PASS] test_storage\n";
    return 0;
}
