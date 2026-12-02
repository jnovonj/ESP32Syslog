/**
 * @file ESP32Syslog.h
 * @brief Lightweight RFC 3164 & RFC 5424 Syslog client for ESP32 with offline circular buffering.
 * @version 1.5.1
 */

#ifndef ESP32_SYSLOG_H
#define ESP32_SYSLOG_H

#include <Arduino.h>
#include <WiFiUdp.h>
#include <stdarg.h>
#include <time.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

/** @brief Library semantic version string. */
#define ESP32SYSLOG_VERSION "1.5.1"

// Protocol configuration:
// To save flash/RAM, select the required protocol(s) in platformio.ini build_flags:
//   -D SYSLOG_ENABLE_RFC3164   (or -D SYSLOG_ENABLE_RFC3164=1 / =0)
//   -D SYSLOG_ENABLE_RFC5424   (or -D SYSLOG_ENABLE_RFC5424=1 / =0)
// If neither flag is specified, both protocols are enabled by default.
#if !defined(SYSLOG_ENABLE_RFC3164) && !defined(SYSLOG_ENABLE_RFC5424)
  #define SYSLOG_ENABLE_RFC3164 1
  #define SYSLOG_ENABLE_RFC5424 1
#else
  // Normalize omitted flags to 0 so numeric preprocessor checks (#if != 0) work reliably
  #ifndef SYSLOG_ENABLE_RFC3164
    #define SYSLOG_ENABLE_RFC3164 0
  #endif
  #ifndef SYSLOG_ENABLE_RFC5424
    #define SYSLOG_ENABLE_RFC5424 0
  #endif
#endif

// Guard against disabling both protocols simultaneously (e.g., both explicitly set to 0)
#if (SYSLOG_ENABLE_RFC3164 == 0) && (SYSLOG_ENABLE_RFC5424 == 0)
  #error "Syslog error: At least one protocol (SYSLOG_ENABLE_RFC3164 or SYSLOG_ENABLE_RFC5424) must be enabled."
#endif

/**
 * @defgroup SyslogConfig Build-Time Configuration
 * @brief Overridable limits via platformio.ini `build_flags` (e.g., `-D SYSLOG_BUFFER_SIZE=32`).
 * @{
 */
#ifndef SYSLOG_BUFFER_SIZE
  /** @brief Circular buffer capacity (maximum number of queued offline messages). */
  #define SYSLOG_BUFFER_SIZE 64
#endif

#ifndef SYSLOG_MSG_MAX_LEN
  /** @brief Maximum payload length in bytes (480 is the RFC 5424 section 6.1 minimum). */
  #define SYSLOG_MSG_MAX_LEN 480
#endif

#ifndef SYSLOG_FACILITY
  /** @brief Default Syslog facility code (16 = local0). Valid range: 0–23. */
  #define SYSLOG_FACILITY 16
#endif

#ifndef SYSLOG_SNAPSHOT_SD
  /** @brief Store a per-message snapshot of RFC 5424 STRUCTURED-DATA in the offline buffer (1 = enabled, 0 = use latest). */
  #define SYSLOG_SNAPSHOT_SD 1
#endif

#ifndef SYSLOG_TX_INTERVAL_MS
  /** @brief Minimum interval (ms) between consecutive UDP datagrams to avoid overflowing lwIP. Set 0 to disable pacing. */
  #define SYSLOG_TX_INTERVAL_MS 2
#endif

#ifndef SYSLOG_RETRY_BACKOFF_MS
  /** @brief Backoff delay (ms) after a transient UDP/lwIP failure (e.g., ENOMEM) before retrying. Set 0 to disable. */
  #define SYSLOG_RETRY_BACKOFF_MS 100
#endif
/** @} */

#if (SYSLOG_FACILITY < 0) || (SYSLOG_FACILITY > 23)
  #error "Syslog error: SYSLOG_FACILITY must be between 0 and 23."
#endif

/**
 * @brief Standard Syslog severity levels (RFC 3164 / RFC 5424).
 */
enum SyslogSeverity : uint8_t {
    SYSLOG_EMERG  = 0,  ///< System is unusable
    SYSLOG_ALERT  = 1,  ///< Action must be taken immediately
    SYSLOG_CRIT   = 2,  ///< Critical conditions
    SYSLOG_ERR    = 3,  ///< Error conditions
    SYSLOG_WARN   = 4,  ///< Warning conditions
    SYSLOG_NOTICE = 5,  ///< Normal but significant condition
    SYSLOG_INFO   = 6,  ///< Informational messages
    SYSLOG_DEBUG  = 7   ///< Debug-level messages
};

