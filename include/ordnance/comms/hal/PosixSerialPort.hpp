/**
 * @file        include/ordnance/comms/hal/PosixSerialPort.hpp
 * @brief       Cross-platform POSIX termios serial abstraction and USB-UART radio discovery.
 * @author      John S. Durham
 * @date        2026-12-10
 * @version     0.2.0-alpha
 * @copyright   GNU General Public License v3.0 (GPL-3.0)
 *
 * @details
 * Provides zero-dependency raw 8N1 serial I/O using POSIX termios and poll() across
 * Linux (/dev/ttyUSB*, /dev/ttyACM*, /dev/serial/by-id/) and macOS (/dev/cu.usbserial-*,
 * /dev/cu.usbmodem-*, /dev/cu.SLAB_USBtoUART*). Includes automatic VID/PID enumeration for
 * common LoRa radio bridges (CP210x, CH340/CH9102, FTDI, Espressif, RAK/nRF52) and
 * exponential backoff reconnection for field hot-plug resilience.
 *
 * @see         https://kilodelta8.github.io/OrdnanceComms/
 * @ingroup     OrdnanceComms
 */

#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace ordnance::comms {

struct SerialPortInfo {
    std::string device_path;
    std::string vid;
    std::string pid;
    std::string chip_family;
    std::string description;
    bool is_known_lora_bridge{false};
};

class SerialEnumerator {
public:
    // Scans platform serial paths and enriches with USB VID/PID metadata where available.
    [[nodiscard]] static std::vector<SerialPortInfo> scanPorts();

    // Resolves a known VID:PID pair to a human-readable chip/radio family.
    [[nodiscard]] static std::string identifyChip(const std::string& vid_hex, const std::string& pid_hex);
};

class PosixSerialPort {
public:
    PosixSerialPort() = default;
    ~PosixSerialPort();

    PosixSerialPort(const PosixSerialPort&) = delete;
    PosixSerialPort& operator=(const PosixSerialPort&) = delete;

    // Opens a serial device (or virtual PTY) in raw 8N1 non-blocking mode.
    bool open(const std::string& device_path, int baud_rate = 115200, bool hw_flow_control = false);
    void close();

    [[nodiscard]] bool isOpen() const { return fd_ >= 0; }
    [[nodiscard]] int fd() const { return fd_; }
    [[nodiscard]] std::string devicePath() const { return device_path_; }
    [[nodiscard]] int baudRate() const { return baud_rate_; }
    [[nodiscard]] std::string lastError() const { return last_error_; }

    // Writes all bytes with poll(POLLOUT) up to timeout_ms. Returns bytes written or -1 on error.
    ssize_t writeAll(const uint8_t* data, std::size_t len, int timeout_ms = 250);

    // Reads available bytes up to max_len using poll(POLLIN) with timeout_ms (0 = non-blocking).
    // Returns >0 bytes read, 0 on timeout/no data, -1 on fatal/disconnect error.
    ssize_t readAvailable(uint8_t* buffer, std::size_t max_len, int timeout_ms = 0);

    // Exponential backoff reconnect helper for unplugged/replugged USB radios.
    bool attemptReconnect();
    void resetBackoff();

private:
    bool configureTermios(int fd, int baud_rate, bool hw_flow_control);

    int fd_{-1};
    std::string device_path_;
    int baud_rate_{115200};
    bool hw_flow_control_{false};
    std::string last_error_;

    int reconnect_attempts_{0};
    std::chrono::steady_clock::time_point next_reconnect_time_{};
};

}  // namespace ordnance::comms
