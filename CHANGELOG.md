# Changelog

All notable changes to this project will be documented in this file.

## [1.6.0] - 2026-12-24

### Added
- **Runtime Severity Filter (`setLogLevel()` / `getLogLevel()`):** Dynamically filters messages (`SYSLOG_EMERG = 0` .. `SYSLOG_DEBUG = 7`, default `SYSLOG_DEBUG`) before `vsnprintf()`, buffering, Stream mirroring, or UDP transmission.
- **Queue & Drop Telemetry (`getBufferedCount()`, `getDroppedCount()`, `resetDroppedCount()`):** Exposes current offline buffer depth and cumulative count of messages dropped due to buffer overflow or permanent formatting errors.
- **Clean Shutdown (`end(bool clearBuffer = false)`):** Releases the UDP socket and pauses logging until `begin()` is called again, with an option to preserve or discard buffered messages.
- **Destructor & Non-Copyable Guards:** Added `~ESP32Syslog()` to release the UDP socket and FreeRTOS mutexes cleanly, and deleted copy constructor / copy assignment to prevent accidental shallow copies.
- **Compile-Time Buffer/Size Guards:** Added `#error` checks for `SYSLOG_BUFFER_SIZE < 1` and `SYSLOG_MSG_MAX_LEN < 16`, plus a `#warning` when `SYSLOG_MSG_MAX_LEN > 1100` (ESP32 `WiFiUDP` 1460-byte TX buffer limit).

### Changed
- **Zero-Heap & Thread-Safe `Stream` Mirroring:** Replaced `Stream::printf()` (which could `malloc()` in Arduino-ESP32 `Print::printf` for lines > 63 bytes) with direct `write()`/`print()` calls protected by a dedicated static `_serialMutex`. Calling `setSerial(nullptr)` now waits for any in-flight write to finish before returning.
- **Strict RFC 5424 §6.3 `STRUCTURED-DATA` Validation:** Upgraded `setStructuredData()` to validate full `SD-ELEMENT` grammar (`SD-ID`, `PARAM-NAME`, quoted `PARAM-VALUE`, `\"`/`\\`/`\]` escapes, no spaces between elements) before acquiring `_mutex`.
- **Locale-Independent RFC 3164 Timestamps:** Replaced `strftime("%b", ...)` with a fixed English month table so RFC 3164 timestamps remain compliant even if the application calls `setlocale()`.
- **Multicore Memory Visibility:** Switched internal state flags (`_isInitialized`, `_autoFlush`, `_seqNumEnabled`) from `volatile bool` to `std::atomic<bool>`.
- **Widened `processBuffer()` Counter:** Changed `processBuffer(size_t maxMessages = 0)` and internal `sentCount` from `uint8_t` to `size_t`.

### Fixed
- **Pre-`begin()` Configuration Preserved:** Removed redundant reset of `_procId` and `_structuredData` inside `begin()` so values configured before `begin()` are no longer overwritten.
- **Consistent `Stream` Mirroring in `send()`:** Unified `send()` and `formatAndEnqueue()` through `enqueueAndMirror()` so `send()` also mirrors to the configured `Stream`.
- **Offline-Only Destination Guard:** Skipped UDP socket binding and transmission when `_serverIp == 0.0.0.0` or `_port == 0`, even when Wi-Fi is connected.
- **Batch Flush Overflow (> 255 Messages):** Fixed premature exit in `processBuffer(0)` caused by `uint8_t sentCount` wrapping to `0` at 256 messages.
- **`vsnprintf()` Error Safety:** Handled negative return values from `vsnprintf()` in `formatAndEnqueue()` by forcing a valid empty string.
- **Repository Hygiene:** Removed obsolete tracked archive `ESP32Syslog-1.5.0.tar.gz` and updated `.gitignore`.

## [1.5.1] - 2026-12-02

### Added
- **Non-Blocking UDP Retry Backoff (`SYSLOG_RETRY_BACKOFF_MS`):** Added a configurable backoff interval (default `100` ms, set `0` to disable) after transient UDP/`lwIP` errors such as `endPacket(): could not send data: 12` (`ENOMEM`). Instead of hammering `lwIP` on every `loop()` iteration during initial ARP resolution or Wi-Fi congestion, `processBuffer()` pauses retries non-blockingly so the Wi-Fi task can drain its TX buffers cleanly.
- **Automatic UDP Socket Recovery:** Tracks consecutive transient transmission failures and automatically stops and lazily re-binds the UDP socket after 5 consecutive failures, ensuring recovery if the socket becomes stale after Wi-Fi reconnects.

