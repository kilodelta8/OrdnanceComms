/**
 * @file        tests/mock_zmq_publisher.cpp
 * @brief       Lightweight ZeroMQ PUB helper binary for headless integration testing (verify_all.sh).
 * @author      John S. Durham
 * @date        2026-12-10
 * @version     0.2.0-alpha
 * @copyright   GNU General Public License v3.0 (GPL-3.0)
 *
 * @details
 * Binds a temporary ZeroMQ PUB socket and publishes multipart [topic][payload] frames
 * (e.g., ordnance.rf.decoded) to test live daemon ingestion without Python pyzmq dependencies.
 *
 * @see         https://kilodelta8.github.io/OrdnanceComms/
 * @ingroup     OrdnanceComms
 */

#include <zmq.h>

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <thread>

// Lightweight ZMQ PUB helper for headless end-to-end integration tests (verify_all.sh).
// Usage: mock_zmq_publisher <bind_endpoint> <topic> <payload> [repeats] [interval_ms]
int main(int argc, char* argv[]) {
    if (argc < 4) {
        std::cerr << "Usage: mock_zmq_publisher <bind_endpoint> <topic> <payload> [repeats] [interval_ms]\n";
        return 2;
    }

    const std::string endpoint = argv[1];
    const std::string topic = argv[2];
    const std::string payload = argv[3];
    const int repeats = (argc >= 5) ? std::atoi(argv[4]) : 8;
    const int interval_ms = (argc >= 6) ? std::atoi(argv[5]) : 250;

    void* ctx = zmq_ctx_new();
    void* pub = zmq_socket(ctx, ZMQ_PUB);
    const int linger = 0;
    zmq_setsockopt(pub, ZMQ_LINGER, &linger, sizeof(linger));

    if (zmq_bind(pub, endpoint.c_str()) != 0) {
        std::cerr << "Failed to bind ZMQ PUB on " << endpoint << ": " << zmq_strerror(zmq_errno()) << "\n";
        zmq_close(pub);
        zmq_ctx_term(ctx);
        return 1;
    }

    // Give subscribers time to complete ZMQ subscription handshake
    std::this_thread::sleep_for(std::chrono::milliseconds(300));

    for (int i = 0; i < repeats; ++i) {
        zmq_send(pub, topic.data(), topic.size(), ZMQ_SNDMORE);
        zmq_send(pub, payload.data(), payload.size(), 0);
        std::this_thread::sleep_for(std::chrono::milliseconds(interval_ms));
    }

    zmq_close(pub);
    zmq_ctx_term(ctx);
    return 0;
}
