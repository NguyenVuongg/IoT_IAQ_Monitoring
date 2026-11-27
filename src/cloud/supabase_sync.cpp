#include "cloud/supabase_sync.h"

#include <LittleFS.h>
#include <Preferences.h>
#include <WiFiClientSecure.h>
#include <WiFiManager.h>
#include <algorithm>
#include <atomic>
#include <esp_heap_caps.h>
#include <esp_netif_sntp.h>
#include <esp_timer.h>
#include <mbedtls/base64.h>
#include <mbedtls/ssl.h>

#if __has_include("config/secrets.h")
#include "config/secrets.h"
#endif
#ifndef IAQ_SUPABASE_URL
#define IAQ_SUPABASE_URL ""
#endif
#ifndef IAQ_SUPABASE_ANON_KEY
#define IAQ_SUPABASE_ANON_KEY ""
#endif
#ifndef IAQ_SUPABASE_DEVICE_CODE
#define IAQ_SUPABASE_DEVICE_CODE ""
#endif
#ifndef IAQ_SUPABASE_ROOT_CA
#define IAQ_SUPABASE_ROOT_CA ""
#endif

// Keep TLS error codes without linking mbedTLS's string table into the OTA image.
extern "C" void __wrap_mbedtls_strerror(int error, char* buffer, size_t length) {
  if (buffer && length) snprintf(buffer, length, "TLS error %d", error);
}

// The ESP32 only makes outbound TLS connections. Its local WebServer uses HTTP.
extern "C" int __wrap_mbedtls_ssl_handshake_server_step(mbedtls_ssl_context*) {
  return MBEDTLS_ERR_SSL_FEATURE_UNAVAILABLE;
}

