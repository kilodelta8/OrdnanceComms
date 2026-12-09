#!/usr/bin/env bash
set -euo pipefail

BUILD_DIR="${1:-build}"
BIN="${BUILD_DIR}/ordnance-comms"
MOCK_PUB="${BUILD_DIR}/tests/mock_zmq_publisher"

if [[ ! -x "${BIN}" ]]; then
    echo "[ERROR] Binary not found: ${BIN}"
    exit 1
fi
if [[ ! -x "${MOCK_PUB}" ]]; then
    echo "[ERROR] Mock ZMQ publisher not found: ${MOCK_PUB}"
    exit 1
fi

TMP_DIR="$(mktemp -d)"
trap 'rm -rf "${TMP_DIR}"' EXIT

DB_PATH="${TMP_DIR}/comms.sqlite3"
EMCON_FILE="${TMP_DIR}/emcon.state"
OP_CFG="${TMP_DIR}/operator.toml"
COMMS_CFG="${TMP_DIR}/comms.toml"
ZMQ_PUB_SOCK="ipc://${TMP_DIR}/bus.pub.sock"
ZMQ_SUB_SOCK="ipc://${TMP_DIR}/bus.sub.sock"

cat > "${OP_CFG}" <<EOF
callsign = "KD8ALPHA"
grid_square = "EM79"
tactical_unit = "ORDNANCE-1"
EOF

cat > "${COMMS_CFG}" <<EOF
[general]
db_path = "${DB_PATH}"
emcon_state_file = "${EMCON_FILE}"
default_channel = "PRIMARY"

[ipc]
enabled = true
sub_endpoint = "${ZMQ_PUB_SOCK}"
pub_endpoint = "${ZMQ_SUB_SOCK}"
fallback_sub_endpoint = "${ZMQ_PUB_SOCK}"
fallback_pub_endpoint = "${ZMQ_SUB_SOCK}"

[pace]
order = ["ip_manet", "meshtastic", "meshcore", "hf_cw"]

[transports.ip_manet]
enabled = true
multicast_group = "239.255.73.88"
port = 47399
enable_loopback = true
peers = ["127.0.0.1:47399"]

[transports.meshtastic]
enabled = true
serial_device = "/dev/nonexistent-meshtastic"
use_ordnance_mesh_bridge = true

[transports.meshcore]
enabled = true
serial_device = "/dev/nonexistent-meshcore"

[transports.hf_cw]
enabled = true
wpm = 18
max_burst_chars = 120
EOF

echo "=== [1/5] Running CTest C++ unit tests ==="
ctest --test-dir "${BUILD_DIR}" --output-on-failure

echo "=== [2/5] Verifying --status --json under EMCON_NORMAL ==="
echo "EMCON_NORMAL" > "${EMCON_FILE}"
STATUS_JSON="$("${BIN}" --status --json --config "${COMMS_CFG}" --operator-config "${OP_CFG}")"
echo "${STATUS_JSON}" | python3 -c '
import json, sys
d = json.load(sys.stdin)
assert d["operator"]["callsign"] == "KD8ALPHA", d
assert d["emcon"]["level"] == "EMCON_NORMAL", d
assert d["emcon"]["tx_allowed"] is True, d
for t in ["IP_MANET", "MESHTASTIC", "MESHCORE", "HF_CW"]:
    assert t in d["transports"], f"missing {t}"
print("  OK: status JSON contains all 4 transports & EMCON_NORMAL")
'

echo "=== [3/5] Verifying EMCON_SILENT hard-blocks --send ==="
echo "EMCON_SILENT" > "${EMCON_FILE}"
set +e
BLOCKED_JSON="$("${BIN}" --send --json --channel PRIMARY --transport AUTO --config "${COMMS_CFG}" --operator-config "${OP_CFG}" "SILENT TEST SHOULD BLOCK")"
RC=$?
set -e
if [[ "${RC}" -ne 3 ]]; then
    echo "[FAIL] Expected exit code 3 under EMCON_SILENT, got ${RC}"
    exit 1
fi
echo "${BLOCKED_JSON}" | python3 -c '
import json, sys
d = json.load(sys.stdin)
assert d["state"] == "BLOCKED_EMCON", d
print("  OK: TX hard-blocked with state BLOCKED_EMCON (exit 3)")
'

echo "=== [4/5] Verifying --send succeeds under EMCON_NORMAL ==="
echo "EMCON_NORMAL" > "${EMCON_FILE}"
SENT_JSON="$("${BIN}" --send --json --channel PRIMARY --transport AUTO --config "${COMMS_CFG}" --operator-config "${OP_CFG}" "BASECAMP ESTABLISHED GRID EM79")"
echo "${SENT_JSON}" | python3 -c '
import json, sys
d = json.load(sys.stdin)
assert d["state"] == "TX_SENT", d
assert d["sender_callsign"] == "KD8ALPHA", d
assert d["payload"] == "BASECAMP ESTABLISHED GRID EM79", d
print(f"  OK: Sent {d[\"msg_id\"]} via {d[\"actual_transport\"]}")
'

echo "=== [5/5] Verifying mock ZMQ ordnance.rf.decoded ingestion into SQLite & --status --json ==="
MOCK_PAYLOAD='{"msg_id":"KILOCW-TEST-001","callsign":"W8QRP","text":"CQ DE W8QRP GRID EM79 K","snr_db":4.5,"wpm":18}'

# Start mock ZMQ PUB server in background
"${MOCK_PUB}" "${ZMQ_PUB_SOCK}" "ordnance.rf.decoded" "${MOCK_PAYLOAD}" 12 200 &
PUB_PID=$!

# Start ordnance-comms --daemon briefly to ingest the live ZMQ frame
"${BIN}" --daemon --config "${COMMS_CFG}" --operator-config "${OP_CFG}" > "${TMP_DIR}/daemon.log" 2>&1 &
DAEMON_PID=$!

sleep 1.8
kill -TERM "${DAEMON_PID}" 2>/dev/null || true
wait "${DAEMON_PID}" 2>/dev/null || true
wait "${PUB_PID}" 2>/dev/null || true

# Verify ingested CW frame in SQLite and via --status --json
python3 - "${DB_PATH}" <<'PY'
import sqlite3, sys
conn = sqlite3.connect(sys.argv[1])
cur = conn.cursor()
cur.execute("SELECT msg_id, sender_callsign, channel, actual_transport, state, payload FROM messages WHERE msg_id = 'KILOCW-TEST-001'")
row = cur.fetchone()
assert row is not None, "KILOCW-TEST-001 not found in SQLite!"
assert row[1] == "W8QRP", row
assert row[2] == "KILOCW-HF", row
assert row[3] == "HF_CW", row
assert row[4] == "RX_RECEIVED", row
assert "W8QRP" in row[5], row
print("  OK: Verified KILOCW-TEST-001 in SQLite:", row)
PY

FINAL_STATUS="$("${BIN}" --status --json --config "${COMMS_CFG}" --operator-config "${OP_CFG}")"
echo "${FINAL_STATUS}" | python3 -c '
import json, sys
d = json.load(sys.stdin)
assert d["storage"]["message_count"] >= 3, d
assert d["storage"]["peer_count"] >= 1, d
print(f"  OK: --status --json reports message_count={d[\"storage\"][\"message_count\"]}, peer_count={d[\"storage\"][\"peer_count\"]}")
'

echo "=== ALL VERIFICATION CHECKS PASSED ==="
