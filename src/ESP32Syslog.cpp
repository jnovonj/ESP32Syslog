#include "ESP32Syslog.h"
#include <WiFi.h>

ESP32Syslog::ESP32Syslog() {
    _mutex = xSemaphoreCreateMutexStatic(&_mutexBuf);
    _txMutex = xSemaphoreCreateMutexStatic(&_txMutexBuf);
    _serialMutex = xSemaphoreCreateMutexStatic(&_serialMutexBuf);
}

ESP32Syslog::~ESP32Syslog() {
    end(true);
    setSerial(nullptr);

    if (_serialMutex) {
        vSemaphoreDelete(_serialMutex);
        _serialMutex = nullptr;
    }
    if (_txMutex) {
        vSemaphoreDelete(_txMutex);
        _txMutex = nullptr;
    }
    if (_mutex) {
        vSemaphoreDelete(_mutex);
        _mutex = nullptr;
    }
}

void ESP32Syslog::copySanitizedField(char* dest, const char* src, size_t destSize) {
    if (dest == nullptr || destSize == 0) return;

    if (src == nullptr || src[0] == '\0') {
        if (destSize >= 2) {
            dest[0] = '-';
            dest[1] = '\0';
        } else {
            dest[0] = '\0';
        }
        return;
    }

    size_t i = 0;
    for (; i < destSize - 1 && src[i] != '\0'; ++i) {
        unsigned char c = static_cast<unsigned char>(src[i]);
        // RFC 5424 PRINTUSASCII requires visible ASCII (33..126) without spaces
        dest[i] = (c > 32 && c < 127) ? static_cast<char>(c) : '_';
    }
    dest[i] = '\0';
}

void ESP32Syslog::begin(IPAddress serverIp, uint16_t port, const char* hostname, const char* appName, SyslogProtocol protocol) {
    if (xPortInIsrContext()) return;

    if (_txMutex) xSemaphoreTake(_txMutex, portMAX_DELAY);
    if (_mutex) xSemaphoreTake(_mutex, portMAX_DELAY);

    if (_udpReady) {
        _udp.stop();
        _udpReady = false;
    }
#if (SYSLOG_RETRY_BACKOFF_MS > 0)
    _inBackoff = false;
#endif
    _consecutiveFailures = 0;

    _serverIp = serverIp;
    _port = port;

    bool validProto = false;
#if (SYSLOG_ENABLE_RFC3164 != 0)
    if (protocol == SYSLOG_PROTO_RFC3164) validProto = true;
#endif
#if (SYSLOG_ENABLE_RFC5424 != 0)
    if (protocol == SYSLOG_PROTO_RFC5424) validProto = true;
#endif
    _protocol = validProto ? protocol : _SYSLOG_DEFAULT_PROTOCOL;

    copySanitizedField(_hostname, hostname, sizeof(_hostname));
    copySanitizedField(_appName, appName, sizeof(_appName));

    const bool udpActive = (static_cast<uint32_t>(_serverIp) != 0 && _port != 0);
    _udpEnabled.store(udpActive);

    // Bind immediately only if a valid destination is set and Wi-Fi/netif is up with an IP;
    // otherwise transmitUDP() binds lazily once ready.
    if (udpActive && WiFi.status() == WL_CONNECTED && static_cast<uint32_t>(WiFi.localIP()) != 0) {
        _udpReady = (_udp.begin(0) != 0);
    }
    _isInitialized = true;

    if (_mutex) xSemaphoreGive(_mutex);
    if (_txMutex) xSemaphoreGive(_txMutex);
}

void ESP32Syslog::end(bool clearBuffer) {
    if (xPortInIsrContext()) return;

    // Acquire locks in canonical order (_txMutex -> _mutex) to prevent deadlocks
    if (_txMutex) xSemaphoreTake(_txMutex, portMAX_DELAY);
    if (_mutex) xSemaphoreTake(_mutex, portMAX_DELAY);

    _isInitialized = false;
    _udpEnabled.store(false);

    if (_udpReady) {
        _udp.stop();
        _udpReady = false;
    }
#if (SYSLOG_RETRY_BACKOFF_MS > 0)
    _inBackoff = false;
#endif
    _consecutiveFailures = 0;

    if (clearBuffer) {
        _head = 0;
        _tail = 0;
        _count = 0;
    }

    if (_mutex) xSemaphoreGive(_mutex);
    if (_txMutex) xSemaphoreGive(_txMutex);
}

