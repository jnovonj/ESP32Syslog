# ESP32Syslog

**A thread-safe, zero-heap Syslog library for ESP32 (S3, C3, and classic) with full RFC 3164 & RFC 5424 support and offline circular buffering.**

[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](https://opensource.org/licenses/MIT)
[![Version](https://img.shields.io/badge/version-1.5.1-blue.svg)](https://github.com/jnovonj/ESP32Syslog)
[![Framework: Arduino](https://img.shields.io/badge/Framework-Arduino-blue.svg)](https://www.arduino.cc/)

`ESP32Syslog` is a lightweight yet robust logging library that enables ESP32 IoT devices to send standards-compliant logs to any Syslog server over UDP, without losing events during Wi-Fi outages or blocking time-critical tasks.

## 🚀 What's New in v1.5.1
- **Non-Blocking UDP Retry Backoff (`SYSLOG_RETRY_BACKOFF_MS`):** When `lwIP` / Wi-Fi temporarily rejects a UDP packet (for example `errno 12 / ENOMEM` during initial ARP resolution or heavy Wi-Fi traffic), `processBuffer()` now waits 100 ms (configurable) before retrying instead of flooding the network stack on every `loop()` iteration.
- **DHCP IP Readiness Guard:** Verifies that `WiFi.localIP()` is assigned (`!= 0.0.0.0`) before binding or transmitting UDP packets, preventing premature send errors right after `WL_CONNECTED`.
- **Automatic UDP Socket Recovery:** Automatically closes and lazily re-binds the underlying UDP socket after 5 consecutive transmission failures, recovering cleanly from stale sockets after network disruptions.

## ✨ Key Features
* **Dual Protocol Support:** Choose between **RFC 3164** (BSD) and **RFC 5424** (IETF), or compile only one to save Flash/RAM.
* **FreeRTOS Thread-Safety:** Static dual-mutex locking with ISR guards and lock-free `Serial` mirroring so dual-core tasks can log concurrently without deadlocks or UART stalls.
* **Smart Offline Circular Buffer:** Captures event timestamps (`time_t`) and optional RFC 5424 Structured Data snapshots at log creation time and flushes automatically when Wi-Fi reconnects.
* **Zero-Heap & Low-Stack:** Assembles UDP datagrams in a fixed internal buffer (no `malloc()` per log) with minimal task stack footprint.
* **RFC 5424 Sequence Tracking (§7.3.1):** Built-in `[meta sequenceId="..."]` support with wrap-around at `2147483647`.
* **Non-Blocking Pacing & Backoff:** `millis()`-based inter-packet pacing (`SYSLOG_TX_INTERVAL_MS`), batch limiting (`processBuffer(maxMessages)`), and automatic retry backoff (`SYSLOG_RETRY_BACKOFF_MS`).
* **Works With or Without Wi-Fi:** Can be initialized before Wi-Fi connects (or used purely offline for `Serial`/SD mirroring via any `Stream*`).

## 📦 Installation

### PlatformIO (Recommended)
Add the following to your `platformio.ini`:
```ini
lib_deps =
    jnovonj/ESP32Syslog
```

## 💡 Quick Start
1. Call `syslog.begin(...)` (works before or after Wi-Fi connects, or even without Wi-Fi).
2. Optionally call `syslog.setSerial(&Serial)` to mirror logs to `Serial` or any `Stream`.
3. Call `syslog.processBuffer(1)` inside `loop()` for strictly non-blocking flushing (or `syslog.processBuffer()` to drain batches).

See [docs/API.md](docs/API.md) and the [examples/](examples/) directory for full documentation.