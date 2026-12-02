#include "ESP32Syslog.h"
#include <WiFi.h>

ESP32Syslog::ESP32Syslog() {
    _mutex = xSemaphoreCreateMutexStatic(&_mutexBuf);
    _txMutex = xSemaphoreCreateMutexStatic(&_txMutexBuf);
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
    _protocol = protocol;

    copySanitizedField(_hostname, hostname, sizeof(_hostname));
    copySanitizedField(_appName, appName, sizeof(_appName));

    if (!_isInitialized) {
        strcpy(_procId, "-");
        strcpy(_structuredData, "-");
    }

    // Bind immediately only if Wi-Fi/netif is up with a valid IP; otherwise transmitUDP() binds lazily
    if (WiFi.status() == WL_CONNECTED && static_cast<uint32_t>(WiFi.localIP()) != 0) {
        _udpReady = (_udp.begin(0) != 0);
    }
    _isInitialized = true;

    if (_mutex) xSemaphoreGive(_mutex);
    if (_txMutex) xSemaphoreGive(_txMutex);
}

void ESP32Syslog::setAutoFlush(bool enabled) {
    _autoFlush = enabled;
}

void ESP32Syslog::setSerial(Stream* serial) {
    if (xPortInIsrContext()) return;
    if (_mutex) xSemaphoreTake(_mutex, portMAX_DELAY);
    _serial_port = serial;
    if (_mutex) xSemaphoreGive(_mutex);
}

void ESP32Syslog::setProcId(const char* procId) {
    if (xPortInIsrContext()) return;
    if (_mutex) xSemaphoreTake(_mutex, portMAX_DELAY);
    copySanitizedField(_procId, procId, sizeof(_procId));
    if (_mutex) xSemaphoreGive(_mutex);
}

bool ESP32Syslog::setStructuredData(const char* data) {
    if (xPortInIsrContext()) return false;
    if (_mutex) xSemaphoreTake(_mutex, portMAX_DELAY);

    bool ok = true;
    if (data == nullptr || data[0] == '\0' || (data[0] == '-' && data[1] == '\0')) {
        strcpy(_structuredData, "-");
    } else {
        size_t len = strlen(data);
        // Validate RFC 5424 SD-ELEMENT framing, length, and absence of control chars (CR/LF)
        bool valid = (len >= 3 && len < sizeof(_structuredData) && data[0] == '[' && data[len - 1] == ']');
        for (size_t i = 0; valid && i < len; ++i) {
            unsigned char c = static_cast<unsigned char>(data[i]);
            if (c < 32 || c == 127) {
                valid = false;
            }
        }

        if (valid) {
            memcpy(_structuredData, data, len + 1);
        } else {
            strcpy(_structuredData, "-");
            ok = false;
        }
    }

    if (_mutex) xSemaphoreGive(_mutex);
    return ok;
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

void ESP32Syslog::formatAndEnqueue(SyslogSeverity severity, const char* tag, const char* format, va_list args) {
    char safeTag[32];
    copySanitizedField(safeTag, tag, sizeof(safeTag));

    char user_msg[SYSLOG_MSG_MAX_LEN];
    vsnprintf(user_msg, sizeof(user_msg), format, args);

    Stream* serialSnap = nullptr;
#if (SYSLOG_ENABLE_RFC5424 != 0)
    char sdSnap[128];
    bool includeSd = false;
#endif

    // Single lock: enqueue atomically and snapshot Serial config without holding _mutex during I/O
    if (_mutex) xSemaphoreTake(_mutex, portMAX_DELAY);

    pushToBufferLocked(static_cast<uint8_t>(severity), safeTag, user_msg);
    serialSnap = _serial_port;
#if (SYSLOG_ENABLE_RFC5424 != 0)
    if (serialSnap != nullptr && _protocol == SYSLOG_PROTO_RFC5424 && strcmp(_structuredData, "-") != 0) {
        memcpy(sdSnap, _structuredData, sizeof(sdSnap));
        includeSd = true;
    }
#endif

    if (_mutex) xSemaphoreGive(_mutex);

    // Simultaneous echo to Serial completely outside _mutex
    if (serialSnap != nullptr) {
#if (SYSLOG_ENABLE_RFC5424 != 0)
        if (includeSd) {
            serialSnap->printf("[%s] %s %s\n", safeTag, sdSnap, user_msg);
        } else
#endif
        {
            serialSnap->printf("[%s] %s\n", safeTag, user_msg);
        }
    }
}

void ESP32Syslog::vlog(SyslogSeverity severity, const char* tag, const char* format, va_list args) {
    if (!_isInitialized || format == nullptr || xPortInIsrContext()) return;

    formatAndEnqueue(severity, tag, format, args);

    // Non-blocking auto-flush: transmit at most 1 packet so callers never stall on backlog
    if (_autoFlush) {
        processBuffer(1);
    }
}

void ESP32Syslog::send(SyslogSeverity severity, const char* message) {
    if (!_isInitialized || message == nullptr || xPortInIsrContext()) return;

    if (_mutex) xSemaphoreTake(_mutex, portMAX_DELAY);
    pushToBufferLocked(static_cast<uint8_t>(severity), "-", message);
    if (_mutex) xSemaphoreGive(_mutex);

    if (_autoFlush) {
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
    struct tm timeinfo;
    char time_buf[17] = "Jan  1 00:00:00";
    if (localtime_r(&item.timestamp, &timeinfo) != nullptr) {
        strftime(time_buf, sizeof(time_buf), "%b %e %H:%M:%S", &timeinfo);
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
    }
}

void ESP32Syslog::processBuffer(uint8_t maxMessages) {
    if (!_isInitialized || WiFi.status() != WL_CONNECTED ||
        static_cast<uint32_t>(WiFi.localIP()) == 0 || xPortInIsrContext()) {
        return;
    }

    // Non-blocking TX lock: if another task is already flushing, let it finish
    if (_txMutex && xSemaphoreTake(_txMutex, 0) != pdTRUE) {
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

    uint8_t sentCount = 0;
    while (WiFi.status() == WL_CONNECTED) {
        if (maxMessages > 0 && sentCount >= maxMessages) {
            break;
        }

#if (SYSLOG_TX_INTERVAL_MS > 0)
        if (_hasTx) {
            uint32_t elapsed = millis() - _lastTxMs;
            if (elapsed < SYSLOG_TX_INTERVAL_MS) {
                if (sentCount == 0) {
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

        if (_mutex) xSemaphoreTake(_mutex, portMAX_DELAY);
        if (_count > 0) {
            _txItem = _buffer[_tail];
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
            if (_count > 0 && _buffer[_tail].seqNum == _txItem.seqNum) {
                _tail = (_tail + 1) % SYSLOG_BUFFER_SIZE;
                _count--;
            }
            remaining = _count;
            if (_mutex) xSemaphoreGive(_mutex);

            if (res == TransmitResult::OK) {
                _consecutiveFailures = 0;
#if (SYSLOG_TX_INTERVAL_MS > 0)
                _lastTxMs = millis();
                _hasTx = true;
#endif
                sentCount++;
            }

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