void ESP32Syslog::setAutoFlush(bool enabled) {
    _autoFlush = enabled;
}

void ESP32Syslog::setLogLevel(SyslogSeverity maxSeverity) {
    uint8_t level = static_cast<uint8_t>(maxSeverity);
    if (level > SYSLOG_DEBUG) {
        level = SYSLOG_DEBUG;
    }
    _maxLogLevel.store(level);
}

SyslogSeverity ESP32Syslog::getLogLevel() const {
    return static_cast<SyslogSeverity>(_maxLogLevel.load());
}

void ESP32Syslog::setSerial(Stream* serial) {
    if (xPortInIsrContext()) return;
    if (_serialMutex) xSemaphoreTake(_serialMutex, portMAX_DELAY);
    if (_mutex) xSemaphoreTake(_mutex, portMAX_DELAY);
    _serial_port = serial;
    if (_mutex) xSemaphoreGive(_mutex);
    if (_serialMutex) xSemaphoreGive(_serialMutex);
}

void ESP32Syslog::setProcId(const char* procId) {
    if (xPortInIsrContext()) return;
    if (_mutex) xSemaphoreTake(_mutex, portMAX_DELAY);
    copySanitizedField(_procId, procId, sizeof(_procId));
    if (_mutex) xSemaphoreGive(_mutex);
}

namespace {
constexpr bool isSdNameChar(unsigned char c) {
    return (c >= 33 && c <= 126 && c != '=' && c != ']' && c != '"');
}

// Validates RFC 5424 section 6.3 STRUCTURED-DATA: 1*SD-ELEMENT without spaces between elements.
bool isValidStructuredData(const char* data, size_t len, size_t maxBufSize) {
    if (len < 3 || len >= maxBufSize) return false;

    size_t i = 0;
    while (i < len) {
        if (data[i] != '[') return false;
        ++i;

        // SD-ID = 1*32 SD-NAME
        size_t idLen = 0;
        while (i < len && isSdNameChar(static_cast<unsigned char>(data[i]))) {
            ++i;
            ++idLen;
        }
        if (idLen == 0 || idLen > 32) return false;

        // *(SP SD-PARAM)
        while (i < len && data[i] == ' ') {
            ++i;

            // PARAM-NAME = 1*32 SD-NAME
            size_t nameLen = 0;
            while (i < len && isSdNameChar(static_cast<unsigned char>(data[i]))) {
                ++i;
                ++nameLen;
            }
            if (nameLen == 0 || nameLen > 32) return false;

            // '=' '"'
            if (i + 1 >= len || data[i] != '=' || data[i + 1] != '"') return false;
            i += 2;

            // PARAM-VALUE until closing '"' (reject unescaped ']' and control chars)
            while (i < len && data[i] != '"') {
                unsigned char c = static_cast<unsigned char>(data[i]);
                if (c < 32 || c == 127 || c == ']') return false;
                if (c == '\\') {
                    if (i + 1 >= len) return false;
                    unsigned char next = static_cast<unsigned char>(data[i + 1]);
                    if (next != '"' && next != '\\' && next != ']') return false;
                    i += 2;
                } else {
                    ++i;
                }
            }

            if (i >= len || data[i] != '"') return false;
            ++i;
        }

        if (i >= len || data[i] != ']') return false;
        ++i;
    }

    return true;
}
} // namespace

bool ESP32Syslog::setStructuredData(const char* data) {
    if (xPortInIsrContext()) return false;

    bool clearToNil = (data == nullptr || data[0] == '\0' || (data[0] == '-' && data[1] == '\0'));
    size_t len = clearToNil ? 0 : strlen(data);
    bool valid = clearToNil || isValidStructuredData(data, len, sizeof(_structuredData));

    if (_mutex) xSemaphoreTake(_mutex, portMAX_DELAY);
    if (clearToNil || !valid) {
        strcpy(_structuredData, "-");
    } else {
        memcpy(_structuredData, data, len + 1);
    }
    if (_mutex) xSemaphoreGive(_mutex);

    return valid;
}

void ESP32Syslog::setSequenceEnabled(bool enabled) {
    _seqNumEnabled = enabled;
}

void ESP32Syslog::resetSequence() {
    if (xPortInIsrContext()) return;
    if (_mutex) xSemaphoreTake(_mutex, portMAX_DELAY);
    _seqNum = 1;
    if (_mutex) xSemaphoreGive(_mutex);
}

