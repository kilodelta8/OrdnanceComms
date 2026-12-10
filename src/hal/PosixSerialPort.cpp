/**
 * @file        src/hal/PosixSerialPort.cpp
 * @brief       Cross-platform POSIX serial port I/O and USB-UART bridge discovery implementation.
 * @author      John S. Durham
 * @date        2026-12-10
 * @version     0.2.0-alpha
 * @copyright   GNU General Public License v3.0 (GPL-3.0)
 *
 * @details
 * Implements non-blocking termios configuration (9600..921600 baud, raw 8N1), poll()-timed
 * reads and writes, exponential backoff hot-plug reconnection, and Linux sysfs / macOS
 * /dev/cu.* serial enumeration for Meshtastic and MeshCore hardware radios.
 *
 * @see         https://kilodelta8.github.io/OrdnanceComms/
 * @ingroup     OrdnanceComms
 */

#include "ordnance/comms/hal/PosixSerialPort.hpp"

#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

#if defined(__APPLE__)
#include <IOKit/serial/ioss.h>
#endif

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace ordnance::comms {

namespace {

std::string toUpperHex(std::string s) {
    s.erase(std::remove_if(s.begin(), s.end(), [](unsigned char c) {
        return std::isspace(c);
    }), s.end());
    for (char& c : s) {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    return s;
}

#if defined(__linux__)
std::string readSmallFile(const std::filesystem::path& p) {
    std::ifstream ifs(p);
    if (!ifs.is_open()) return {};
    std::string line;
    std::getline(ifs, line);
    return toUpperHex(line);
}
#endif

speed_t posixBaudConstant(int baud) {
    switch (baud) {
        case 9600: return B9600;
        case 19200: return B19200;
        case 38400: return B38400;
        case 57600: return B57600;
        case 115200: return B115200;
#ifdef B230400
        case 230400: return B230400;
#endif
#ifdef B921600
        case 921600: return B921600;
#endif
        default: return B115200;
    }
}

}  // namespace

std::string SerialEnumerator::identifyChip(const std::string& vid_hex, const std::string& pid_hex) {
    const std::string key = toUpperHex(vid_hex) + ":" + toUpperHex(pid_hex);
    if (key == "10C4:EA60") return "CP210x (Silicon Labs)";
    if (key == "1A86:7523") return "CH340 (WCH)";
    if (key == "1A86:55D4") return "CH9102 (WCH)";
    if (key == "0403:6001") return "FT232R (FTDI)";
    if (key == "303A:1001") return "Espressif ESP32-S3 Native USB";
    if (key == "239A:8029") return "RAK WisBlock / nRF52840";
    return {};
}

std::vector<SerialPortInfo> SerialEnumerator::scanPorts() {
    std::vector<SerialPortInfo> ports;
    std::error_code ec;

#if defined(__linux__)
    const std::filesystem::path sys_tty("/sys/class/tty");
    if (std::filesystem::exists(sys_tty, ec) && !ec) {
        for (const auto& entry : std::filesystem::directory_iterator(sys_tty, ec)) {
            const std::string name = entry.path().filename().string();
            if (name.rfind("ttyUSB", 0) != 0 && name.rfind("ttyACM", 0) != 0) {
                continue;
            }
            SerialPortInfo info;
            info.device_path = "/dev/" + name;

            // Walk up sysfs device hierarchy to locate idVendor / idProduct
            std::filesystem::path dev_dir = entry.path() / "device";
            for (int depth = 0; depth < 3; ++depth) {
                const auto vid_path = dev_dir / "idVendor";
                const auto pid_path = dev_dir / "idProduct";
                if (std::filesystem::exists(vid_path, ec) && std::filesystem::exists(pid_path, ec)) {
                    info.vid = readSmallFile(vid_path);
                    info.pid = readSmallFile(pid_path);
                    break;
                }
                dev_dir = dev_dir / "..";
            }

            info.chip_family = identifyChip(info.vid, info.pid);
            info.is_known_lora_bridge = !info.chip_family.empty();
            info.description = info.is_known_lora_bridge
                                   ? (info.chip_family + " [" + info.vid + ":" + info.pid + "]")
                                   : ("USB Serial " + name);
            ports.push_back(std::move(info));
        }
    }
#elif defined(__APPLE__)
    const std::filesystem::path dev_dir("/dev");
    if (std::filesystem::exists(dev_dir, ec) && !ec) {
        for (const auto& entry : std::filesystem::directory_iterator(dev_dir, ec)) {
            const std::string name = entry.path().filename().string();
            const bool is_usb =
                (name.rfind("cu.usbserial-", 0) == 0) ||
                (name.rfind("cu.usbmodem", 0) == 0) ||
                (name.rfind("cu.SLAB_USBtoUART", 0) == 0) ||
                (name.rfind("cu.wchusbserial", 0) == 0);
            if (!is_usb) continue;

            SerialPortInfo info;
            info.device_path = entry.path().string();
            if (name.find("SLAB_USBtoUART") != std::string::npos) {
                info.vid = "10C4";
                info.pid = "EA60";
                info.chip_family = identifyChip(info.vid, info.pid);
                info.is_known_lora_bridge = true;
            } else if (name.find("wchusbserial") != std::string::npos) {
                info.vid = "1A86";
                info.pid = "55D4";
                info.chip_family = identifyChip(info.vid, info.pid);
                info.is_known_lora_bridge = true;
            } else if (name.find("usbmodem") != std::string::npos) {
                info.chip_family = "USB CDC-ACM (nRF52/ESP32-S3)";
                info.is_known_lora_bridge = true;
            } else {
                info.chip_family = "USB-UART Serial";
                info.is_known_lora_bridge = true;
            }
            info.description = info.chip_family + " (" + name + ")";
            ports.push_back(std::move(info));
        }
    }
#endif

    // Prioritize known LoRa USB-UART bridges first
    std::sort(ports.begin(), ports.end(), [](const SerialPortInfo& a, const SerialPortInfo& b) {
        if (a.is_known_lora_bridge != b.is_known_lora_bridge) {
            return a.is_known_lora_bridge > b.is_known_lora_bridge;
        }
        return a.device_path < b.device_path;
    });

    return ports;
}

PosixSerialPort::~PosixSerialPort() {
    close();
}

bool PosixSerialPort::configureTermios(int fd, int baud_rate, bool hw_flow_control) {
    struct termios tty {};
    if (tcgetattr(fd, &tty) != 0) {
        last_error_ = std::string("tcgetattr failed: ") + std::strerror(errno);
        return false;
    }

    cfmakeraw(&tty);
    tty.c_cflag = (tty.c_cflag & ~CSIZE) | CS8;
    tty.c_cflag |= (CLOCAL | CREAD);
    tty.c_cflag &= ~(PARENB | PARODD | CSTOPB);

#ifdef CRTSCTS
    if (hw_flow_control) {
        tty.c_cflag |= CRTSCTS;
    } else {
        tty.c_cflag &= ~CRTSCTS;
    }
#else
    (void)hw_flow_control;
#endif

    tty.c_iflag &= ~(IXON | IXOFF | IXANY);
    tty.c_cc[VMIN] = 0;
    tty.c_cc[VTIME] = 0;

    const speed_t spd = posixBaudConstant(baud_rate);
    cfsetispeed(&tty, spd);
    cfsetospeed(&tty, spd);

    if (tcsetattr(fd, TCSANOW, &tty) != 0) {
        last_error_ = std::string("tcsetattr failed: ") + std::strerror(errno);
        return false;
    }

#if defined(__APPLE__)
    // Apply custom/high baud rates (e.g., 230400, 921600) cleanly via macOS IOSSIOSPEED when supported.
    if (baud_rate > 115200) {
        speed_t custom_speed = static_cast<speed_t>(baud_rate);
        (void)ioctl(fd, IOSSIOSPEED, &custom_speed);
    }
#endif

    return true;
}

bool PosixSerialPort::open(const std::string& device_path, int baud_rate, bool hw_flow_control) {
    close();
    device_path_ = device_path;
    baud_rate_ = baud_rate;
    hw_flow_control_ = hw_flow_control;

    if (device_path.empty()) {
        last_error_ = "Empty serial device path";
        return false;
    }

    const int fd = ::open(device_path.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (fd < 0) {
        last_error_ = std::string("open(") + device_path + ") failed: " + std::strerror(errno);
        return false;
    }

    if (!configureTermios(fd, baud_rate, hw_flow_control)) {
        ::close(fd);
        return false;
    }

    fd_ = fd;
    last_error_.clear();
    resetBackoff();
    return true;
}

void PosixSerialPort::close() {
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
}

ssize_t PosixSerialPort::writeAll(const uint8_t* data, std::size_t len, int timeout_ms) {
    if (fd_ < 0 || !data || len == 0) {
        return -1;
    }

    std::size_t total = 0;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);

    while (total < len) {
        const auto now = std::chrono::steady_clock::now();
        int remaining_ms = static_cast<int>(
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
        if (remaining_ms < 0) remaining_ms = 0;

        struct pollfd pfd {};
        pfd.fd = fd_;
        pfd.events = POLLOUT;

        const int prc = ::poll(&pfd, 1, remaining_ms);
        if (prc < 0) {
            if (errno == EINTR) continue;
            last_error_ = std::string("poll(POLLOUT) failed: ") + std::strerror(errno);
            return -1;
        }
        if (prc == 0) {
            last_error_ = "Serial write timeout";
            break;
        }
        if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) {
            last_error_ = "Serial device disconnected during write";
            close();
            return -1;
        }

        const ssize_t n = ::write(fd_, data + total, len - total);
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
                continue;
            }
            last_error_ = std::string("write failed: ") + std::strerror(errno);
            close();
            return -1;
        }
        total += static_cast<std::size_t>(n);
    }

    return static_cast<ssize_t>(total);
}