/**
 * @brief Supported Syslog wire protocol formats.
 */
enum SyslogProtocol : uint8_t {
#if (SYSLOG_ENABLE_RFC3164 != 0)
    SYSLOG_PROTO_RFC3164 = 0,  ///< Legacy BSD Syslog format (RFC 3164)
#endif
#if (SYSLOG_ENABLE_RFC5424 != 0)
    SYSLOG_PROTO_RFC5424 = 1,  ///< Structured IETF Syslog format (RFC 5424)
#endif
};

#if (SYSLOG_ENABLE_RFC3164 != 0)
  #define _SYSLOG_DEFAULT_PROTOCOL SYSLOG_PROTO_RFC3164
#else
  #define _SYSLOG_DEFAULT_PROTOCOL SYSLOG_PROTO_RFC5424
#endif

/**
 * @brief Thread-safe UDP Syslog client for ESP32 with offline circular buffering and Serial mirroring.
 *
 * Queues log entries in RAM when Wi-Fi is disconnected and automatically flushes
 * them over UDP once connectivity is restored.
 */
class ESP32Syslog {
public:
    /**
     * @brief Constructs an uninitialized ESP32Syslog instance.
     */
    ESP32Syslog();

    /**
     * @brief Initializes or reconfigures the Syslog client and binds a local UDP socket.
     *
     * Can be called before Wi-Fi connects (UDP socket binds lazily on first send) or
     * called again at runtime (e.g., after loading settings from NVS/LittleFS) to update
     * destination IP, port, or protocol without losing buffered messages.
     *
     * @param serverIp Destination Syslog server IPv4 address.
     * @param port     Destination UDP port (typically 514).
     * @param hostname Device hostname sent in the Syslog header (max 31 chars; defaults to "-").
     * @param appName  Application or firmware name (max 31 chars; defaults to "-").
     * @param protocol Wire format: `SYSLOG_PROTO_RFC3164` or `SYSLOG_PROTO_RFC5424`.
     */
    void begin(IPAddress serverIp, uint16_t port, const char* hostname, const char* appName,
               SyslogProtocol protocol = _SYSLOG_DEFAULT_PROTOCOL);

    /**
     * @brief Enqueues a raw pre-formatted message (MSGID = "-") and triggers flush if auto-flush is enabled.
     *
     * @param severity Syslog severity level (`SYSLOG_EMERG` to `SYSLOG_DEBUG`).
     * @param message  Null-terminated message string.
     */
    void send(SyslogSeverity severity, const char* message);

    /**
     * @brief Formats and sends a log message with an explicit severity level.
     *
     * @param severity Syslog severity level.
     * @param tag      Component or module identifier (mapped to MSGID in RFC 5424).
     * @param format   Printf-style format string.
     * @param ...      Variable arguments matching the format specifiers.
     */
    void log(SyslogSeverity severity, const char* tag, const char* format, ...) __attribute__((format(printf, 4, 5)));

    /**
     * @brief Formats and sends a log message using a `va_list` argument list.
     *
     * @param severity Syslog severity level.
     * @param tag      Component or module identifier (mapped to MSGID in RFC 5424).
     * @param format   Printf-style format string.
     * @param args     Initialized variable argument list.
     */
    void vlog(SyslogSeverity severity, const char* tag, const char* format, va_list args);

    /**
     * @brief Sends an Emergency (level 0) formatted log message.
     * @param tag    Component or module identifier.
     * @param format Printf-style format string.
     * @param ...    Variable arguments matching the format specifiers.
     */
    void logX(const char* tag, const char* format, ...) __attribute__((format(printf, 3, 4)));

    /**
     * @brief Sends an Alert (level 1) formatted log message.
     * @param tag    Component or module identifier.
     * @param format Printf-style format string.
     * @param ...    Variable arguments matching the format specifiers.
     */
    void logA(const char* tag, const char* format, ...) __attribute__((format(printf, 3, 4)));

    /**
     * @brief Sends a Critical (level 2) formatted log message.
     * @param tag    Component or module identifier.
     * @param format Printf-style format string.
     * @param ...    Variable arguments matching the format specifiers.
     */
    void logC(const char* tag, const char* format, ...) __attribute__((format(printf, 3, 4)));