### Fixed
- **Premature UDP Bind / Send Before DHCP IP:** Added a `WiFi.localIP() != 0` check in both `begin()` and `processBuffer()` so the library does not attempt to bind or transmit UDP packets in the brief window where `WiFi.status() == WL_CONNECTED` but no IP address has been assigned yet.

## [1.5.0] - 2026-12-01

### Added
- **FreeRTOS Thread-Safety:** Added static dual-mutex locking (`_mutex` for buffer/config and `_txMutex` for UDP socket/TX) plus `xPortInIsrContext()` guards to prevent crashes when logging from multiple FreeRTOS tasks.
- **Accurate Offline Event Timestamps:** Captured `time_t` in `SyslogItem` at enqueue time so offline-buffered messages preserve the real event timestamp instead of the reconnection time.
- **Per-Message Structured Data Snapshots:** Added configurable `SYSLOG_SNAPSHOT_SD` (enabled by default for RFC 5424) so offline logs retain their exact structured data block.
- **RFC 5424 Sequence Tracking (§7.3.1):** Added `[meta sequenceId="..."]` support with wrap-around at `2147483647`, plus `setSequenceEnabled()`, `resetSequence()`, and `getSequenceNumber()`.
- **Non-Blocking Auto-Flush & Pacing:** Added `setAutoFlush()`, `processBuffer(uint8_t maxMessages = 0)`, and configurable `SYSLOG_TX_INTERVAL_MS` using `millis()` instead of unconditional `delay(2)`.
- **Build-Time Configuration Overrides:** Wrapped `SYSLOG_BUFFER_SIZE`, `SYSLOG_MSG_MAX_LEN`, `SYSLOG_FACILITY`, `SYSLOG_SNAPSHOT_SD`, and `SYSLOG_TX_INTERVAL_MS` in `#ifndef` guards with compile-time validation.
- **Runtime Reconfiguration & Lazy UDP Bind:** `begin()` can now be called before Wi-Fi connects (socket binds lazily on first send) or called again at runtime without losing queued logs.
- **Compile-Time Format Checking:** Added `__attribute__((format(printf, ...)))` to all formatted logging methods.

### Changed
- **Zero-Heap UDP Assembly:** Replaced `_udp.printf()` with direct formatting into a preallocated `_packetBuf` and `_udp.write()` to prevent heap fragmentation.
- **Reduced Stack Footprint:** Moved TX staging item (`_txItem`) out of task stack, eliminated intermediate snapshot buffers in formatters, and isolated `formatAndEnqueue()` with `__attribute__((noinline))` (~1 KB peak stack reduction).
- **Non-Blocking Serial Mirroring:** Released `_mutex` before calling `_serial_port->printf()` to avoid stalling other tasks on UART/USB-CDC backpressure.
- **Validated `setStructuredData()`:** Now returns `bool`, validates bracket framing and length, and rejects control characters (`CR`/`LF`).
- **RFC 3164 & RFC 5424 Compliance:** Switched to thread-safe `gmtime_r()`/`localtime_r()`, fixed RFC 3164 day padding (`%b %e`), included `appName`/`procId` in RFC 3164 headers, sent RFC 5424 NILVALUE (`"-"`) when NTP is not yet synced, sanitized header fields to `PRINTUSASCII`, and flattened `CR`/`LF` in payloads.

### Fixed
- **Queue Stall on Format Error:** Introduced `TransmitResult` to discard unformattable items (`DROP_INVALID`) instead of retrying them indefinitely and blocking the queue.
- **Preprocessor Guard:** Normalized `SYSLOG_ENABLE_RFC3164`/`SYSLOG_ENABLE_RFC5424` to `0`/`1` so disabling both protocols triggers the intended `#error`.

## [1.2.2] - 2026-11-27

### Fixed
- **Critical Crash (LoadProhibited):** Fixed an out-of-bounds memory access in `transmitUDP` caused by a parameter mismatch in the `printf` formatting string for RFC 3164 protocol.
- **Protocol Dispatch:** Refactored `transmitUDP` to use a `switch` statement based on the protocol version. This ensures that the correct number of arguments is passed to `printf` for each protocol (RFC 3164 vs RFC 5424), preventing potential memory corruption.
- **Safety:** Added a `default` case in the protocol dispatcher to prevent system crashes if an undefined protocol value is provided.
- **Memory Safety:** Initialized internal class buffers in the constructor to avoid accessing uninitialized pointers (wild pointers) if logs are sent before full initialization.

### Improved
- **Maintainability:** Improved internal documentation and structure of the `transmitUDP` method for better scalability when adding new protocols.
- **Documentation:** Added comprehensive API reference in `docs/API.md` for better developer experience.