ssize_t PosixSerialPort::readAvailable(uint8_t* buffer, std::size_t max_len, int timeout_ms) {
    if (fd_ < 0 || !buffer || max_len == 0) {
        return -1;
    }

    struct pollfd pfd {};
    pfd.fd = fd_;
    pfd.events = POLLIN;

    const int prc = ::poll(&pfd, 1, timeout_ms);
    if (prc < 0) {
        if (errno == EINTR) return 0;
        last_error_ = std::string("poll(POLLIN) failed: ") + std::strerror(errno);
        return -1;
    }
    if (prc == 0) {
        return 0;
    }
    if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) {
        if (!(pfd.revents & POLLIN)) {
            last_error_ = "Serial device disconnected (HUP/ERR)";
            close();
            return -1;
        }
    }

    const ssize_t n = ::read(fd_, buffer, max_len);
    if (n < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
            return 0;
        }
        last_error_ = std::string("read failed: ") + std::strerror(errno);
        close();
        return -1;
    }
    return n;
}

bool PosixSerialPort::attemptReconnect() {
    if (isOpen() || device_path_.empty()) {
        return isOpen();
    }

    const auto now = std::chrono::steady_clock::now();
    if (reconnect_attempts_ > 0 && now < next_reconnect_time_) {
        return false;
    }

    if (open(device_path_, baud_rate_, hw_flow_control_)) {
        return true;
    }

    ++reconnect_attempts_;
    const int backoff_sec = std::min(30, 1 << std::min(reconnect_attempts_, 5));
    next_reconnect_time_ = now + std::chrono::seconds(backoff_sec);
    return false;
}

void PosixSerialPort::resetBackoff() {
    reconnect_attempts_ = 0;
    next_reconnect_time_ = std::chrono::steady_clock::time_point{};
}

}  // namespace ordnance::comms