    /**
     * @brief Sends an Error (level 3) formatted log message.
     * @param tag    Component or module identifier.
     * @param format Printf-style format string.
     * @param ...    Variable arguments matching the format specifiers.
     */
    void logE(const char* tag, const char* format, ...) __attribute__((format(printf, 3, 4)));

    /**
     * @brief Sends a Warning (level 4) formatted log message.
     * @param tag    Component or module identifier.
     * @param format Printf-style format string.
     * @param ...    Variable arguments matching the format specifiers.
     */
    void logW(const char* tag, const char* format, ...) __attribute__((format(printf, 3, 4)));

    /**
     * @brief Sends a Notice (level 5) formatted log message.
     * @param tag    Component or module identifier.
     * @param format Printf-style format string.
     * @param ...    Variable arguments matching the format specifiers.
     */
    void logN(const char* tag, const char* format, ...) __attribute__((format(printf, 3, 4)));

    /**
     * @brief Sends an Informational (level 6) formatted log message.
     * @param tag    Component or module identifier.
     * @param format Printf-style format string.
     * @param ...    Variable arguments matching the format specifiers.
     */
    void logI(const char* tag, const char* format, ...) __attribute__((format(printf, 3, 4)));

    /**
     * @brief Sends a Debug (level 7) formatted log message.
     * @param tag    Component or module identifier.
     * @param format Printf-style format string.
     * @param ...    Variable arguments matching the format specifiers.
     */
    void logD(const char* tag, const char* format, ...) __attribute__((format(printf, 3, 4)));

    /**
     * @brief Flushes pending messages from the circular buffer when Wi-Fi is connected.
     *
     * @param maxMessages Maximum number of messages to transmit in this call (`0` = flush all).
     */
    void processBuffer(uint8_t maxMessages = 0);

    /**
     * @brief Controls whether `log*()` / `send()` flush immediately over UDP or only enqueue in RAM.
     *
     * Set to `false` when logging from AsyncTCP/Wi-Fi callbacks or tight tasks so UDP
     * transmission happens exclusively inside `processBuffer()` in `loop()`.
     *
     * @param enabled `true` for immediate transmission (default), `false` for deferred transmission.
     */
    void setAutoFlush(bool enabled);

    /**
     * @brief Enables or disables simultaneous log mirroring to a Stream (e.g., `&Serial`).
     * @param serial Pointer to an initialized `Stream` object, or `nullptr` to disable.
     */
    void setSerial(Stream* serial);

    /**
     * @brief Sets the RFC 5424 PROCID header field (and optional `[PID]` in RFC 3164).
     * @param procId Process ID string (max 31 chars). Pass `nullptr` or `""` to reset to NILVALUE (`"-"`).
     */
    void setProcId(const char* procId);

    /**
     * @brief Sets the RFC 5424 STRUCTURED-DATA field.
     * @param data Structured data string (e.g., `"[hw@32473 chip=\"ESP32-S3\"]"`, max 127 chars).
     *             Pass `nullptr`, `""`, or `"-"` to reset to NILVALUE (`"-"`).
     * @return `true` if accepted or cleared, `false` if invalid (resets to `"-"`).
     */
    bool setStructuredData(const char* data);

    /**
     * @brief Enables or disables RFC 5424 `[meta sequenceId="..."]` tracking (enabled by default).
     * @param enabled `true` to include `sequenceId` in RFC 5424 STRUCTURED-DATA, `false` to omit.
     */
    void setSequenceEnabled(bool enabled);

    /**
     * @brief Resets the internal sequence counter back to 1.
     */
    void resetSequence();

    /**
     * @brief Returns the sequence number that will be assigned to the next enqueued message.
     * @return Current sequence counter value (1 to 2147483647).
     */
    uint32_t getSequenceNumber() const;

private:
    static constexpr size_t SYSLOG_MAX_HEADER_LEN = 360;

    enum class TransmitResult : uint8_t {
        OK,             ///< Packet transmitted successfully
        RETRY_NETWORK,  ///< Transient lwIP/UDP failure; keep in buffer and retry later
        DROP_INVALID    ///< Permanent format/protocol failure; drop to avoid stalling queue
    };