uint32_t ESP32Syslog::getSequenceNumber() const {
    if (xPortInIsrContext()) return _seqNum;
    if (_mutex) xSemaphoreTake(_mutex, portMAX_DELAY);
    uint32_t seq = _seqNum;
    if (_mutex) xSemaphoreGive(_mutex);
    return seq;
}

size_t ESP32Syslog::getBufferedCount() const {
    if (xPortInIsrContext()) return _count;
    if (_mutex) xSemaphoreTake(_mutex, portMAX_DELAY);
    size_t count = _count;
    if (_mutex) xSemaphoreGive(_mutex);
    return count;
}

uint32_t ESP32Syslog::getDroppedCount() const {
    if (xPortInIsrContext()) return _droppedCount;
    if (_mutex) xSemaphoreTake(_mutex, portMAX_DELAY);
    uint32_t dropped = _droppedCount;
    if (_mutex) xSemaphoreGive(_mutex);
    return dropped;
}

void ESP32Syslog::resetDroppedCount() {
    if (xPortInIsrContext()) return;
    if (_mutex) xSemaphoreTake(_mutex, portMAX_DELAY);
    _droppedCount = 0;
    if (_mutex) xSemaphoreGive(_mutex);
}

void ESP32Syslog::enqueueAndMirror(SyslogSeverity severity, const char* safeTag, const char* message) {
#if (SYSLOG_ENABLE_RFC5424 != 0)
    char sdSnap[128];
    bool includeSd = false;
#endif

    // Single lock: enqueue atomically (when UDP output is enabled) and check if Serial mirroring is enabled
    if (_mutex) xSemaphoreTake(_mutex, portMAX_DELAY);

    if (_udpEnabled.load()) {
        pushToBufferLocked(static_cast<uint8_t>(severity), safeTag, message);
    }
    bool shouldMirror = (_serial_port != nullptr);
#if (SYSLOG_ENABLE_RFC5424 != 0)
    if (shouldMirror && _protocol == SYSLOG_PROTO_RFC5424 && strcmp(_structuredData, "-") != 0) {
        memcpy(sdSnap, _structuredData, sizeof(sdSnap));
        includeSd = true;
    }
#endif

    if (_mutex) xSemaphoreGive(_mutex);

    // Zero-heap, thread-safe echo to Stream outside _mutex (protected by dedicated _serialMutex)
    if (shouldMirror) {
        if (_serialMutex) xSemaphoreTake(_serialMutex, portMAX_DELAY);
        if (_serial_port != nullptr) {
            _serial_port->write('[');
            _serial_port->print(safeTag);
            _serial_port->print("] ");
#if (SYSLOG_ENABLE_RFC5424 != 0)
            if (includeSd) {
                _serial_port->print(sdSnap);
                _serial_port->write(' ');
            }
#endif
            _serial_port->print(message);
            _serial_port->write('\n');
        }
        if (_serialMutex) xSemaphoreGive(_serialMutex);
    }
}

void ESP32Syslog::formatAndEnqueue(SyslogSeverity severity, const char* tag, const char* format, va_list args) {
    char safeTag[32];
    copySanitizedField(safeTag, tag, sizeof(safeTag));

    char user_msg[SYSLOG_MSG_MAX_LEN];
    int written = vsnprintf(user_msg, sizeof(user_msg), format, args);
    if (written < 0) {
        user_msg[0] = '\0';
    }

    enqueueAndMirror(severity, safeTag, user_msg);
}

void ESP32Syslog::vlog(SyslogSeverity severity, const char* tag, const char* format, va_list args) {
    // Reject early before formatting (vsnprintf) when uninitialized, filtered out, or in ISR
    if (!_isInitialized || format == nullptr ||
        static_cast<uint8_t>(severity) > _maxLogLevel.load() || xPortInIsrContext()) {
        return;
    }

    formatAndEnqueue(severity, tag, format, args);

    // Non-blocking auto-flush: transmit at most 1 packet so callers never stall on backlog
    if (_autoFlush && _udpEnabled.load()) {
        processBuffer(1);
    }
}

void ESP32Syslog::send(SyslogSeverity severity, const char* message) {
    if (!_isInitialized || message == nullptr ||
        static_cast<uint8_t>(severity) > _maxLogLevel.load() || xPortInIsrContext()) {
        return;
    }

    enqueueAndMirror(severity, "-", message);

    if (_autoFlush && _udpEnabled.load()) {
        processBuffer(1);
    }
}

