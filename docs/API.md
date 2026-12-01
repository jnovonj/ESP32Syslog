# ESP32Syslog API Documentation (v1.5.0)

## Getting Started
1. **Create** a global `ESP32Syslog syslog;` instance (required if you use the `SYSLOG_*` macros).
2. **Initialize** with `syslog.begin(...)` (works both before and after Wi-Fi connects).
3. **Call `syslog.processBuffer()`** in `loop()` to flush queued offline messages.

### Basic Usage Example
```cpp
#include <Arduino.h>
#include <WiFi.h>
#include <ESP32Syslog.h>

ESP32Syslog syslog; // Required for SYSLOG_* macros

void setup() {
  Serial.begin(115200);
  // ... connect Wi-Fi (and sync NTP for RFC 5424) ...

  syslog.begin(IPAddress(192, 168, 1, 100), 514, "ESP32", "MyApp");
  syslog.setSerial(&Serial);
}

void loop() {
  static uint32_t lastLog = 0;
  uint32_t now = millis();

  if (now - lastLog >= 5000) {
    lastLog = now;
    SYSLOG_I("SYS", "Heartbeat: %lu ms", static_cast<unsigned long>(now));
  }

  syslog.processBuffer(1); // Non-blocking flush (1 packet per TX interval)
}
```

---

## Build-Time Configuration (`platformio.ini`)

All configuration macros can be overridden via `build_flags`:

| Flag | Default | Description |
| :--- | :---: | :--- |
| `-D SYSLOG_ENABLE_RFC3164` | `1` | Enable RFC 3164 (`=1` / `=0`). If neither protocol flag is set, both default to `1`. |
| `-D SYSLOG_ENABLE_RFC5424` | `1` | Enable RFC 5424 (`=1` / `=0`). At least one protocol must be enabled. |
| `-D SYSLOG_BUFFER_SIZE=N` | `64` | Circular buffer capacity (number of queued offline messages). |
| `-D SYSLOG_MSG_MAX_LEN=N` | `480` | Max message payload length in bytes (480 is the RFC 5424 §6.1 minimum). |
| `-D SYSLOG_FACILITY=N` | `16` | Syslog facility code (`0–23`; `16` = `local0`). |
| `-D SYSLOG_SNAPSHOT_SD=0/1` | `1` | Store a per-message snapshot of RFC 5424 Structured Data in the buffer (`0` saves ~8 KB RAM at default buffer size). |
| `-D SYSLOG_TX_INTERVAL_MS=N` | `2` | Minimum interval (ms) between consecutive UDP packets (`0` disables pacing). |

> **RAM Note:** With default settings (`SYSLOG_BUFFER_SIZE=64`, `SYSLOG_MSG_MAX_LEN=480`, `SYSLOG_SNAPSHOT_SD=1`), one `ESP32Syslog` instance uses ~43 KB of static RAM (~35 KB with `SYSLOG_SNAPSHOT_SD=0`). Reduce `SYSLOG_BUFFER_SIZE` (e.g. `16` or `32`) on RAM-constrained builds.

---

## Configuration API

#### `begin`
Initializes or reconfigures the Syslog client without losing buffered messages. Can be called before Wi-Fi connects (UDP binds lazily on first transmission).
```cpp
void begin(IPAddress serverIp, uint16_t port, const char* hostname, const char* appName,
           SyslogProtocol protocol = _SYSLOG_DEFAULT_PROTOCOL);
```

#### `setAutoFlush`
Controls whether `log*()` / `send()` attempt to transmit 1 packet immediately (`true`, default) or only enqueue in RAM (`false`, recommended inside AsyncTCP/Wi-Fi callbacks).
```cpp
void setAutoFlush(bool enabled);
```

#### `setSerial`
Sets the output `Stream` for simultaneous local mirroring (pass `nullptr` to disable). Serial I/O runs outside the internal buffer mutex.
```cpp
void setSerial(Stream* serial);
```

#### `setProcId`
Sets the Process ID (`PROCID` in RFC 5424, optional `app[PID]` in RFC 3164). Pass `nullptr` or `""` to reset to NILVALUE (`"-"`).
```cpp
void setProcId(const char* procId);
```

#### `setStructuredData` (**RFC 5424**)
Sets the RFC 5424 `STRUCTURED-DATA` block (max 127 chars, must be framed with `[` and `]` and contain no control characters). Pass `nullptr`, `""`, or `"-"` to clear to `"-"`. Returns `true` if accepted or cleared, `false` if invalid (resets to `"-"`).
```cpp
bool setStructuredData(const char* data);
```

#### `setSequenceEnabled` / `resetSequence` / `getSequenceNumber` (**RFC 5424**)
Controls RFC 5424 §7.3.1 `[meta sequenceId="..."]` tracking (enabled by default, range `1..2147483647`).
```cpp
void setSequenceEnabled(bool enabled);
void resetSequence();
uint32_t getSequenceNumber() const;
```

---

## Protocol Comparison

| Feature | RFC 3164 (BSD) | RFC 5424 (Modern IETF) |
| :--- | :---: | :---: |
| **Timestamp Format** | `Mmm  d hh:mm:ss` (local time) | ISO 8601 UTC (`YYYY-MM-DDTHH:MM:SSZ` or `-` if unsynced) |
| **App Name & Process ID** | Supported (`app[pid]: tag: msg`) | Supported (`APP-NAME`, `PROCID`, `MSGID`) |
| **Structured Data** | Not supported | Supported (with per-message snapshot) |
| **Sequence ID (`[meta]`)** | Not supported | Supported (`1..2147483647`) |

---

## Logging Methods

### Direct & printf-style Methods
- `send(severity, message)` — Enqueue a raw pre-formatted string (`MSGID = "-"`).
- `log(severity, tag, fmt, ...)` — Formatted log with explicit `SyslogSeverity`.
- `vlog(severity, tag, fmt, va_list)` — `va_list` variant.
- `logX(tag, fmt, ...)` — Emergency (0)
- `logA(tag, fmt, ...)` — Alert (1)
- `logC(tag, fmt, ...)` — Critical (2)
- `logE(tag, fmt, ...)` — Error (3)
- `logW(tag, fmt, ...)` — Warning (4)
- `logN(tag, fmt, ...)` — Notice (5)
- `logI(tag, fmt, ...)` — Info (6)
- `logD(tag, fmt, ...)` — Debug (7)

### Global Convenience Macros
Target the global `ESP32Syslog syslog` instance:
- `SYSLOG_X(tag, fmt, ...)` (Emergency 0)
- `SYSLOG_A(tag, fmt, ...)` (Alert 1)
- `SYSLOG_C(tag, fmt, ...)` (Critical 2)
- `SYSLOG_E(tag, fmt, ...)` (Error 3)
- `SYSLOG_W(tag, fmt, ...)` (Warning 4)
- `SYSLOG_N(tag, fmt, ...)` (Notice 5)
- `SYSLOG_I(tag, fmt, ...)` (Info 6)
- `SYSLOG_D(tag, fmt, ...)` (Debug 7)

---

## Maintenance

#### `processBuffer`
**Crucial:** Call inside `loop()`. Flushes queued offline messages when Wi-Fi is connected.
```cpp
void processBuffer(uint8_t maxMessages = 0);
```
- `maxMessages = 0` (default): flushes all pending messages, pacing consecutive packets by `SYSLOG_TX_INTERVAL_MS`.
- `maxMessages = 1`: strictly non-blocking (never calls `delay()`); ideal for fast non-blocking `loop()` implementations.