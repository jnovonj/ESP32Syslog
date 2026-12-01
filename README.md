# ESP32Syslog

**A thread-safe, zero-heap Syslog library for ESP32 (S3, C3, and classic) with full RFC 3164 & RFC 5424 support and offline circular buffering.**

[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](https://opensource.org/licenses/MIT)
[![Version](https://img.shields.io/badge/version-1.5.0-blue.svg)](https://github.com/jnovonj/ESP32Syslog)
[![Framework: Arduino](https://img.shields.io/badge/Framework-Arduino-blue.svg)](https://www.arduino.cc/)

`ESP32Syslog` is a lightweight yet robust logging library that enables ESP32 IoT devices to send standards-compliant logs to any Syslog server over UDP, without losing events during Wi-Fi outages.

## 🚀 Key Changes in v1.5.0
- **FreeRTOS Thread-Safety:** Static dual-mutex design with ISR guards and lock-free Serial mirroring.
- **Accurate Offline Buffering:** Event timestamps (`time_t`) and optional RFC 5424 Structured Data snapshots are captured at log creation time.
- **Zero-Heap & Low-Stack:** Eliminated dynamic allocations in UDP packet assembly and reduced peak task stack usage by ~1 KB.
- **RFC 5424 Sequence Tracking:** Built-in `[meta sequenceId="..."]` support (RFC 5424 §7.3.1).
- **Non-Blocking Pacing & Batching:** `millis()`-based rate pacing, `setAutoFlush()`, and `processBuffer(maxMessages)`.
- **Flexible Initialization:** Supports calling `begin()` before Wi-Fi connects (lazy UDP bind) and reconfiguring at runtime.

## ✨ Key Features
* **Dual Protocol Support:** Choose between **RFC 3164** (BSD) and **RFC 5424** (IETF), or compile only one to save Flash/RAM.
* **Smart Offline Circular Buffer:** Preserves event timestamps while disconnected and flushes automatically on reconnect.
* **Structured Data & Sequence IDs (RFC 5424):** Native metadata blocks with framing validation.
* **Configurable Footprint:** Override buffer size, max message length, facility, SD snapshotting, and TX pacing via `build_flags`.
* **Injectable Serial Stream:** Mirror logs to any `Stream` object (`Serial`, `Serial1`, SD file, etc.).

## 📦 Installation

### PlatformIO (Recommended)
Add the following to your `platformio.ini`:
```ini
lib_deps =
    jnovonj/ESP32Syslog
```

## 💡 Quick Start
1. Call `syslog.begin(...)` (can be called before or after Wi-Fi connects).
2. Optionally call `syslog.setSerial(&Serial)` for local mirroring.
3. Call `syslog.processBuffer()` (or `syslog.processBuffer(1)` for strictly non-blocking loops) inside `loop()`.

See [docs/API.md](docs/API.md) and the [examples/](examples/) directory for full documentation.