ESP32Syslog::TransmitResult ESP32Syslog::transmitUDP(const SyslogItem& item) {
    if (!_udpReady) {
        _udpReady = (_udp.begin(0) != 0);
        if (!_udpReady) {
            return TransmitResult::RETRY_NETWORK;
        }
    }

    int pri = (SYSLOG_FACILITY << 3) | (item.severity & 0x07);
    int packetLen = -1;

#if (SYSLOG_ENABLE_RFC5424 != 0)
    if (_protocol == SYSLOG_PROTO_RFC5424) {
        packetLen = formatRFC5424(item, pri, _packetBuf, sizeof(_packetBuf));
    }
#endif

#if (SYSLOG_ENABLE_RFC3164 != 0)
    if (_protocol == SYSLOG_PROTO_RFC3164) {
        packetLen = formatRFC3164(item, pri, _packetBuf, sizeof(_packetBuf));
    }
#endif

    // Permanent formatting/protocol error: discard item instead of stalling the queue
    if (packetLen <= 0 || static_cast<size_t>(packetLen) >= sizeof(_packetBuf)) {
        return TransmitResult::DROP_INVALID;
    }

    if (!_udp.beginPacket(_serverIp, _port)) {
        return TransmitResult::RETRY_NETWORK;
    }

    size_t written = _udp.write(reinterpret_cast<const uint8_t*>(_packetBuf), static_cast<size_t>(packetLen));
    if (written != static_cast<size_t>(packetLen)) {
        return TransmitResult::RETRY_NETWORK;
    }

    return _udp.endPacket() ? TransmitResult::OK : TransmitResult::RETRY_NETWORK;
}

#if (SYSLOG_ENABLE_RFC5424 != 0)
int ESP32Syslog::formatRFC5424(const SyslogItem& item, int pri, char* outBuf, size_t outSize) {
    struct tm timeinfo;
    char time_buf[30] = "-";
    // Use RFC 5424 NILVALUE ("-") if clock was not synced via NTP when the event was logged
    if (gmtime_r(&item.timestamp, &timeinfo) != nullptr && timeinfo.tm_year >= 120) {
        strftime(time_buf, sizeof(time_buf), "%Y-%m-%dT%H:%M:%SZ", &timeinfo);
    }

    int len;
    if (_mutex) xSemaphoreTake(_mutex, portMAX_DELAY);

#if (SYSLOG_SNAPSHOT_SD != 0)
    const char* sd = item.structuredData;
#else
    const char* sd = _structuredData;
#endif

    if (_seqNumEnabled) {
        if (strcmp(sd, "-") != 0) {
            len = snprintf(outBuf, outSize,
                           "<%d>1 %s %s %s %s %s [meta sequenceId=\"%lu\"]%s %s",
                           pri, time_buf, _hostname, _appName,
                           _procId, item.tag,
                           static_cast<unsigned long>(item.seqNum), sd,
                           item.message);
        } else {
            len = snprintf(outBuf, outSize,
                           "<%d>1 %s %s %s %s %s [meta sequenceId=\"%lu\"] %s",
                           pri, time_buf, _hostname, _appName,
                           _procId, item.tag,
                           static_cast<unsigned long>(item.seqNum),
                           item.message);
        }
    } else {
        len = snprintf(outBuf, outSize,
                       "<%d>1 %s %s %s %s %s %s %s",
                       pri, time_buf, _hostname, _appName,
                       _procId, item.tag, sd, item.message);
    }

    if (_mutex) xSemaphoreGive(_mutex);

    if (len < 0 || static_cast<size_t>(len) >= outSize) {
        return -1;
    }
    return len;
}
#endif