namespace SupabaseSync {
namespace {

struct Settings {
  char url[193];
  char publicKey[385];
  char device[65];
  char ingestKey[65];
};

constexpr char configNamespace[] = "iaq-cloud-cfg";
constexpr char stateNamespace[] = "iaq-cloud";
constexpr char rootCa[] = IAQ_SUPABASE_ROOT_CA;
Settings settings{};
WiFiManagerParameter urlParam("cloudurl", "Supabase URL", "", sizeof(settings.url) - 1);
WiFiManagerParameter keyParam("cloudanon", "Khóa công khai Supabase (trống để giữ)", "",
                              sizeof(settings.publicKey) - 1, "autocomplete='off'");
WiFiManagerParameter deviceParam("clouddevice", "Mã thiết bị Supabase", "", sizeof(settings.device) - 1);
WiFiManagerParameter ingestParam("cloudingest", "Khóa gửi dữ liệu (trống để giữ)", "",
                                 sizeof(settings.ingestKey) - 1, "type='password' autocomplete='new-password'");

constexpr uint32_t earliestEpoch = 1704067200;  // 2024-01-01 UTC
constexpr unsigned batchSize = 20;
constexpr unsigned segmentSize = 128;
constexpr unsigned segmentCount = 8;
constexpr unsigned minFreeHeap = 60 * 1024;
constexpr unsigned minContiguousHeap = 32 * 1024;
constexpr uint32_t legacySegmentMagic = 0x51414931;
constexpr uint32_t segmentMagic = 0x51414932;

struct LegacyMeasurement {
  SampleTime time;
  Reading reading;
};

struct SegmentHeader {
  uint64_t destination;
  uint32_t id;
  uint32_t magic;
};

struct Segment {
  uint32_t id;
  unsigned count, sent;
  bool sealed;
  bool legacy;
};

Segment segments[segmentCount]{};
uint32_t nextSegmentId = 0;
uint64_t destination = 0;
uint64_t bootId = 0;
uint64_t chipId = 0;
bool configured = false;
QueueHandle_t inbox = nullptr;
std::atomic<bool> clockSynced{false}, otaActive{false}, portalActive{false}, storageFailed{false};
std::atomic<uint32_t> pendingOnDisk{0}, dropped{0}, lastSuccess{0};
std::atomic<const char*> lastError{nullptr};
SemaphoreHandle_t tlsMutex = nullptr;

uint32_t uptimeSeconds() {
  return static_cast<uint32_t>(esp_timer_get_time() / 1000000);
}

bool tokenChar(char c) {
  return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
         c == '-' || c == '_';
}

bool token(const char* value, size_t minLength) {
  const size_t length = strlen(value);
  return length >= minLength && std::all_of(value, value + length, tokenChar);
}

bool validUrl(const char* value) {
  if (strncmp(value, "https://", 8) != 0 || !value[8]) return false;
  const char* host = value + 8;
  const char* end = host;
  while (*end && *end != ':') {
    if ((!tokenChar(*end) && *end != '.') || *end == '_') return false;
    ++end;
  }
  if (end == host) return false;
  if (!*end) return true;
  const char* port = end + 1;
  return *port && strlen(port) <= 5 && std::all_of(port, port + strlen(port), [](char c) {
    return c >= '0' && c <= '9';
  }) && atoi(port) > 0 && atoi(port) <= 65535;
}

bool legacyAnonClaim(const char* input) {
  // Supabase's legacy claims form a flat object of strings and Unix timestamps.
  // Reject escapes and duplicate roles, so only a single literal anon role passes.
  const auto space = [&input] {
    input += strspn(input, " \r\n\t");
  };
  const auto string = [&input](const char*& first, size_t& length) {
    if (*input != '"') return false;
    first = ++input;
    while (*input && *input != '"' && *input != '\\' && uint8_t(*input) >= 32) ++input;
    if (*input != '"') return false;
    length = input++ - first;
    return true;
  };
  space();
  if (*input++ != '{') return false;
  bool anon = false;
  do {
    space();
    const char* name;
    size_t nameLength;
    if (!string(name, nameLength)) return false;
    const bool role = nameLength == 4 && memcmp(name, "role", 4) == 0;
    space();
    if (*input++ != ':') return false;
    space();
    if (*input == '"') {
      const char* value;
      size_t valueLength;
      if (!string(value, valueLength)) return false;
      if (role) {
        if (anon || valueLength != 4 || memcmp(value, "anon", 4) != 0) return false;
        anon = true;
      }
    } else {
      const size_t digits = strspn(input, "0123456789");
      if (role || !digits) return false;
      input += digits;
    }
    space();
    if (*input == '}') {
      ++input;
      space();
      return anon && !*input;
    }
  } while (*input++ == ',');
  return false;
}

bool validPublicKey(const char* value) {
  constexpr char prefix[] = "sb_publishable_";
  if (strncmp(value, prefix, sizeof(prefix) - 1) == 0) return token(value + sizeof(prefix) - 1, 1);

  // Legacy keys are JWTs. Only allow role=anon so an operator cannot expose a service key.
  const char* first = strchr(value, '.');
  const char* last = first ? strchr(first + 1, '.') : nullptr;
  if (!last || !token(last + 1, 1) || first == value || last == first + 1 ||
      !std::all_of(value, first, tokenChar) || !std::all_of(first + 1, last, tokenChar)) return false;
  char encoded[sizeof(settings.publicKey) + 4]{};
  size_t length = 0;
  for (const char* c = first + 1; c != last; ++c) {
    encoded[length++] = *c == '-' ? '+' : *c == '_' ? '/' : *c;
  }
  while (length % 4) encoded[length++] = '=';
  unsigned char decoded[sizeof(settings.publicKey)]{};
  size_t decodedSize = 0;
  if (mbedtls_base64_decode(decoded, sizeof(decoded) - 1, &decodedSize,
                           reinterpret_cast<const unsigned char*>(encoded), length) != 0) return false;
  return !memchr(decoded, '\0', decodedSize) && legacyAnonClaim(reinterpret_cast<const char*>(decoded));
}

bool readConfigured() {
  return validUrl(settings.url) && validPublicKey(settings.publicKey) && token(settings.device, 1);
}

void readSettings(Settings& output) {
  Preferences prefs;
  if (prefs.begin(configNamespace, true) &&
      prefs.getBytesLength("settings") == sizeof(output) &&
      prefs.getBytes("settings", &output, sizeof(output)) == sizeof(output)) {
    output.url[sizeof(output.url) - 1] = '\0';
    output.publicKey[sizeof(output.publicKey) - 1] = '\0';
    output.device[sizeof(output.device) - 1] = '\0';
    output.ingestKey[sizeof(output.ingestKey) - 1] = '\0';
    return;
  }
  output = {IAQ_SUPABASE_URL, IAQ_SUPABASE_ANON_KEY, IAQ_SUPABASE_DEVICE_CODE, ""};
}

uint64_t destinationId() {
  uint64_t hash = 14695981039346656037ULL;
  for (const char* text : {settings.url, settings.device}) {
    do {
      hash = (hash ^ static_cast<uint8_t>(*text)) * 1099511628211ULL;
    } while (*text++);
  }
  return hash;
}

void segmentPath(unsigned slot, char (&path)[16]) {
  snprintf(path, sizeof(path), "/iaq-q-%02u.bin", slot);
}

void collectSegments(uint64_t checkpoint) {
  nextSegmentId = static_cast<uint32_t>(checkpoint >> 32);
  for (unsigned slot = 0; slot < segmentCount; ++slot) {
    char path[16];
    segmentPath(slot, path);
    File file = LittleFS.open(path, FILE_READ);
    if (!file) continue;
    SegmentHeader header{};
    const size_t size = file.size();
    const bool valid = size >= sizeof(header) && file.read(reinterpret_cast<uint8_t*>(&header),
                       sizeof(header)) == sizeof(header) && header.id &&
                       (header.magic == segmentMagic || header.magic == legacySegmentMagic);
    file.close();
    if (!valid) {
      if (!LittleFS.remove(path)) segments[slot].sealed = true;
      continue;
    }
    nextSegmentId = max(nextSegmentId, header.id);
    const size_t bytes = size - sizeof(header);
    const bool legacy = header.magic == legacySegmentMagic;
    const size_t recordSize = legacy ? sizeof(LegacyMeasurement) : sizeof(Measurement);
    const unsigned count = min(static_cast<unsigned>(bytes / recordSize), segmentSize);
    const uint32_t checkpointId = static_cast<uint32_t>(checkpoint >> 32);
    const unsigned sent = header.id < checkpointId ? count :
      header.id == checkpointId ? min(static_cast<unsigned>(checkpoint), count) : 0;
    if (header.destination != destination || sent == count) {
      if (header.destination != destination) dropped.fetch_add(count - sent);
      if (!LittleFS.remove(path)) segments[slot].sealed = true;
      continue;
    }
    segments[slot] = {header.id, count, sent, legacy || bytes % recordSize != 0, legacy};
    pendingOnDisk.fetch_add(count - sent);
  }
}

bool appendMeasurement(const Measurement& sample) {
  int newest = -1;
  int available = -1;
  for (unsigned i = 0; i < segmentCount; ++i) {
    if (segments[i].id && (newest < 0 || segments[i].id > segments[newest].id)) newest = i;
    if (!segments[i].id && !segments[i].sealed) available = i;
  }
  const bool newSegment = newest < 0 || segments[newest].sealed ||
                          segments[newest].count >= segmentSize;
  const int slot = newSegment ? available : newest;
  if (slot < 0) {
    lastError.store("queue_full");
    return false;
  }

  Segment& segment = segments[slot];
  char path[16];
  segmentPath(slot, path);
  File file = LittleFS.open(path, newSegment ? FILE_WRITE : FILE_APPEND);
  bool written = static_cast<bool>(file);
  if (written && newSegment) {
    const SegmentHeader header{destination, ++nextSegmentId, segmentMagic};
    written = file.write(reinterpret_cast<const uint8_t*>(&header), sizeof(header)) == sizeof(header);
    if (written) segment.id = header.id;
  }
  if (written) {
    written = file.write(reinterpret_cast<const uint8_t*>(&sample), sizeof(sample)) == sizeof(sample);
  }
  file.close();
  if (written) {
    File committed = LittleFS.open(path, FILE_READ);
    written = committed && committed.size() ==
      sizeof(SegmentHeader) + (segment.count + 1) * sizeof(Measurement);
  }
  if (!written) {
    segment.sealed = true;
    lastError.store("queue_write_failed");
    return false;
  }
  ++segment.count;
  pendingOnDisk.fetch_add(1);
  return true;
}

int oldestSegment() {
  int slot = -1;
  for (unsigned i = 0; i < segmentCount; ++i) {
    if (segments[i].count > segments[i].sent && (slot < 0 || segments[i].id < segments[slot].id)) {
      slot = i;
    }
  }
  return slot;
}

bool buildPayload(int slot, unsigned count, String& body) {
  char path[16];
  segmentPath(slot, path);
  File file = LittleFS.open(path, FILE_READ);
  const bool legacy = segments[slot].legacy;
  const size_t recordSize = legacy ? sizeof(LegacyMeasurement) : sizeof(Measurement);
  if (!file || !file.seek(sizeof(SegmentHeader) + segments[slot].sent * recordSize)) {
    lastError.store("queue_read_failed");
    return false;
  }
  char prefix[180];
  snprintf(prefix, sizeof(prefix), "{\"device_code\":\"%s\",\"ingest_key\":\"%s\",\"rows\":[",
           settings.device, settings.ingestKey);
  if (!body.reserve(strlen(prefix) + count * (legacy ? 360 : 500) + 2) || !body.concat(prefix)) {
    lastError.store("low_heap");
    return false;
  }
  for (unsigned i = 0; i < count; ++i) {
    Measurement sample{};
    if (legacy) {
      LegacyMeasurement old{};
      if (file.read(reinterpret_cast<uint8_t*>(&old), sizeof(old)) != sizeof(old)) {
        lastError.store("queue_read_failed");
        return false;
      }
      sample.time = old.time;
      sample.reading = old.reading;
    } else if (file.read(reinterpret_cast<uint8_t*>(&sample), sizeof(sample)) != sizeof(sample)) {
      lastError.store("queue_read_failed");
      return false;
    }
    char boot[31], timestamp[26], recordedAt[29], values[9][16];
    const char* source;
    formatBootId(sample.time.bootId, boot);
    formatTimestamp(resolveTime(sample.time, source), timestamp);
    if (*timestamp) snprintf(recordedAt, sizeof(recordedAt), "\"%s\"", timestamp);
    else strcpy(recordedAt, "null");
    const char* co2Source = formatReading(sample.reading, values, "null");
    char row[464];
    const int length = snprintf(row, sizeof(row),
        "%s{\"boot_id\":\"%s\",\"uptime_s\":%lu,\"recorded_at\":%s,\"time_source\":\"%s\","
        "\"aqi\":%s,\"pm1_0\":%s,\"pm2_5\":%s,\"pm10\":%s,\"temperature_c\":%s,"
        "\"humidity_pct\":%s,\"co2_ppm\":%s,\"eco2_ppm\":%s,\"tvoc_ppb\":%s,\"co2_source\":\"%s\"",
        i ? "," : "", boot, static_cast<unsigned long>(sample.time.uptime), recordedAt, source,
        values[0], values[1], values[2], values[3], values[4], values[5], values[6],
        values[7], values[8], co2Source);
    if (length < 0 || size_t(length) >= sizeof(row) || !body.concat(row)) {
      lastError.store("payload_failed");
      return false;
    }
    if (!legacy) {
      char code[2 * sizeof(sample.roomCode)], name[2 * sizeof(sample.roomName)];
      sample.roomCode[sizeof(sample.roomCode) - 1] = '\0';
      sample.roomName[sizeof(sample.roomName) - 1] = '\0';
      copyJsonString(code, sizeof(code), sample.roomCode);
      copyJsonString(name, sizeof(name), sample.roomName);
      snprintf(row, sizeof(row), ",\"room_code\":\"%s\",\"room_name\":\"%s\"", code, name);
      if (!body.concat(row)) return false;
    }
    if (!body.concat("}")) return false;
  }
  return body.concat("]}");
}

bool enoughHeap() {
  return ESP.getFreeHeap() >= minFreeHeap &&
         heap_caps_get_largest_free_block(MALLOC_CAP_8BIT) >= minContiguousHeap;
}

int postMeasurements(WiFiClientSecure& client, const String& payload) {
  const char* authority = settings.url + 8;
  char host[sizeof(settings.url)];
  strlcpy(host, authority, sizeof(host));
  char* portText = strchr(host, ':');
  const uint16_t port = portText ? atoi(portText + 1) : 443;
  if (portText) *portText = '\0';
  if (!client.connect(host, port, 2500)) return -1;

  const bool legacyKey = strchr(settings.publicKey, '.') != nullptr;
  char headers[1152];
  const int length = snprintf(headers, sizeof(headers),
    "POST /rest/v1/rpc/ingest_measurements HTTP/1.1\r\nHost: %s\r\n"
    "Content-Type: application/json\r\nContent-Length: %u\r\nConnection: close\r\n"
    "apikey: %s\r\n%s%s%s\r\n", authority, (unsigned)payload.length(), settings.publicKey,
    legacyKey ? "Authorization: Bearer " : "", legacyKey ? settings.publicKey : "",
    legacyKey ? "\r\n" : "");
  if (length <= 0 || size_t(length) >= sizeof(headers) ||
      client.write(reinterpret_cast<const uint8_t*>(headers), length) != size_t(length) ||
      client.write(reinterpret_cast<const uint8_t*>(payload.c_str()), payload.length()) != payload.length()) {
    return -1;
  }

  // Acknowledgement is the HTTP status. Do not read or log the response body.
  char line[96];
  size_t used = 0;
  const uint32_t started = millis();
  while (used < sizeof(line) - 1 && millis() - started < 3500) {
    const int ch = client.read();
    if (ch < 0) {
      if (!client.connected()) return -1;
      vTaskDelay(pdMS_TO_TICKS(10));
    } else if (ch == '\n') {
      line[used] = '\0';
      if (used < 13 || strncmp(line, "HTTP/1.", 7) != 0 ||
          (line[7] != '0' && line[7] != '1') || line[8] != ' ' ||
          (line[12] != ' ' && line[12] != '\r')) return -1;
      for (unsigned i = 9; i < 12; ++i) if (line[i] < '0' || line[i] > '9') return -1;
      return (line[9] - '0') * 100 + (line[10] - '0') * 10 + line[11] - '0';
    } else {
      line[used++] = ch;
    }
  }
  return -1;
}

bool readChunkedBody(WiFiClientSecure& client, String& body) {
  constexpr size_t maxBody = 32768;
  if (!body.reserve(4096)) return false;
  while (client.connected() || client.available()) {
    String sizeLine = client.readStringUntil('\n');
    sizeLine.trim();
    const int extension = sizeLine.indexOf(';');
    if (extension >= 0) sizeLine.remove(extension);
    char* end = nullptr;
    const unsigned long chunkSize = strtoul(sizeLine.c_str(), &end, 16);
    if (!end || end == sizeLine.c_str() || *end || chunkSize > maxBody - body.length()) return false;
    if (!chunkSize) {
      while (client.connected() || client.available()) {
        String trailer = client.readStringUntil('\n');
        trailer.trim();
        if (trailer.isEmpty()) break;
      }
      return true;
    }
    size_t received = 0;
    const uint32_t started = millis();
    while (received < chunkSize && millis() - started < 8000) {
      while (client.available() && received < chunkSize) {
        body += char(client.read());
        ++received;
      }
      if (received < chunkSize) {
        if (!client.connected()) return false;
        vTaskDelay(pdMS_TO_TICKS(5));
      }
    }
    if (received != chunkSize) return false;
    if (client.read() != '\r' || client.read() != '\n') return false;
  }
  return false;
}

bool postJsonRpc(const char* function, const String& payload, String& response, int& statusCode) {
  statusCode = 503;
  if (!readConfigured() || !enoughHeap() || !tlsMutex ||
      xSemaphoreTake(tlsMutex, pdMS_TO_TICKS(25)) != pdTRUE) return false;
  if (WiFi.status() != WL_CONNECTED || otaActive.load() || portalActive.load()) {
    xSemaphoreGive(tlsMutex);
    return false;
  }

  bool ok = false;
  WiFiClientSecure client;
#if defined(IAQ_SUPABASE_DEBUG_INSECURE) && IAQ_SUPABASE_DEBUG_INSECURE
  client.setInsecure();
#else
  if (*rootCa) client.setCACert(rootCa);
  else client.useBuiltinCACertBundle();
#endif
  client.setHandshakeTimeout(4);
  client.setTimeout(7000);

  const char* authority = settings.url + 8;
  char host[sizeof(settings.url)];
  strlcpy(host, authority, sizeof(host));
  char* portText = strchr(host, ':');
  const uint16_t port = portText ? atoi(portText + 1) : 443;
  if (portText) *portText = '\0';

  if (client.connect(host, port, 3500)) {
    const bool legacyKey = strchr(settings.publicKey, '.') != nullptr;
    char headers[1152];
    const int length = snprintf(headers, sizeof(headers),
      "POST /rest/v1/rpc/%s HTTP/1.1\r\nHost: %s\r\n"
      "Content-Type: application/json\r\nAccept: application/json\r\n"
      "Content-Length: %u\r\nConnection: close\r\n"
      "apikey: %s\r\n%s%s%s\r\n", function, authority,
      static_cast<unsigned>(payload.length()), settings.publicKey,
      legacyKey ? "Authorization: Bearer " : "", legacyKey ? settings.publicKey : "",
      legacyKey ? "\r\n" : "");
    if (length > 0 && size_t(length) < sizeof(headers) &&
        client.write(reinterpret_cast<const uint8_t*>(headers), length) == size_t(length) &&
        client.write(reinterpret_cast<const uint8_t*>(payload.c_str()), payload.length()) == payload.length()) {
      String status = client.readStringUntil('\n');
      status.trim();
      const int firstSpace = status.indexOf(' ');
      if (status.startsWith("HTTP/1.") && firstSpace >= 0 && status.length() >= firstSpace + 4) {
        statusCode = status.substring(firstSpace + 1, firstSpace + 4).toInt();
        bool chunked = false;
        int contentLength = -1;
        while (client.connected() || client.available()) {
          String header = client.readStringUntil('\n');
          header.trim();
          if (header.isEmpty()) break;
          String lower = header;
          lower.toLowerCase();
          if (lower.startsWith("content-length:")) contentLength = lower.substring(15).toInt();
          else if (lower.startsWith("transfer-encoding:") && lower.indexOf("chunked") >= 0) chunked = true;
        }
        if (contentLength >= 0 && size_t(contentLength) <= 32768 && response.reserve(contentLength + 1)) {
          const uint32_t started = millis();
          while (response.length() < size_t(contentLength) && millis() - started < 8000) {
            while (client.available() && response.length() < size_t(contentLength)) response += char(client.read());
            if (response.length() < size_t(contentLength)) {
              if (!client.connected()) break;
              vTaskDelay(pdMS_TO_TICKS(5));
            }
          }
          ok = response.length() == size_t(contentLength);
        } else if (chunked) {
          ok = readChunkedBody(client, response);
        } else {
          ok = false;
        }
      }
    }
  }
  client.stop();
  xSemaphoreGive(tlsMutex);
  return ok && statusCode >= 200 && statusCode < 300;
}

bool transmit(int slot, unsigned count) {
  String body;
  if (!enoughHeap()) {
    lastError.store("low_heap");
    return false;
  }
  if (!buildPayload(slot, count, body)) return false;
  if (!enoughHeap()) {
    lastError.store("low_heap");
    return false;
  }
  if (otaActive.load() || portalActive.load()) return false;
  if (!tlsMutex || xSemaphoreTake(tlsMutex, pdMS_TO_TICKS(25)) != pdTRUE) {
    lastError.store("tls_busy");
    return false;
  }

  WiFiClientSecure client;
#if defined(IAQ_SUPABASE_DEBUG_INSECURE) && IAQ_SUPABASE_DEBUG_INSECURE
  client.setInsecure();
#else
  if (*rootCa) client.setCACert(rootCa);
  else client.useBuiltinCACertBundle();
#endif
  client.setHandshakeTimeout(4);
  const int result = postMeasurements(client, body);
  client.stop();
  xSemaphoreGive(tlsMutex);
  if (result >= 200 && result < 300) return true;
  lastError.store(result == 401 || result == 403 ? "credentials_rejected" :
                  result == 404 ? "rpc_not_found" :
                  result == 429 ? "rate_limited" :
                  result >= 500 ? "server_error" :
                  result >= 400 ? "request_rejected" : "connection_failed");
  return false;
}

bool sendBatch(Preferences& prefs, int slot) {
  Segment& segment = segments[slot];
  const unsigned count = min(segment.count - segment.sent, batchSize);
  if (!transmit(slot, count)) return false;
  const uint64_t checkpoint = (uint64_t(segment.id) << 32) | (segment.sent + count);
  if (prefs.putULong64("cursor", checkpoint) != sizeof(checkpoint)) {
    lastError.store("cursor_write_failed");
    return false;
  }
  segment.sent += count;
  pendingOnDisk.fetch_sub(count);
  lastSuccess.store(uptimeSeconds());
  lastError.store(nullptr);
  if (segment.sent == segment.count) {
    char path[16];
    segmentPath(slot, path);
    const bool removed = LittleFS.remove(path);
    segment = {0, 0, 0, !removed, false};
  }
  return true;
}

void run(void*) {
  // Arduino owns network initialization. Wait until its Wi-Fi task has initialized
  // the driver before starting SNTP, including when cloud upload is disabled.
  while (WiFi.getMode() == WIFI_MODE_NULL) {
    vTaskDelay(pdMS_TO_TICKS(100));
  }
  esp_sntp_config_t ntp = ESP_NETIF_SNTP_DEFAULT_CONFIG_MULTIPLE(
      3, ESP_SNTP_SERVER_LIST("pool.ntp.org", "time.google.com", "time.cloudflare.com"));
  ntp.wait_for_sync = false;
  ntp.sync_cb = [](struct timeval* value) {
    if (value->tv_sec >= earliestEpoch) clockSynced.store(true);
  };
  const bool ntpStarted = esp_netif_sntp_init(&ntp) == ESP_OK;
  if (!ntpStarted) {
    lastError.store("ntp_start_failed");
  }
  if (!inbox) {
    vTaskDelete(nullptr);
    return;
  }
  Preferences prefs;
  if (!prefs.begin(stateNamespace, false)) {
    storageFailed.store(true);
    lastError.store("state_unavailable");
    vTaskDelete(nullptr);
    return;
  }
  uint32_t savedDropped = prefs.getUInt("dropped", 0);
  dropped.fetch_add(savedDropped);
  collectSegments(prefs.getULong64("cursor", 0));

  uint32_t nextAttempt = 0;
  unsigned backoff = 2;
  while (true) {
    Measurement sample{};
    if (xQueueReceive(inbox, &sample, pdMS_TO_TICKS(500)) == pdTRUE &&
        !appendMeasurement(sample)) dropped.fetch_add(1);
    const uint32_t lost = dropped.load();
    if (lost != savedDropped && prefs.putUInt("dropped", lost) == sizeof(lost)) savedDropped = lost;

    const int slot = oldestSegment();
    if (slot < 0 || otaActive.load() || portalActive.load()) continue;
    if (WiFi.status() != WL_CONNECTED) {
      lastError.store("wifi_offline");
      continue;
    }
#if !defined(IAQ_SUPABASE_DEBUG_INSECURE) || !IAQ_SUPABASE_DEBUG_INSECURE
    if (!clockSynced.load()) {
      lastError.store(ntpStarted ? "waiting_for_ntp" : "ntp_start_failed");
      continue;
    }
#endif
    if (uptimeSeconds() < nextAttempt) continue;
    if (sendBatch(prefs, slot)) {
      backoff = 2;
      nextAttempt = uptimeSeconds() + 1;
    } else {
      nextAttempt = uptimeSeconds() + backoff;
      backoff = min(backoff * 2, 300U);
    }
  }
}

}  // namespace

void copyJsonString(char* output, size_t outputSize, const char* input) {
  if (!outputSize) return;
  size_t pos = 0;
  while (*input && pos + 1 < outputSize) {
    const unsigned char c = *input++;
    if (c < 0x20) continue;
    if (c == '"' || c == '\\') {
      if (pos + 2 >= outputSize) break;
      output[pos++] = '\\';
    }
    output[pos++] = static_cast<char>(c);
  }
  output[pos] = '\0';
}

void begin(WiFiManager& manager, bool filesystemMounted) {
  chipId = ESP.getEfuseMac();
  Preferences prefs;
  uint32_t counter = 0;
  if (prefs.begin(stateNamespace, false)) {
    counter = prefs.getUInt("boot", 0) + 1;
    prefs.putUInt("boot", counter);
    prefs.end();
  }
  bootId = (uint64_t(counter) << 32) | esp_random();
  if (!bootId) bootId = 1;
  readSettings(settings);
  if (!validUrl(settings.url)) settings.url[0] = '\0';
  if (!validPublicKey(settings.publicKey)) settings.publicKey[0] = '\0';
  if (!token(settings.device, 1)) settings.device[0] = '\0';
  configured = *settings.url && *settings.publicKey && *settings.device && token(settings.ingestKey, 32);
  if (!filesystemMounted && configured) lastError.store("storage_unavailable");
  if (configured && filesystemMounted) {
    destination = destinationId();
    inbox = xQueueCreate(4, sizeof(Measurement));
    if (!inbox) lastError.store("low_heap");
  }
  tlsMutex = xSemaphoreCreateMutex();
  if (!tlsMutex) lastError.store("low_heap");
  manager.setDebugOutput(false);
  manager.addParameter(&urlParam);
  manager.addParameter(&keyParam);
  manager.addParameter(&deviceParam);
  manager.addParameter(&ingestParam);
  if (xTaskCreatePinnedToCore(run, "SupabaseSync", 8192, nullptr, 1, nullptr, 1) != pdPASS) {
    lastError.store("task_start_failed");
    if (inbox) vQueueDelete(inbox);
    inbox = nullptr;
  }
}

void preparePortal() {
  Settings saved{};
  readSettings(saved);
  urlParam.setValue(validUrl(saved.url) ? saved.url : "", sizeof(settings.url) - 1);
  deviceParam.setValue(token(saved.device, 1) ? saved.device : "", sizeof(settings.device) - 1);
  keyParam.setValue("", sizeof(settings.publicKey) - 1);
  ingestParam.setValue("", sizeof(settings.ingestKey) - 1);
}

bool savePortalSettings() {
  Settings updated{};
  readSettings(updated);
  String url(urlParam.getValue());
  url.trim();
  if (url.endsWith("/")) url.remove(url.length() - 1);
  const char* device = deviceParam.getValue();
  const char* key = keyParam.getValue();
  const char* ingest = ingestParam.getValue();
  const bool urlProvided = url.length() > 0;
  const bool deviceProvided = *device != '\0';
  const bool changingDestination = (urlProvided && url != updated.url) ||
    (deviceProvided && strcmp(device, updated.device) != 0);
  const bool valid = (!url.length() || validUrl(url.c_str())) && (!*device || token(device, 1)) &&
    (!*key || validPublicKey(key)) && (!*ingest || token(ingest, 32)) &&
    (!changingDestination || !*updated.ingestKey || *ingest);
  if (valid) {
    if (urlProvided) strlcpy(updated.url, url.c_str(), sizeof(updated.url));
    if (deviceProvided) strlcpy(updated.device, device, sizeof(updated.device));
    if (*key) strlcpy(updated.publicKey, key, sizeof(updated.publicKey));
    if (*ingest) strlcpy(updated.ingestKey, ingest, sizeof(updated.ingestKey));
  }
  keyParam.setValue("", sizeof(settings.publicKey) - 1);
  ingestParam.setValue("", sizeof(settings.ingestKey) - 1);
  if (!valid) {
    urlParam.setValue(settings.url, sizeof(settings.url) - 1);
    deviceParam.setValue(settings.device, sizeof(settings.device) - 1);
    return false;
  }
  if (!*updated.url || !*updated.device) updated.ingestKey[0] = '\0';
  Preferences prefs;
  return prefs.begin(configNamespace, false) &&
         prefs.putBytes("settings", &updated, sizeof(updated)) == sizeof(updated);
}

void setOtaActive(bool active) { otaActive.store(active); }
void setPortalActive(bool active) { portalActive.store(active); }

void enqueue(const Measurement& measurement) {
  if (inbox && !storageFailed.load() && xQueueSend(inbox, &measurement, 0) != pdTRUE) {
    dropped.fetch_add(1);
    lastError.store("queue_busy");
  }
}

bool fetchTrendData(const char* metric, const char* roomId, uint32_t fromEpoch,
                    uint32_t toEpoch, const char* bucket, String& response, int& statusCode) {
  statusCode = 400;
  const char* metrics[] = {"co2_ppm", "pm1_0", "pm2_5", "pm10", "tvoc_ppb",
                           "temperature_c", "humidity_pct", "aqi"};
  const char* buckets[] = {"5min", "15min", "hour", "day"};
  const bool validMetric = metric && std::any_of(std::begin(metrics), std::end(metrics),
      [metric](const char* value) { return strcmp(metric, value) == 0; });
  const bool validBucket = bucket && std::any_of(std::begin(buckets), std::end(buckets),
      [bucket](const char* value) { return strcmp(bucket, value) == 0; });
  if (!validMetric || !validBucket || !fromEpoch || toEpoch <= fromEpoch ||
      uint64_t(toEpoch) - fromEpoch > 7ULL * 24 * 60 * 60) return false;
  if (!readConfigured()) {
    statusCode = 503;
    return false;
  }
  if (WiFi.status() != WL_CONNECTED || otaActive.load() || portalActive.load()) {
    statusCode = 503;
    return false;
  }

  bool validRoom = !roomId || !*roomId;
  if (roomId && *roomId) {
    validRoom = strlen(roomId) <= 18 && std::all_of(roomId, roomId + strlen(roomId),
        [](char c) { return c >= '0' && c <= '9'; }) && strtoull(roomId, nullptr, 10) > 0;
  }
  if (!validRoom) return false;

  const auto isoTime = [](uint32_t epoch, char (&output)[21]) {
    const time_t value = static_cast<time_t>(epoch);
    struct tm utc{};
    if (!gmtime_r(&value, &utc)) return false;
    return strftime(output, sizeof(output), "%Y-%m-%dT%H:%M:%SZ", &utc) == 20;
  };
  char from[21], to[21];
  if (!isoTime(fromEpoch, from) || !isoTime(toEpoch, to)) return false;

  String roomPayload;
  if (!roomPayload.reserve(96)) {
    statusCode = 503;
    return false;
  }
  roomPayload = String("{\"device_code\":\"") + settings.device + "\"}";
  String rooms;
  if (!postJsonRpc("list_rooms", roomPayload, rooms, statusCode)) {
    response = rooms;
    return false;
  }
  if (!rooms.startsWith("[")) {
    statusCode = 502;
    return false;
  }

  String query;
  if (!query.reserve(320)) {
    statusCode = 503;
    return false;
  }
  query = String("{\"device_code\":\"") + settings.device + "\",\"room_id\":";
  query += (roomId && *roomId) ? roomId : "null";
  query += String(",\"metric\":\"") + metric + "\",\"from\":\"" + from +
           "\",\"to\":\"" + to + "\"}";

  String summary;
  if (!postJsonRpc("stats_summary", query, summary, statusCode)) {
    response = summary;
    return false;
  }
  if (!summary.startsWith("{")) {
    statusCode = 502;
    return false;
  }

  String seriesQuery = query;
  seriesQuery.remove(seriesQuery.length() - 1);
  seriesQuery += String(",\"bucket\":\"") + bucket + "\"}";
  String series;
  if (!postJsonRpc("stats_series", seriesQuery, series, statusCode)) {
    response = series;
    return false;
  }
  if (!series.startsWith("[")) {
    statusCode = 502;
    return false;
  }

  if (!response.reserve(rooms.length() + summary.length() + series.length() + 40)) {
    statusCode = 503;
    return false;
  }
  response = String("{\"rooms\":") + rooms + ",\"series\":" + series +
             ",\"summary\":" + summary + "}";
  statusCode = 200;
  return true;
}

bool trendsConfigured() { return readConfigured(); }

String statusJson(bool includePublicConfig) {
  const uint32_t success = lastSuccess.load();
  const char* error = lastError.load();
  String json = String("{\"enabled\":") + (configured && inbox && !storageFailed.load() ? "true" : "false") +
    ",\"last_success_age_s\":" + (success ? String(uptimeSeconds() - success) : String("null")) +
    ",\"pending\":" + String(pendingOnDisk.load() + (inbox ? uxQueueMessagesWaiting(inbox) : 0)) +
    ",\"dropped\":" + String(dropped.load()) + ",\"last_error\":" +
    (error ? String("\"") + error + "\"" : String("null"));
  if (includePublicConfig) {
    json += String(",\"url\":\"") + settings.url + "\",\"anon_key\":\"" + settings.publicKey +
            "\",\"device_code\":\"" + settings.device + "\"";
    if (strncmp(settings.publicKey, "sb_publishable_", 15) == 0)
      json += String(",\"publishable_key\":\"") + settings.publicKey + "\"";
  }
  json += '}';
  return json;
}

SampleTime captureTime(uint32_t uptime) {
  const time_t now = clockSynced.load() ? time(nullptr) : 0;
  return {bootId, uptime, now >= earliestEpoch ? static_cast<uint32_t>(now) : 0};
}

uint32_t resolveTime(const SampleTime& sample, const char*& source) {
  if (sample.recordedAt >= earliestEpoch) {
    source = "ntp";
    return sample.recordedAt;
  }
  if (bootId && sample.bootId == bootId && clockSynced.load()) {
    const uint32_t uptime = uptimeSeconds();
    const time_t now = time(nullptr);
    if (uptime >= sample.uptime && now >= time_t(earliestEpoch) + (uptime - sample.uptime)) {
      source = "estimated";
      return static_cast<uint32_t>(now - (uptime - sample.uptime));
    }
  }
  source = "received";
  return 0;
}

void formatBootId(uint64_t boot, char (&output)[31]) {
  if (!boot) {
    output[0] = '\0';
    return;
  }
  snprintf(output, sizeof(output), "%012llx-%016llx",
           static_cast<unsigned long long>(chipId), static_cast<unsigned long long>(boot));
}

void formatTimestamp(uint32_t epoch, char (&output)[26], bool vietnam) {
  output[0] = '\0';
  if (!epoch) return;
  const time_t time = static_cast<time_t>(epoch) + (vietnam ? 7 * 3600 : 0);
  struct tm utc;
  if (!gmtime_r(&time, &utc)) return;
  snprintf(output, sizeof(output), "%04u-%02u-%02uT%02u:%02u:%02u%s",
           unsigned(utc.tm_year + 1900) % 10000U, unsigned(utc.tm_mon + 1) % 100U,
           unsigned(utc.tm_mday) % 100U, unsigned(utc.tm_hour) % 100U, unsigned(utc.tm_min) % 100U,
           unsigned(utc.tm_sec) % 100U, vietnam ? "+07:00" : "Z");
}

const char* formatReading(const Reading& r, char (&values)[9][16], const char* missing) {
  const char* source = r.flags & Scd ? "sensor" : r.flags & EstimatedCo2 ? "estimated" : "unavailable";
  const bool pms = r.flags & Pms, env = r.flags & Environment, ccs = r.flags & Ccs;
  const bool valid[] = {pms, pms, pms, pms, env, env, bool(r.flags & (Scd | EstimatedCo2)), ccs, ccs};
  const int32_t numbers[] = {r.aqi, r.pm1, r.pm25, r.pm10, r.temperature10, r.humidity10,
                             r.co2, r.eco2, r.tvoc};
  for (unsigned i = 0; i < 9; ++i) {
    if (!valid[i]) strlcpy(values[i], missing, sizeof(values[i]));
    else if (i == 4 || i == 5) snprintf(values[i], sizeof(values[i]), "%.1f", numbers[i] / 10.0);
    else snprintf(values[i], sizeof(values[i]), "%ld", static_cast<long>(numbers[i]));
  }
  return source;
}

}  // namespace SupabaseSync