    /**
     * @brief Internal entry stored in the offline circular buffer.
     */
    struct SyslogItem {
        time_t timestamp;
        uint32_t seqNum;
        uint8_t severity;
        char tag[32];
#if (SYSLOG_ENABLE_RFC5424 != 0) && (SYSLOG_SNAPSHOT_SD != 0)
        char structuredData[128];
#endif
        char message[SYSLOG_MSG_MAX_LEN];
    };

    WiFiUDP _udp;
    bool _udpReady = false;
    IPAddress _serverIp;
    uint16_t _port = 514;
    char _hostname[32] = {'-', '\0'};
    char _appName[32] = {'-', '\0'};
    char _procId[32] = {'-', '\0'};
    char _structuredData[128] = {'-', '\0'};
    SyslogProtocol _protocol = _SYSLOG_DEFAULT_PROTOCOL;
    volatile bool _isInitialized = false;
    volatile bool _autoFlush = true;
    Stream* _serial_port = nullptr;

    // FreeRTOS static mutexes (buffer/config lock + dedicated TX/socket lock)
    StaticSemaphore_t _mutexBuf;
    SemaphoreHandle_t _mutex = nullptr;
    StaticSemaphore_t _txMutexBuf;
    SemaphoreHandle_t _txMutex = nullptr;

    // Sequence number tracking (RFC 5424 section 7.3.1)
    uint32_t _seqNum = 1;
    volatile bool _seqNumEnabled = true;

    // Circular Buffer Management
    SyslogItem _buffer[SYSLOG_BUFFER_SIZE];
    size_t _head = 0;
    size_t _tail = 0;
    size_t _count = 0;

    // Shared TX staging item, packet assembly buffer, pacing & backoff state (protected by _txMutex)
    SyslogItem _txItem;
    char _packetBuf[SYSLOG_MSG_MAX_LEN + SYSLOG_MAX_HEADER_LEN];
#if (SYSLOG_TX_INTERVAL_MS > 0)
    uint32_t _lastTxMs = 0;
    bool _hasTx = false;
#endif
#if (SYSLOG_RETRY_BACKOFF_MS > 0)
    uint32_t _retryAfterMs = 0;
    bool _inBackoff = false;
#endif
    uint8_t _consecutiveFailures = 0;

    static void copySanitizedField(char* dest, const char* src, size_t destSize);
    __attribute__((noinline)) void formatAndEnqueue(SyslogSeverity severity, const char* tag, const char* format, va_list args);
    void pushToBufferLocked(uint8_t sev, const char* tag, const char* msg);
    TransmitResult transmitUDP(const SyslogItem& item);

    // Protocol-specific datagram formatters (return byte length or -1 on error/truncation)
#if (SYSLOG_ENABLE_RFC3164 != 0)
    int formatRFC3164(const SyslogItem& item, int pri, char* outBuf, size_t outSize);
#endif
#if (SYSLOG_ENABLE_RFC5424 != 0)
    int formatRFC5424(const SyslogItem& item, int pri, char* outBuf, size_t outSize);
#endif
};

/**
 * @defgroup SyslogMacros Global Convenience Macros
 * @brief Shorthand macros targeting a global `ESP32Syslog syslog` instance defined in user code.
 * @{
 */
extern ESP32Syslog syslog;

#define SYSLOG_X(tag, fmt, ...) syslog.logX(tag, fmt, ##__VA_ARGS__)  ///< Log Emergency (0)
#define SYSLOG_A(tag, fmt, ...) syslog.logA(tag, fmt, ##__VA_ARGS__)  ///< Log Alert (1)
#define SYSLOG_C(tag, fmt, ...) syslog.logC(tag, fmt, ##__VA_ARGS__)  ///< Log Critical (2)
#define SYSLOG_E(tag, fmt, ...) syslog.logE(tag, fmt, ##__VA_ARGS__)  ///< Log Error (3)
#define SYSLOG_W(tag, fmt, ...) syslog.logW(tag, fmt, ##__VA_ARGS__)  ///< Log Warning (4)
#define SYSLOG_N(tag, fmt, ...) syslog.logN(tag, fmt, ##__VA_ARGS__)  ///< Log Notice (5)
#define SYSLOG_I(tag, fmt, ...) syslog.logI(tag, fmt, ##__VA_ARGS__)  ///< Log Info (6)
#define SYSLOG_D(tag, fmt, ...) syslog.logD(tag, fmt, ##__VA_ARGS__)  ///< Log Debug (7)
/** @} */

#endif