#if (SYSLOG_ENABLE_RFC3164 != 0)
int ESP32Syslog::formatRFC3164(const SyslogItem& item, int pri, char* outBuf, size_t outSize) {
    static constexpr const char* kMonths[12] = {
        "Jan", "Feb", "Mar", "Apr", "May", "Jun",
        "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
    };

    struct tm timeinfo;
    char time_buf[17] = "Jan  1 00:00:00";
    if (localtime_r(&item.timestamp, &timeinfo) != nullptr &&
        timeinfo.tm_mon >= 0 && timeinfo.tm_mon < 12) {
        snprintf(time_buf, sizeof(time_buf), "%s %2d %02d:%02d:%02d",
                 kMonths[timeinfo.tm_mon], timeinfo.tm_mday,
                 timeinfo.tm_hour, timeinfo.tm_min, timeinfo.tm_sec);
    }

    int len;
    if (_mutex) xSemaphoreTake(_mutex, portMAX_DELAY);

    const bool hasApp  = (strcmp(_appName, "-") != 0);
    const bool hasProc = (strcmp(_procId, "-") != 0);
    const bool hasTag  = (strcmp(item.tag, "-") != 0);

    if (hasApp && hasProc) {
        if (hasTag) {
            len = snprintf(outBuf, outSize, "<%d>%s %s %s[%s]: %s: %s",
                           pri, time_buf, _hostname, _appName, _procId, item.tag, item.message);
        } else {
            len = snprintf(outBuf, outSize, "<%d>%s %s %s[%s]: %s",
                           pri, time_buf, _hostname, _appName, _procId, item.message);
        }
    } else if (hasApp) {
        if (hasTag) {
            len = snprintf(outBuf, outSize, "<%d>%s %s %s: %s: %s",
                           pri, time_buf, _hostname, _appName, item.tag, item.message);
        } else {
            len = snprintf(outBuf, outSize, "<%d>%s %s %s: %s",
                           pri, time_buf, _hostname, _appName, item.message);
        }
    } else if (hasTag) {
        len = snprintf(outBuf, outSize, "<%d>%s %s %s: %s",
                       pri, time_buf, _hostname, item.tag, item.message);
    } else {
        len = snprintf(outBuf, outSize, "<%d>%s %s %s",
                       pri, time_buf, _hostname, item.message);
    }

    if (_mutex) xSemaphoreGive(_mutex);

    if (len < 0 || static_cast<size_t>(len) >= outSize) {
        return -1;
    }
    return len;
}
#endif

// Caller must hold _mutex
void ESP32Syslog::pushToBufferLocked(uint8_t sev, const char* tag, const char* msg) {
    if (msg == nullptr) return;

    SyslogItem& slot = _buffer[_head];
    slot.timestamp = time(nullptr);
    slot.seqNum = _seqNum;
    slot.severity = sev;

    // Wrap at 2^31 - 1 (2147483647) per RFC 5424 section 7.3.1
    _seqNum = (_seqNum >= 2147483647UL) ? 1UL : (_seqNum + 1UL);

    copySanitizedField(slot.tag, tag, sizeof(slot.tag));
#if (SYSLOG_ENABLE_RFC5424 != 0) && (SYSLOG_SNAPSHOT_SD != 0)
    memcpy(slot.structuredData, _structuredData, sizeof(slot.structuredData));
#endif

    // Copy payload and flatten CR/LF to keep UDP datagrams single-line
    size_t i = 0;
    for (; i < SYSLOG_MSG_MAX_LEN - 1 && msg[i] != '\0'; ++i) {
        char c = msg[i];
        slot.message[i] = (c == '\r' || c == '\n') ? ' ' : c;
    }
    slot.message[i] = '\0';

    _head = (_head + 1) % SYSLOG_BUFFER_SIZE;

    if (_count < SYSLOG_BUFFER_SIZE) {
        _count++;
    } else {
        _tail = (_tail + 1) % SYSLOG_BUFFER_SIZE; // Overwrite oldest entry
        _droppedCount++;
        _overwriteGen++;
    }
}

