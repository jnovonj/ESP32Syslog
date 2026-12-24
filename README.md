# ESP32Syslog

**A thread-safe, zero-heap Syslog library for ESP32 (S3, C3, and classic) with full RFC 3164 & RFC 5424 support and offline circular buffering.**

[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](https://opensource.org/licenses/MIT)
[![Version](https://img.shields.io/badge/version-1.6.0-blue.svg)](https://github.com/jnovonj/ESP32Syslog)
[![Framework: Arduino](https://img.shields.io/badge/Framework-Arduino-blue.svg)](https://www.arduino.cc/)

`ESP32Syslog` is a lightweight yet robust logging library that enables ESP32 IoT devices to send standards-compliant logs to any Syslog server over UDP, without losing events during Wi-Fi outages or blocking time-critical tasks.

## 🚀 What's New in v1.6.0
- **Runtime Severity Filtering (`setLogLevel()` / `getLogLevel()`):** Dynamically filter logs by Syslog severity (`SYSLOG_EMERG`..`SYSLOG_DEBUG`) before `vsnprintf()`, buffering, Serial mirroring, or UDP transmission.
- **Buffer & Drop Diagnostics (`getBufferedCount()`, `getDroppedCount()`, `resetDroppedCount()`):** Monitor offline queue depth and messages lost to circular buffer overflow or permanent formatting errors.
- **Clean Shutdown (`end(bool clearBuffer = false)`):** Stop the client and close the UDP socket cleanly (optionally preserving buffered entries for later resume) plus a proper destructor and non-copyable semantics.
- **Truly Zero-Heap & Thread-Safe `Stream` Mirroring:** Replaced `Stream::printf()` with direct `write()`/`print()` calls protected by a dedicated `_serialMutex`, eliminating hidden Arduino `Print::printf` heap allocations and preventing interleaved writes or `File` corruption. `send()` now also mirrors to the configured `Stream`.
- **Stricter RFC Compliance & Hardening:** Full RFC 5424 §6.3 `SD-ELEMENT` validation in `setStructuredData()`, locale-independent English month names in RFC 3164, `size_t` `processBuffer()` counters, `std::atomic<bool>` state flags, compile-time bounds validation, and automatic UDP skip for `0.0.0.0` / port `0`.

## ✨ Key Features
* **Dual Protocol Support:** Choose between **RFC 3164** (BSD) and **RFC 5424** (IETF), or compile only one to save Flash/RAM.
* **FreeRTOS Thread-Safety:** Static mutexes (buffer/config, UDP TX, and dedicated `Stream` mirror) with `std::atomic` flags and ISR guards so dual-core tasks can log concurrently without deadlocks, UART stalls, or interleaved output.
* **Smart Offline Circular Buffer:** Captures event timestamps (`time_t`) and optional RFC 5424 Structured Data snapshots at log creation time, with runtime queue/drop diagnostics (`getBufferedCount()`, `getDroppedCount()`), and flushes automatically when Wi-Fi reconnects.
* **Zero-Heap & Low-Stack:** Assembles UDP datagrams in a fixed internal buffer and writes directly to `Stream` (no `malloc()` per log) with minimal task stack footprint.
* **Runtime Severity Filtering:** Dynamic `setLogLevel()` threshold discards filtered logs before `vsnprintf()`, buffering, Serial mirroring, or UDP transmission.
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