void ESP32Syslog::processBuffer(size_t maxMessages) {
    if (xPortInIsrContext() || !_isInitialized || !_udpEnabled.load() ||
        WiFi.status() != WL_CONNECTED || static_cast<uint32_t>(WiFi.localIP()) == 0) {
        return;
    }

    // Non-blocking TX lock: if another task is already flushing, let it finish
    if (_txMutex && xSemaphoreTake(_txMutex, 0) != pdTRUE) {
        return;
    }

    // Re-check _isInitialized and _udpEnabled after acquiring _txMutex (in case begin()/end() ran concurrently)
    if (!_isInitialized || !_udpEnabled.load()) {
        if (_txMutex) xSemaphoreGive(_txMutex);
        return;
    }

#if (SYSLOG_RETRY_BACKOFF_MS > 0)
    if (_inBackoff) {
        if (static_cast<int32_t>(millis() - _retryAfterMs) < 0) {
            if (_txMutex) xSemaphoreGive(_txMutex);
            return;
        }
        _inBackoff = false;
    }
#endif

    size_t processedCount = 0;
    while (WiFi.status() == WL_CONNECTED) {
        if (maxMessages > 0 && processedCount >= maxMessages) {
            break;
        }

#if (SYSLOG_TX_INTERVAL_MS > 0)
        if (_hasTx) {
            uint32_t elapsed = millis() - _lastTxMs;
            if (elapsed < SYSLOG_TX_INTERVAL_MS) {
                if (processedCount == 0) {
                    // Non-blocking: too soon since last UDP packet; retry on next loop()
                    break;
                }
                // Multi-message batch flush: pace only the remaining milliseconds
                yield();
                delay(SYSLOG_TX_INTERVAL_MS - elapsed);
            }
        }
#endif

        // Copy oldest item into _txItem (protected by _txMutex) so network I/O never blocks producers
        bool hasItem = false;
        uint32_t snapGen = 0;

        if (_mutex) xSemaphoreTake(_mutex, portMAX_DELAY);
        if (_count > 0) {
            if (maxMessages == 0) {
                maxMessages = _count;
            }
            _txItem = _buffer[_tail];
            snapGen = _overwriteGen;
            hasItem = true;
        }
        if (_mutex) xSemaphoreGive(_mutex);

        if (!hasItem) {
            break;
        }

        TransmitResult res = transmitUDP(_txItem);
        if (res == TransmitResult::OK || res == TransmitResult::DROP_INVALID) {
            size_t remaining = 0;
            if (_mutex) xSemaphoreTake(_mutex, portMAX_DELAY);
            // Pop only if this slot was not overwritten while buffer was full
            if (_count > 0 && _overwriteGen == snapGen) {
                _tail = (_tail + 1) % SYSLOG_BUFFER_SIZE;
                _count--;
                if (res == TransmitResult::DROP_INVALID) {
                    _droppedCount++;
                }
            }
            remaining = _count;
            if (_mutex) xSemaphoreGive(_mutex);

            if (res == TransmitResult::OK) {
                _consecutiveFailures = 0;
#if (SYSLOG_TX_INTERVAL_MS > 0)
                _lastTxMs = millis();
                _hasTx = true;
#endif
            }
            processedCount++;

            if (remaining == 0) {
                break;
            }
        } else {
            // Transient lwIP/UDP error (e.g., ENOMEM): back off so lwIP/Wi-Fi can recover
            _consecutiveFailures++;
            if (_consecutiveFailures >= 5 && _udpReady) {
                _udp.stop();
                _udpReady = false;
                _consecutiveFailures = 0;
            }
#if (SYSLOG_RETRY_BACKOFF_MS > 0)
            _retryAfterMs = millis() + SYSLOG_RETRY_BACKOFF_MS;
            _inBackoff = true;
#endif
            break;
        }
    }

    if (_txMutex) xSemaphoreGive(_txMutex);
}

// --- PUBLIC LOG METHODS ---

void ESP32Syslog::log(SyslogSeverity severity, const char* tag, const char* format, ...) {
    va_list args;
    va_start(args, format);
    vlog(severity, tag, format, args);
    va_end(args);
}

void ESP32Syslog::logX(const char* tag, const char* format, ...) {
    va_list args;
    va_start(args, format);
    vlog(SYSLOG_EMERG, tag, format, args);
    va_end(args);
}

void ESP32Syslog::logA(const char* tag, const char* format, ...) {
    va_list args;
    va_start(args, format);
    vlog(SYSLOG_ALERT, tag, format, args);
    va_end(args);
}

void ESP32Syslog::logC(const char* tag, const char* format, ...) {
    va_list args;
    va_start(args, format);
    vlog(SYSLOG_CRIT, tag, format, args);
    va_end(args);
}

void ESP32Syslog::logE(const char* tag, const char* format, ...) {
    va_list args;
    va_start(args, format);
    vlog(SYSLOG_ERR, tag, format, args);
    va_end(args);
}

void ESP32Syslog::logW(const char* tag, const char* format, ...) {
    va_list args;
    va_start(args, format);
    vlog(SYSLOG_WARN, tag, format, args);
    va_end(args);
}

void ESP32Syslog::logN(const char* tag, const char* format, ...) {
    va_list args;
    va_start(args, format);
    vlog(SYSLOG_NOTICE, tag, format, args);
    va_end(args);
}

void ESP32Syslog::logI(const char* tag, const char* format, ...) {
    va_list args;
    va_start(args, format);
    vlog(SYSLOG_INFO, tag, format, args);
    va_end(args);
}

void ESP32Syslog::logD(const char* tag, const char* format, ...) {
    va_list args;
    va_start(args, format);
    vlog(SYSLOG_DEBUG, tag, format, args);
    va_end(args);
}