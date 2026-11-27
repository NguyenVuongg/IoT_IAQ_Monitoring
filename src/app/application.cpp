#include "app/application.h"
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <WiFi.h>
#include <LittleFS.h>
#include "Adafruit_CCS811.h"
#include <Arduino_GFX_Library.h>
#include <WiFiManager.h>
#include <Preferences.h>
#include <SensirionI2cScd4x.h> 
#include <atomic>
#include <cstring>

// Thư viện mạng phục vụ Web Server & OTA nâng cao
#include <WebServer.h>
#include <ESPmDNS.h>
#include <ElegantOTA.h>

#include "config/hardware.h"
#if __has_include("config/secrets.h")
#include "config/secrets.h"
#endif
#include "cloud/supabase_sync.h"
#include "sensors/air_quality.h"


const char* localApSsid = "IAQ-EDU";
const char* localApPassword = "";
bool otaEnabled = false;
const char* historyFilePath = "/iaq_history.bin";
const uint32_t historyMagic = 0x41475131;
const uint16_t historyVersion = 1;
const uint32_t historyCapacity = 10080; // Một mẫu/phút trong 7 ngày.
const uint32_t historyIntervalMs = 60000;
// Giá trị mô phỏng/ước lượng là tính năng DEMO khi cảm biến SCD41 lỗi.
// Không sử dụng CO2 fallback như một phép đo CO2 thực tế.

// ====================== KHỞI TẠO ĐỐI TƯỢNG ======================
Preferences prefs;
char roomId[6] = "";
char roomName[50] = "";
// The portal restarts the device after saving. Keep this boot's sampling room
// fixed until then, including any sample taken while the save is in progress.
char sampleRoomCode[8] = "default";
char sampleRoomName[50] = "";

SensirionI2cScd4x scd4x;
Adafruit_CCS811 ccs;
Arduino_DataBus *bus = new Arduino_ESP32SPI(TFT_DC, TFT_CS, TFT_SCL, TFT_SDA, -1);
// ST7789 1.54-inch square panel (240x240). The previous 240x280 setup
// included a 20-pixel vertical offset for a taller panel.
Arduino_GFX *tft = new Arduino_ST7789(bus, TFT_RES, 1, true, 240, 240, 0, 0, 0, 0);

WiFiManager wm;
WiFiManagerParameter custom_room("room", "New Room ID", "", 5);
WiFiManagerParameter custom_room_name( "roomname", "Room Name", "",50);
char portalRoomHtml[448]{};
WiFiManagerParameter custom_room_html(portalRoomHtml);
bool portalCloudSaved = true;

WebServer server(80);
bool isServerRunning = false; // Biến cờ kiểm soát trạng thái Web Server nội bộ
bool littleFsMounted = false;
bool historyStorageReady = false;
bool scdHardwareReady = false;
bool ccsHardwareReady = false;

// SCD41: lỗi I2C khi khởi động không làm tắt cảm biến vĩnh viễn.
// Chỉ task cảm biến truy cập SCD41 sau setup(), tránh tranh chấp Wire.
uint32_t lastScdInitAttemptMs = 0;
const uint32_t scdInitRetryIntervalMs = 15000UL;

void reportScdError(const char* step, uint16_t error) {
  if (error == 0) return;
  char detail[128] = {0};
  errorToString(error, detail, sizeof(detail));
  Serial.printf("[SCD41] %s: code=%u, detail=%s\n", step,
                (unsigned)error, detail);
}

bool startScd41() {
  lastScdInitAttemptMs = millis();
  // Wake-up có thể NACK khi module vốn không ngủ, không xem là lỗi kết luận.
  scd4x.wakeUp();
  delay(30);

  uint16_t err = scd4x.stopPeriodicMeasurement();
  if (err != 0) {
    reportScdError("stopPeriodicMeasurement", err);
    return false;
  }
  delay(500);
  err = scd4x.startPeriodicMeasurement();
  if (err != 0) {
    reportScdError("startPeriodicMeasurement", err);
    return false;
  }
  Serial.println("[SCD41] Periodic measurement started; first sample in ~5s.");
  return true;
}


struct HistoryHeader {
  uint32_t magic;
  uint16_t version;
  uint32_t nextIndex;
  uint32_t count;
};

struct HistoryRecord {
  uint32_t uptimeSeconds;
  int16_t aqi;
  int16_t pm1;
  int16_t pm25;
  int16_t pm10;
  int16_t temperature10;
  int16_t humidity10;
  int16_t co2;
  int16_t eco2;
  int16_t tvoc;
  uint8_t sensorFlags;
};

HistoryHeader historyHeader;

constexpr uint32_t historyTimeShardSize = 256;

void historyTimePath(uint32_t index, char (&path)[24]) {
  snprintf(path, sizeof(path), "/iaq-time-%02lu.bin", (unsigned long)(index / historyTimeShardSize));
}

size_t historyTimeOffset(uint32_t index) {
  return (index % historyTimeShardSize) * sizeof(SupabaseSync::SampleTime);
}

bool writeHistoryTime(File& file, uint32_t index, const SupabaseSync::SampleTime& sample) {
  return file.seek(historyTimeOffset(index)) &&
    file.write(reinterpret_cast<const uint8_t*>(&sample), sizeof(sample)) == sizeof(sample);
}

bool initializeHistoryStorage() {
  littleFsMounted = LittleFS.begin(true);
  if (!littleFsMounted) return false;

  File file = LittleFS.open(historyFilePath, FILE_READ);
  if (file) {
    bool valid = file.read((uint8_t*)&historyHeader, sizeof(historyHeader)) == sizeof(historyHeader) &&
      historyHeader.magic == historyMagic &&
      historyHeader.version == historyVersion &&
      historyHeader.nextIndex < historyCapacity &&
      historyHeader.count <= historyCapacity;
    file.close();
    if (valid) return true;
    if (!LittleFS.remove(historyFilePath)) return false;
  }
  for (uint32_t i = 0; i < historyCapacity; i += historyTimeShardSize) {
    char path[24];
    historyTimePath(i, path);
    if (LittleFS.exists(path) && !LittleFS.remove(path)) return false;
  }

  historyHeader = {historyMagic, historyVersion, 0, 0};
  file = LittleFS.open(historyFilePath, FILE_WRITE);
  if (!file) return false;
  bool written = file.write((uint8_t*)&historyHeader, sizeof(historyHeader)) == sizeof(historyHeader);
  file.close();
  return written;
}

bool saveHistoryRecord(int aqi, int pm1, int pm25, int pm10, float temperature,
                       float humidity, int co2, int eco2, int tvoc,
                       bool pmsOk, bool scdOk, bool ccsOk, bool co2Estimated,
                       const SupabaseSync::SampleTime& sampleTime) {
  if (!historyStorageReady) return false;

  HistoryRecord record = {
    sampleTime.uptime,
    (int16_t)aqi, (int16_t)pm1, (int16_t)pm25, (int16_t)pm10,
    (int16_t)round(temperature * 10.0f), (int16_t)round(humidity * 10.0f),
    (int16_t)((scdOk || co2Estimated) ? co2 : 0), (int16_t)eco2, (int16_t)tvoc,
    (uint8_t)((pmsOk ? 1 : 0) | (scdOk ? 2 : 0) |
              (ccsOk ? 4 : 0) | (co2Estimated ? 8 : 0))
  };

  File file = LittleFS.open(historyFilePath, "r+");
  if (!file) return false;
  const uint32_t index = historyHeader.nextIndex;
  char timePath[24];
  historyTimePath(index, timePath);
  const bool timeFileExists = LittleFS.exists(timePath);
  // Clear metadata before a slot is reused. Interrupted writes then leave an unknown time.
  if (historyHeader.count == historyCapacity && timeFileExists) {
    File timeFile = LittleFS.open(timePath, "r+");
    if (!timeFile) return false;
    if (timeFile.size() > historyTimeOffset(index)) {
      if (!writeHistoryTime(timeFile, index, {})) return false;
      timeFile.close();
      timeFile = LittleFS.open(timePath, FILE_READ);
      uint64_t oldBoot = 0;
      if (!timeFile || !timeFile.seek(historyTimeOffset(index)) ||
          timeFile.read(reinterpret_cast<uint8_t*>(&oldBoot), sizeof(oldBoot)) != sizeof(oldBoot) ||
          oldBoot) return false;
    }
  }
  size_t offset = sizeof(HistoryHeader) + index * sizeof(HistoryRecord);
  bool written = file.seek(offset) &&
    file.write((uint8_t*)&record, sizeof(record)) == sizeof(record);
  if (written) {
    HistoryHeader next = historyHeader;
    next.nextIndex = (index + 1) % historyCapacity;
    if (next.count < historyCapacity) next.count++;
    written = file.seek(0) &&
      file.write((uint8_t*)&next, sizeof(next)) == sizeof(next);
    if (written) historyHeader = next;
  }
  file.close();
  if (written) {
    File timeFile = LittleFS.open(timePath, timeFileExists ? "r+" : FILE_WRITE);
    if (timeFile) writeHistoryTime(timeFile, index, sampleTime);
  }
  return written;
}

bool parseExportBound(const String& value, uint32_t& bound) {
  const size_t length = value.length();
  const char* digits = value.c_str();
  bound = 0;
  if (!length) return true;
  const auto decimal = [](const char* text, size_t count) -> int64_t {
    int64_t result = 0;
    for (size_t i = 0; i < count; ++i) {
      if (text[i] < '0' || text[i] > '9') return -1;
      result = result * 10 + (text[i] - '0');
    }
    return result;
  };
  int64_t seconds = length <= 10 ? decimal(digits, length) : -1;
  if (seconds < 0) {
    const bool full = length == 20;
    if ((!full && length != 10) || digits[4] != '-' || digits[7] != '-' ||
        (full && (digits[10] != 'T' || digits[13] != ':' || digits[16] != ':' || digits[19] != 'Z'))) {
      return false;
    }
    const int year = decimal(digits, 4), month = decimal(digits + 5, 2), day = decimal(digits + 8, 2);
    const int hour = full ? decimal(digits + 11, 2) : 0;
    const int minute = full ? decimal(digits + 14, 2) : 0;
    const int second = full ? decimal(digits + 17, 2) : 0;
    if (year < 1970 || year > 2106 || month < 1 || month > 12 || day < 1 ||
        hour < 0 || hour > 23 || minute < 0 || minute > 59 || second < 0 || second > 59) return false;
    const auto leap = [](int y) { return y % 4 == 0 && (y % 100 != 0 || y % 400 == 0); };
    const int daysBeforeMonth[] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334, 365};
    if (day > daysBeforeMonth[month] - daysBeforeMonth[month - 1] + (month == 2 && leap(year))) return false;
    int days = daysBeforeMonth[month - 1] + day - 1 + (month > 2 && leap(year));
    for (int y = 1970; y < year; ++y) days += leap(y) ? 366 : 365;
    seconds = int64_t(days) * 86400 + hour * 3600 + minute * 60 + second;
  }
  if (!seconds || seconds > UINT32_MAX) return false;
  bound = static_cast<uint32_t>(seconds);
  return true;
}

void exportHistoryCsv() {
  uint32_t from, to;
  if (!parseExportBound(server.arg("from"), from) || !parseExportBound(server.arg("to"), to) ||
      (from && to && from > to)) {
    server.send(400, "application/json", "{\"error\":\"invalid_date_range\"}");
    return;
  }
  File history;
  if (historyStorageReady) history = LittleFS.open(historyFilePath, FILE_READ);
  if (!history) {
    server.send(503, "application/json", "{\"error\":\"storage_unavailable\"}");
    return;
  }
  server.sendHeader("Cache-Control", "no-store");
  server.sendHeader("Content-Disposition", "attachment; filename=\"iaq-device.csv\"");
  server.setContentLength(CONTENT_LENGTH_UNKNOWN);
  server.send(200, "text/csv; charset=utf-8", "");
  server.sendContent("\xef\xbb\xbf" "boot_id,uptime_s,recorded_at,time_vietnam,time_source,aqi,pm1_0,pm2_5,"
                     "pm10,temperature_c,humidity_pct,co2_ppm,eco2_ppm,tvoc_ppb,co2_source\r\n");

  char chunk[1024];
  size_t used = 0;
  File timeFile;
  uint32_t openShard = UINT32_MAX;
  const uint32_t head = (historyHeader.nextIndex + historyCapacity - historyHeader.count) % historyCapacity;
  for (uint32_t i = 0; i < historyHeader.count; ++i) {
    const uint32_t index = (head + i) % historyCapacity;
    HistoryRecord record;
    if (!history.seek(sizeof(HistoryHeader) + index * sizeof(record)) ||
        history.read(reinterpret_cast<uint8_t*>(&record), sizeof(record)) != sizeof(record)) {
      server.client().stop();
      return;
    }
    const uint32_t shard = index / historyTimeShardSize;
    if (openShard != shard) {
      timeFile.close();
      char path[24];
      historyTimePath(index, path);
      timeFile = LittleFS.open(path, FILE_READ);
      openShard = shard;
    }
    SupabaseSync::SampleTime sample{};
    const bool timeKnown = timeFile && timeFile.seek(historyTimeOffset(index)) &&
        timeFile.read(reinterpret_cast<uint8_t*>(&sample), sizeof(sample)) == sizeof(sample) &&
        sample.bootId && sample.uptime == record.uptimeSeconds;
    if (!timeKnown) sample = {0, record.uptimeSeconds, 0};
    const char* timeSource;
    const uint32_t epoch = SupabaseSync::resolveTime(sample, timeSource);
    if ((from || to) && (!epoch || (from && epoch < from) || (to && epoch >= to))) continue;

    const SupabaseSync::Reading reading{record.aqi, record.pm1, record.pm25, record.pm10,
      record.temperature10, record.humidity10, record.co2, record.eco2, record.tvoc,
      (uint8_t)(record.sensorFlags | ((record.sensorFlags & 2) ? SupabaseSync::Environment : 0))};
    char values[9][16], row[300], iso[26], vietnam[26], boot[31];
    const char* co2Source = SupabaseSync::formatReading(reading, values, "");
    SupabaseSync::formatBootId(sample.bootId, boot);
    SupabaseSync::formatTimestamp(epoch, iso);
    SupabaseSync::formatTimestamp(epoch, vietnam, true);
    const int length = snprintf(row, sizeof(row), "%s,%lu,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s\r\n",
      boot, (unsigned long)record.uptimeSeconds, iso, vietnam, epoch ? timeSource : "unknown",
      values[0], values[1], values[2], values[3], values[4], values[5], values[6], values[7],
      values[8], co2Source);
    if (length < 0 || (size_t)length >= sizeof(row)) {
      server.client().stop();
      return;
    }
    if (used + length > sizeof(chunk)) {
      if (!server.client().connected()) return;
      server.sendContent(chunk, used);
      used = 0;
      delay(1);
    }
    memcpy(chunk + used, row, length);
    used += length;
  }
  if (used) server.sendContent(chunk, used);
  server.sendContent("");
}



#include "network/web_assets.h"

// ====================== BỘ LỌC TÍN HIỆU KALMAN ======================
class SimpleKalmanFilter {
  public:
    SimpleKalmanFilter(float mea_e, float est_e, float q) { _err_measure = mea_e; _err_estimate = est_e; _q = q; }
    float updateEstimate(float mea) {
      float _kalman_gain = _err_estimate / (_err_estimate + _err_measure);
      float _current_estimate = _last_estimate + _kalman_gain * (mea - _last_estimate);
      _err_estimate = (1.0 - _kalman_gain) * _err_estimate + fabs(_last_estimate - _current_estimate) * _q;
      _last_estimate = _current_estimate;
      return _current_estimate;
    }
  private:
    float _err_measure, _err_estimate, _q, _last_estimate = 0;
};
SimpleKalmanFilter tempK(0.4, 0.4, 0.02), humK(1.0, 1.0, 0.03);

// ====================== BỘ LỌC TRUNG VỊ (MEDIAN FILTER) ======================
template<int SIZE>
class MedianFilter {
  public:
    float update(float input) {
      if (!_initialized) {
        for (int i = 0; i < SIZE; i++) _buffer[i] = input;
        _initialized = true;
      }
      _buffer[_index] = input;
      _index = (_index + 1) % SIZE;
      float temp[SIZE];
      for (int i = 0; i < SIZE; i++) temp[i] = _buffer[i];
      for (int i = 0; i < SIZE - 1; i++) {
        for (int j = i + 1; j < SIZE; j++) {
          if (temp[j] < temp[i]) {
            float t = temp[i];
            temp[i] = temp[j]; temp[j] = t;
          }
        }
      }
      return temp[SIZE / 2];
    }
  private:
    float _buffer[SIZE] = {0};
    int _index = 0;
    bool _initialized = false;
};
MedianFilter<5> pm25Median; MedianFilter<5> pm10Median; MedianFilter<5> pm1Median;
MedianFilter<5> tvocMedian; MedianFilter<5> eco2Median;

// ====================== BỘ LỌC EMA THÍCH NGHỊ (ADAPTIVE EMA) ======================
class AdaptiveEMA {
  public:
    AdaptiveEMA(float slowAlpha, float fastAlpha, float threshold) {
      _slowAlpha = slowAlpha; _fastAlpha = fastAlpha; _threshold = threshold;
    }
    float update(float input) {
      if (!_initialized) { _last = input; _initialized = true; return _last; }
      float diff = fabs(input - _last);
      float alpha = (diff > _threshold) ? _fastAlpha : _slowAlpha;
      _last = alpha * input + (1.0f - alpha) * _last;
      return _last;
    }
  private:
    float _slowAlpha, _fastAlpha, _threshold, _last = 0; bool _initialized = false;
};
AdaptiveEMA pm25EMA(0.08, 0.35, 12.0); AdaptiveEMA pm10EMA(0.08, 0.35, 15.0);
AdaptiveEMA pm1EMA (0.08, 0.35, 10.0);  AdaptiveEMA co2EMA (0.05, 0.25, 80.0);
AdaptiveEMA tvocEMA(0.02, 0.18, 80.0); AdaptiveEMA eco2EMA(0.03, 0.20, 100.0);

// ====================== SLEW RATE LIMITER CHO TFT UI ======================
class SlewRateLimiter {
  public:
    SlewRateLimiter(float maxStepPerSec) { _maxStep = maxStepPerSec; }
    float update(float target, float deltaSec) {
      if (!_initialized) { _current = target; _initialized = true; return _current; }
      float diff = target - _current;
      float step = _maxStep * deltaSec;
      if (fabs(diff) > step) { _current += (diff > 0) ? step : -step; } 
      else { _current = target; }
      return _current;
    }
  private:
    float _current = 0; float _maxStep; bool _initialized = false;
};
SlewRateLimiter co2Display(50.0); SlewRateLimiter pm25Display(2.0);

// ================= BITMAPS ĐỒ HỌA MÀN HÌNH =================
const unsigned char epd_bitmap_network_4_bars [] PROGMEM = { 0x00, 0x0e, 0x00, 0x0e, 0x00, 0x0e, 0x00, 0x0e, 0x00, 0xee, 0x00, 0xee, 0x00, 0xee, 0x00, 0xee, 0x0e, 0xee, 0x0e, 0xee, 0x0e, 0xee, 0x0e, 0xee, 0xee, 0xee, 0xee, 0xee, 0xee, 0xee, 0x00, 0x00 };
const unsigned char epd_bitmap_wifi_not_connected [] PROGMEM = { 0x21, 0xf0, 0x00, 0x16, 0x0c, 0x00, 0x08, 0x03, 0x00, 0x25, 0xf0, 0x80, 0x42, 0x0c, 0x40, 0x89, 0x02, 0x20, 0x10, 0xa1, 0x00, 0x23, 0x58, 0x80, 0x04, 0x24, 0x00, 0x08, 0x52, 0x00, 0x01, 0xa8, 0x00, 0x02, 0x04, 0x00, 0x00, 0x42, 0x00, 0x00, 0xa1, 0x00, 0x00, 0x40, 0x80, 0x00, 0x00, 0x00 };
const unsigned char epd_bitmap_network_www [] PROGMEM = { 0x03, 0xc0, 0x0d, 0xb0, 0x32, 0x4c, 0x24, 0x24, 0x44, 0x22, 0x7f, 0xfe, 0x88, 0x11, 0x88, 0x11, 0x88, 0x11, 0x88, 0x11, 0x7f, 0xfe, 0x44, 0x22, 0x24, 0x24, 0x32, 0x4c, 0x0d, 0xb0, 0x03, 0xc0 };
const unsigned char epd_bitmap_wifi [] PROGMEM = { 0x01, 0xf0, 0x00, 0x06, 0x0c, 0x00, 0x18, 0x03, 0x00, 0x21, 0xf0, 0x80, 0x46, 0x0c, 0x40, 0x88, 0x02, 0x20, 0x10, 0xe1, 0x00, 0x23, 0x18, 0x80, 0x04, 0x04, 0x00, 0x08, 0x42, 0x00, 0x01, 0xb0, 0x00, 0x02, 0x08, 0x00, 0x00, 0x40, 0x00, 0x00, 0xa0, 0x00, 0x00, 0x40, 0x00, 0x00, 0x00, 0x00 };
const unsigned char epd_bitmap_weather_temperature [] PROGMEM = { 0x03, 0xf0, 0x00, 0x00, 0x03, 0xf0, 0x00, 0x00, 0x0c, 0x0c, 0x00, 0x0c, 0x0c, 0x0c, 0x00, 0x0c, 0x0c, 0xcf, 0x00, 0x33, 0x0c, 0xcf, 0x00, 0x33, 0x0c, 0xcc, 0x00, 0x0c, 0x0c, 0xcc, 0x00, 0x0c, 0x0c, 0xcf, 0x0f, 0xc0, 0x0c, 0xcf, 0x0f, 0xc0, 0x0c, 0xcc, 0x3c, 0x00, 0x0c, 0xcc, 0x3c, 0x00, 0x0c, 0xcf, 0x30, 0x00, 0x0c, 0xcf, 0x30, 0x00, 0x0c, 0xcc, 0x30, 0x00, 0x0c, 0xcc, 0x30, 0x00, 0x0c, 0xcc, 0x3c, 0x00, 0x0c, 0xcc, 0x3c, 0x00, 0x30, 0xc3, 0x0f, 0xc0, 0x30, 0xc3, 0x0f, 0xc0, 0xc3, 0xf0, 0xc0, 0x00, 0xc3, 0xf0, 0xc0, 0x00, 0xcc, 0xfc, 0xc0, 0x00, 0xcc, 0xfc, 0xc0, 0x00, 0xcf, 0xfc, 0xc0, 0x00, 0xcf, 0xfc, 0xc0, 0x00, 0xc3, 0xf0, 0xc0, 0x00, 0xc3, 0xf0, 0xc0, 0x00, 0x30, 0x03, 0x00, 0x00, 0x30, 0x03, 0x00, 0x00, 0x0f, 0xfc, 0x00, 0x00, 0x0f, 0xfc, 0x00, 0x00 };
const unsigned char epd_bitmap_weather_humidity [] PROGMEM = { 0x00, 0x30, 0x00, 0x00, 0x30, 0x00, 0x00, 0x30, 0x00, 0x00, 0x30, 0x00, 0x00, 0xf0, 0x00, 0x00, 0xf0, 0x00, 0x00, 0xfc, 0x00, 0x00, 0xfc, 0x00, 0x03, 0xfc, 0x00, 0x03, 0xfc, 0x00, 0x03, 0xff, 0x00, 0x03, 0xff, 0x00, 0x0f, 0xff, 0xc0, 0x0f, 0xff, 0xc0, 0x0f, 0xff, 0xc0, 0x0f, 0xff, 0xc0, 0x3f, 0xfc, 0xf0, 0x3f, 0xfc, 0xf0, 0x3f, 0xff, 0x30, 0x3f, 0xff, 0x30, 0xff, 0xff, 0x3c, 0xff, 0xff, 0x3c, 0xff, 0xff, 0xfc, 0xff, 0xff, 0xfc, 0x3f, 0xff, 0xf0, 0x3f, 0xff, 0xf0, 0x3f, 0xff, 0xf0, 0x3f, 0xff, 0xf0, 0x0f, 0xff, 0xc0, 0x0f, 0xff, 0xc0, 0x00, 0xff, 0x00, 0x00, 0xff, 0x00 };

// ================= BIẾN CHIA SẺ VÀ CƠ CHẾ ĐỒNG BỘ FREERTOS =================
struct SharedData {
  float    sh_temp = 0.0; float    sh_hum = 0.0;
  uint16_t sh_pm25 = 0;   uint16_t sh_pm10 = 0;
  int      sh_aqi = 0;    int      sh_pm1 = 0;
  int      sh_co2 = 0;     int      sh_eco2 = 0; int      sh_tvoc = 0;
  bool     sh_co2Estimated = false;
  bool     sh_isPushSuccess = false; bool     sh_isConnected = false;
  bool     sh_pmsStatus = false;     bool     sh_scdStatus = false; bool     sh_envStatus = false; bool     sh_ccsStatus = false;
  bool     sh_portalRunning = false; bool     sh_otaRunning = false;    
  bool     sh_mustRedraw = false;
  uint32_t lastPmsPacketMs = 0, lastScdSuccessMs = 0, lastCcsSuccessMs = 0;
};
SharedData shared; 
uint8_t pmsBuffer[32]; 

SemaphoreHandle_t xMutex = NULL; TaskHandle_t xTaskTFTHandle = NULL; TaskHandle_t portalTaskHandle = NULL;

constexpr uint32_t liveIntervalMs = 5000;
constexpr uint32_t liveWindowMs = 50 * 60 * 1000;
constexpr unsigned liveCapacity = liveWindowMs / liveIntervalMs + 1;
struct LiveSample {
  uint32_t uptimeMs;
  uint16_t aqi, pm25, pm1, pm10, co2, tvoc, humidity10;
  int16_t temperature10;
  uint8_t flags;
};
static LiveSample liveHistory[liveCapacity];
static unsigned liveNext = 0, liveCount = 0;

static void recordLiveSample() {
  static uint32_t lastSample = 0;
  const uint32_t now = millis();
  if (now - lastSample < liveIntervalMs ||
      xSemaphoreTake(xMutex, pdMS_TO_TICKS(10)) != pdTRUE) return;

  const uint8_t flags = (shared.sh_pmsStatus ? SupabaseSync::Pms : 0) |
      (shared.sh_scdStatus ? SupabaseSync::Scd : 0) |
      (shared.sh_ccsStatus ? SupabaseSync::Ccs : 0) |
      (shared.sh_envStatus ? SupabaseSync::Environment : 0) |
      (shared.sh_co2Estimated ? SupabaseSync::EstimatedCo2 : 0);
  liveHistory[liveNext] = {now, uint16_t(shared.sh_aqi), shared.sh_pm25,
      uint16_t(shared.sh_pm1), shared.sh_pm10, uint16_t(shared.sh_co2),
      uint16_t(shared.sh_tvoc), uint16_t(lroundf(shared.sh_hum * 10.0f)),
      int16_t(lroundf(shared.sh_temp * 10.0f)), flags};
  liveNext = (liveNext + 1) % liveCapacity;
  if (liveCount < liveCapacity) ++liveCount;
  lastSample = now;
  xSemaphoreGive(xMutex);
}

static void sendLiveHistory() {
  char boot[31];
  SupabaseSync::formatBootId(SupabaseSync::captureTime(0).bootId, boot);
  const long cursor = server.arg("boot") == boot ? server.arg("after").toInt() : 0;
  if (xSemaphoreTake(xMutex, pdMS_TO_TICKS(20)) != pdTRUE) {
    server.send(503, "application/json", "{\"error\":\"busy\"}");
    return;
  }
  const uint32_t now = millis();
  const unsigned next = liveNext;
  unsigned count = liveCount;
  xSemaphoreGive(xMutex);

  const bool incremental = cursor > 0 && uint32_t(cursor) <= now &&
      now - uint32_t(cursor) <= liveWindowMs;
  if (incremental) {
    const unsigned possibleNew = (now - uint32_t(cursor)) / liveIntervalMs + 1;
    count = min(count, possibleNew);
  }
  const unsigned first = (next + liveCapacity - count) % liveCapacity;
  char chunk[1024];
  size_t used = snprintf(chunk, sizeof(chunk), "{\"boot\":\"%s\",\"uptime_ms\":%lu,\"samples\":[",
                        boot, (unsigned long)now);
  bool comma = false;
  server.sendHeader("Cache-Control", "no-store");
  server.setContentLength(CONTENT_LENGTH_UNKNOWN);
  server.send(200, "application/json", "");

  for (unsigned i = 0; i < count; ++i) {
    if (xSemaphoreTake(xMutex, pdMS_TO_TICKS(20)) != pdTRUE) {
      server.client().stop();
      return;
    }
    const LiveSample sample = liveHistory[(first + i) % liveCapacity];
    xSemaphoreGive(xMutex);
    // A slot overwritten after the snapshot has a future uptime and is also skipped.
    if (now - sample.uptimeMs > liveWindowMs ||
        (incremental && sample.uptimeMs <= uint32_t(cursor))) continue;

    const int readings[] = {sample.aqi, sample.pm25, sample.pm1, sample.pm10,
        sample.co2, sample.tvoc, sample.temperature10, sample.humidity10};
    constexpr uint8_t masks[] = {SupabaseSync::Pms, SupabaseSync::Pms, SupabaseSync::Pms,
        SupabaseSync::Pms, SupabaseSync::Scd | SupabaseSync::EstimatedCo2,
        SupabaseSync::Ccs, SupabaseSync::Environment, SupabaseSync::Environment};
    char values[8][8];
    for (unsigned metric = 0; metric < 8; ++metric) {
      if (sample.flags & masks[metric]) snprintf(values[metric], sizeof(values[metric]), "%d", readings[metric]);
      else strcpy(values[metric], "null");
    }
    char row[96];
    const size_t length = snprintf(row, sizeof(row), "%s[%lu,%s,%s,%s,%s,%s,%s,%s,%s]",
        comma ? "," : "", (unsigned long)sample.uptimeMs, values[0], values[1], values[2],
        values[3], values[4], values[5], values[6], values[7]);
    if (length >= sizeof(row)) {
      server.client().stop();
      return;
    }
    if (used + length > sizeof(chunk)) {
      if (!server.client().connected()) return;
      server.sendContent(chunk, used);
      used = 0;
      delay(1);
    }
    memcpy(chunk + used, row, length);
    used += length;
    comma = true;
  }
  server.sendContent(chunk, used);
  server.sendContent("]}");
  server.sendContent("");
}

unsigned long bootTime = 0;
unsigned long lastButtonChange = 0; bool lastButtonState = HIGH; bool stableButtonState = HIGH; unsigned long pressStart = 0; bool buttonHolding = false;

bool isOtaRunning() {
  if (xMutex == NULL) return shared.sh_otaRunning;
  bool running = shared.sh_otaRunning;
  if (xSemaphoreTake(xMutex, pdMS_TO_TICKS(10)) == pdTRUE) {
    running = shared.sh_otaRunning;
    xSemaphoreGive(xMutex);
  }
  return running;
}

void setOtaRunning(bool running) {
  if (xMutex != NULL && xSemaphoreTake(xMutex, pdMS_TO_TICKS(10)) == pdTRUE) {
    shared.sh_otaRunning = running;
    xSemaphoreGive(xMutex);
  } else {
    shared.sh_otaRunning = running;
  }
}

// Public-data fallback. This is an estimate, never a direct SCD4x measurement.
// It combines CCS811 eCO2/TVOC with temperature, humidity and particulate
// matter to keep the dashboard usable while the SCD4x is unavailable.


// ====================== CÁC HÀM TRỢ GIÚP ĐỒ HỌA MÀN HÌNH VÀ TÍNH TOÁN ======================
void drawStringCenter(const char* text, int x_box, int y_baseline, int w_box) {
  int16_t x1, y1; uint16_t w, h;
  tft->getTextBounds(text, 0, 0, &x1, &y1, &w, &h);
  tft->setCursor(x_box + (w_box - w) / 2, y_baseline); tft->print(text);
}

uint16_t getAQIColor(int val) {
  if (val <= 50)  return 0x07E0;  if (val <= 100) return 0xFFE0;
  if (val <= 150) return 0xFBE0;  if (val <= 200) return 0xF800; 
  if (val <= 300) return 0x89ED;  return 0x7804;
}

enum class BuzzerState : uint8_t { Error, WaitingSensor, Idle, Alarm, Test, Paused };
static std::atomic<BuzzerState> buzzerState{BuzzerState::Error};

static const char* buzzerStateName() {
  switch (buzzerState.load()) {
    case BuzzerState::WaitingSensor: return "waiting_sensor";
    case BuzzerState::Idle: return "idle";
    case BuzzerState::Alarm: return "alarm";
    case BuzzerState::Test: return "test";
    case BuzzerState::Paused: return "paused";
    default: return "output_error";
  }
}

static bool setBuzzer(bool sounding) {
  static bool outputOn = false;
  if (sounding == outputOn) return true;
#if BUZZER_PASSIVE
  // Inverted output leaves the MH-FMD input HIGH at zero duty.
  if (!ledcWrite(BUZZER_PIN, sounding ? 128 : 0)) return false;
#else
  digitalWrite(BUZZER_PIN, (sounding != BUZZER_ACTIVE_LOW) ? HIGH : LOW);
#endif
  outputOn = sounding;
  return true;
}

static bool setupBuzzer() {
  const uint8_t idleLevel = BUZZER_ACTIVE_LOW ? HIGH : LOW;
  pinMode(BUZZER_PIN, OUTPUT);
  digitalWrite(BUZZER_PIN, idleLevel);
#if BUZZER_PASSIVE
  if (!ledcAttach(BUZZER_PIN, BUZZER_FREQUENCY_HZ, 8)) return false;
  if (!ledcOutputInvert(BUZZER_PIN, BUZZER_ACTIVE_LOW) || !ledcWrite(BUZZER_PIN, 0)) {
    ledcDetach(BUZZER_PIN);
    pinMode(BUZZER_PIN, OUTPUT);
    digitalWrite(BUZZER_PIN, idleLevel);
    return false;
  }
#endif
  return true;
}

static void TaskBuzzer(void*) {
  constexpr uint32_t beepMs = 300;
  constexpr uint32_t repeatMs = 13000;
  constexpr uint32_t sensorTimeoutMs = 15000;
  uint32_t cycleStart = 0, testStart = 0, lastReading = 0;
  int co2 = 0;
  bool sensorOk = false, otaRunning = false, testing = false, alarming = false;
  Serial.printf("[Buzzer] GPIO%d ready, CO2 > %d ppm. Send b to test.\n",
                BUZZER_PIN, BUZZER_CO2_THRESHOLD_PPM);
  while (true) {
    if (xSemaphoreTake(xMutex, pdMS_TO_TICKS(10)) == pdTRUE) {
      co2 = shared.sh_co2;
      sensorOk = shared.sh_scdStatus;
      lastReading = shared.lastScdSuccessMs;
      otaRunning = shared.sh_otaRunning;
      xSemaphoreGive(xMutex);
    }
    const uint32_t now = millis();
    const bool fresh = sensorOk && now - lastReading <= sensorTimeoutMs;
    const int command = Serial.read();
    if (!otaRunning && (command == 'b' || command == 'B')) {
      testStart = now;
      testing = true;
      Serial.println("[Buzzer] Manual test");
    }
    if (otaRunning || (testing && now - testStart >= beepMs)) testing = false;

    const bool critical = !otaRunning && fresh && co2 > BUZZER_CO2_THRESHOLD_PPM;
    if (critical && !alarming) {
      cycleStart = now;
      Serial.printf("[Buzzer] CO2 alarm: %d ppm\n", co2);
    }
    alarming = critical;
    const uint32_t phase = (now - cycleStart) % repeatMs;
    const bool sound = testing || (critical && phase < 5 * beepMs && (phase / beepMs) % 2 == 0);
    BuzzerState state = BuzzerState::WaitingSensor;
    if (otaRunning) state = BuzzerState::Paused;
    else if (testing) state = BuzzerState::Test;
    else if (critical) state = BuzzerState::Alarm;
    else if (fresh) state = BuzzerState::Idle;
    if (!setBuzzer(sound)) {
      if (buzzerState.load() != BuzzerState::Error) Serial.println("[Buzzer] Output write failed");
      state = BuzzerState::Error;
    }
    buzzerState.store(state);
    vTaskDelay(pdMS_TO_TICKS(20));
  }
}

bool readPMS() {
  if (Serial2.available() < 32) return false;
  if (Serial2.peek() != 0x42) { Serial2.read(); return false; }
  uint8_t frame[32];
  if (Serial2.read() != 0x42) return false; if (Serial2.read() != 0x4D) return false;
  frame[0] = 0x42; frame[1] = 0x4D;
  if (Serial2.readBytes(&frame[2], 30) != 30) return false;
  uint16_t sum = 0;
  for (int i = 0; i < 30; i++) sum += frame[i];
  uint16_t checksum = ((uint16_t)frame[30] << 8) | frame[31];
  if (sum != checksum) return false;
  memcpy(pmsBuffer, frame, 32); return true;
}

// ====================== US EPA AQI (PM2.5 ONLY) ======================



// Two columns, three rows. The default bitmap font uses six pixels per character.
static const char* const lcdLabels[] = {"CO2", "PM2.5", "TVOC", "AQI", "Nhiet do", "Do am"};
static const char* const lcdUnits[] = {"ppm", "ug/m3", "ppb", "", "C", "%RH"};
static char lcdLastValue[6][16] = {};
static int lcdLastHeader = -1;

void drawInterfaceStatic() {
  tft->setFont();
  tft->setTextWrap(false);
  tft->fillScreen(0xEFBF);
  tft->fillRect(0, 0, 240, 29, 0x1249);
  tft->setTextColor(0xFFFF);
  tft->setTextSize(2);
  tft->setCursor(8, 7);
  tft->print("AirGuard");
  for (int i = 0; i < 6; ++i) {
    int x = 4 + (i % 2) * 118;
    int y = 33 + (i / 2) * 69;
    tft->fillRoundRect(x, y, 114, 63, 6, 0xFFFF);
    tft->fillRect(x + 6, y + 7, 3, 11, 0x04F4);
    tft->setTextColor(0x222A);
    tft->setTextSize(1);
    tft->setCursor(x + 13, y + 9);
    tft->print(lcdLabels[i]);
    tft->setCursor(x + 8, y + 50);
    if (i == 4) {
      tft->drawCircle(x + 10, y + 51, 2, 0x222A);
      tft->setCursor(x + 15, y + 50);
    }
    tft->print(lcdUnits[i]);
  }
  memset(lcdLastValue, 0, sizeof(lcdLastValue));
  lcdLastHeader = -1;
}

void drawLcdReading(int i, const char* value) {
  if (strcmp(value, lcdLastValue[i]) == 0) return;
  snprintf(lcdLastValue[i], sizeof(lcdLastValue[i]), "%s", value);
  int x = 12 + (i % 2) * 118;
  int y = 56 + (i / 2) * 69;
  tft->fillRect(x, y, 100, 25, 0xFFFF);
  tft->setTextColor(0x1249);
  tft->setTextSize(strlen(value) <= 5 ? 3 : 2);
  tft->setCursor(x, y);
  tft->print(value);
}

void updateTFTValues(int local_aqi, int local_tvoc, int local_co2, float local_pm25, 
                     float local_temp, float local_hum, bool local_push, bool local_wifi,
                     bool pmsOk, bool scdOk, bool envOk, bool ccsOk, bool co2Estimated,
                     bool localPortalRunning, float deltaSec, bool mustRedraw) {
  if (mustRedraw) drawInterfaceStatic();
  int header = (isOtaRunning() ? 8 : 0) | (localPortalRunning ? 4 : 0) |
               (local_wifi ? 2 : 0) | (local_push ? 1 : 0);
  if (header != lcdLastHeader) {
    tft->fillRect(118, 0, 122, 29, 0x1249);
    tft->setTextSize(1);
    tft->setTextColor(0xFFFF);
    tft->setCursor(121, 10);
    if (header & 8) tft->print("OTA UPDATE");
    else if (localPortalRunning) tft->print("WIFI CONFIG");
    else {
      tft->print(local_wifi ? "WiFi ON" : "WiFi OFF");
      if (local_push) tft->print(" | LOG OK");
    }
    lcdLastHeader = header;
  }
  static bool lastDemo = false;
  bool demo = co2Estimated && !scdOk;
  if (demo || lastDemo) {
    if (demo != lastDemo || mustRedraw || lcdLastValue[0][0] == 0) {
      tft->fillRect(60, 40, 50, 12, 0xFFFF);
      tft->setTextSize(1);
      tft->setTextColor(0xA300);
      tft->setCursor(74, 42);
      if (demo) tft->print("DEMO");
    }
  }
  lastDemo = demo;
  static uint32_t lastPaint = 0;
  if (lcdLastValue[0][0] && millis() - lastPaint < 250) return;
  lastPaint = millis();
  float values[] = {(float)local_co2, local_pm25, (float)local_tvoc, (float)local_aqi, local_temp, local_hum};
  bool valid[] = {scdOk || demo, pmsOk, ccsOk, pmsOk, envOk, envOk};
  for (int i = 0; i < 6; ++i) {
    char value[16] = "--";
    if (valid[i] && isfinite(values[i]))
      snprintf(value, sizeof(value), i >= 4 ? "%.1f" : "%.0f", values[i]);
    drawLcdReading(i, value);
  }
}

void saveWifiCallback(){
    String newRoom = custom_room.getValue();
    if (newRoom.length() > 0) {  prefs.putString("room_id", newRoom); newRoom.toCharArray(roomId, sizeof(roomId));
    }
    String newRoomName = custom_room_name.getValue();
    if (newRoomName.length() > 0){  prefs.putString( "room_name", newRoomName); newRoomName.toCharArray( roomName, sizeof(roomName));
    }
    tft->fillRect(45,1,150,116,0x0400);
    drawStringCenter(portalCloudSaved ? "SAVED" : "CLOUD CONFIG ERROR",45,45,150);
    delay(1500);
    ESP.restart();
}

void onOTAStart() {
  SupabaseSync::setOtaActive(true);
  setOtaRunning(true);
}
void onOTAEnd(bool success) {
  setOtaRunning(false);
  if (!success) SupabaseSync::setOtaActive(false);
}

// ====================== PORTAL CONFIG TASK (ĐƯỢC GỌI KHI NHẤN GIỮ NÚT) ======================
void PortalTask(void *pvParameters) {
  SupabaseSync::setPortalActive(true);
  if (xSemaphoreTake(xMutex, portMAX_DELAY) == pdTRUE) { 
    shared.sh_portalRunning = true; 
    xSemaphoreGive(xMutex); 
  }

  // Tắt hoàn toàn Web Server nội bộ để giải phóng bộ nhớ và tránh lỗi tranh chấp cổng mạng (Port 80)
  server.stop(); 
  isServerRunning = false;
  WiFi.mode(WIFI_AP_STA);
  
  // Kích hoạt chế độ giao diện tối hệ thống cho TẤT CẢ các trang con (/wifi, /info)
  wm.setDarkMode(true);
  wm.setClass("invert"); 

  // Cấu hình các tham số cơ bản cho WiFiManager
  wm.setSaveConfigCallback(saveWifiCallback); 
  wm.setSaveParamsCallback([] { portalCloudSaved = SupabaseSync::savePortalSettings(); });
  wm.setConfigPortalTimeout(90); 
  wm.setConnectTimeout(20); 
  wm.setBreakAfterConfig(true); 
  wm.setShowInfoErase(false); 
  wm.setShowInfoUpdate(false); 
  
  // Cấu hình Menu: Giữ cấu hình (wifi), thông tin (info), thoát (exit). Bỏ hoàn toàn Update.
    const char* menu[] = {"wifi", "info", "update", "exit"};
  wm.setMenu(menu, 4);

  // Ép CSS bao phủ toàn cục - Giữ nguyên vạch sóng chuẩn vị trí bên phải
  wm.setCustomHeadElement(R"rawliteral(
<style>
body, body.invert{background:#18191A!important;color:#E4E6EB!important;font-family:sans-serif!important;}
.wrap, body.invert .wrap{background:#242526!important;max-width:420px!important;padding:35px 25px!important;border-radius:16px!important;box-shadow:0 12px 40px rgba(0,0,0,.5)!important;border:none!important;}

/* Triệt tiêu hoàn toàn các ô nền đen tương phản */
body.invert div, body.invert p, body.invert label, body.invert h1, body.invert h3, body.invert a {
  background: transparent !important;
  background-color: transparent !important;
  color:#E4E6EB!important;
}

/* Định dạng cụm tiêu đề chính của trạm giám sát IAQ SYSTEM */
h1{font-size:0!important;padding:0!important;margin:0 0 25px 0!important;text-align:center!important;}
h1::before{content:'IAQ-EDU MONITOR'!important;display:block!important;color:#F5F6F7!important;font-size:24px!important;font-weight:700!important;letter-spacing:1px!important;line-height:1.2!important;}
h1::after{content:'Hệ thống giám sát chất lượng không khí'!important;display:block!important;color:#90949C!important;font-size:13px!important;font-weight:normal!important;margin-top:6px!important;}
h3{display:none!important;}

/* ===== WIFI LIST ===== */

.wrap > div > div{
    display:flex !important;
    align-items:center !important;
}

.wrap div[role='img']{
    order:1 !important;
    width:24px !important;
    margin-right:12px !important;
    position:static !important;
}

.wrap a[href^='#p']{
    order:2 !important;
    flex:1 !important;
}

.wrap div.h{
    order:3 !important;
    width:50px !important;
    text-align:right !important;
    position:static !important;
}

/* Định dạng hộp thông tin phòng hiện tại */
.room-box{background:#1D1E1F!important;padding:14px!important;border-radius:10px!important;margin-top:15px!important;margin-bottom:20px!important;text-align:left!important;font-size:14px!important;border-bottom:1px solid #3A3B3C!important;line-height:1.6!important;}
.room-box b{color:#10B981!important;float:right!important;}

/* Định dạng hệ thống nút bấm hành động (Save, Info, Exit) */
button, input[type='submit'], .wrap a:not([href^='#p']) {
  display:block!important;width:100%!important;background:transparent!important;color:#10B981!important;border:1px solid #10B981!important;padding:12px 0!important;border-radius:10px!important;font-weight:600!important;text-decoration:none!important;text-align:center!important;margin-bottom:10px!important;box-sizing:border-box!important;
}
button:hover, input[type='submit']:hover, .wrap a:not([href^='#p']):hover{
  background:#10B981!important;color:#18191A!important;box-shadow:0 8px 20px rgba(16,185,129,0.2)!important;
}

/* Kiểu dáng các ô TextBox nhập liệu form tiêu chuẩn */
body.invert input[type='text'], body.invert input[type='password'], select{
  background:#1D1E1F!important;border:1px solid #3A3B3C!important;border-radius:8px!important;padding:12px!important;color:#E4E6EB!important;width:100%!important;box-sizing:border-box!important;margin-top:5px!important;margin-bottom:12px!important;
}
input:focus, select:focus{border-color:#10B981!important;outline:none!important;}
.msg{color:#90949C!important;font-size:13px!important;text-align:center!important;}
</style>
)rawliteral");

  // 1. Chỉ chèn hộp thông tin hiển thị trạng thái phòng hiện tại vào BODY trang web
  const auto escapeHtml = [](String value) {
    value.replace("&", "&amp;");
    value.replace("<", "&lt;");
    value.replace(">", "&gt;");
    value.replace("'", "&#39;");
    value.replace("\"", "&quot;");
    return value;
  };
  const String htmlContent = "<div class='room-box'>Mã phòng hiện tại: <b>" + escapeHtml(roomId) +
    "</b><br>Tên phòng hiện tại: <b>" + escapeHtml(roomName) + "</b></div>";
  strlcpy(portalRoomHtml, htmlContent.c_str(), sizeof(portalRoomHtml));
  custom_room.setValue(strcmp(sampleRoomCode, "default") == 0 ||
                       strpbrk(roomId, "&<>\"'{}") ? "" : roomId, 5);
  custom_room_name.setValue(strpbrk(roomName, "&<>\"'{}") ? "" : roomName, 50);
  SupabaseSync::preparePortal();
  portalCloudSaved = true;

  yield(); 
  delay(200);
 
  // Khởi chạy cổng cấu hình an toàn chặn luồng
  wm.startConfigPortal("IAQ-SETUP", "admin123");
  
  // Khi thoát khỏi Config Portal
  if(xSemaphoreTake(xMutex, portMAX_DELAY) == pdTRUE){
    shared.sh_portalRunning = false;
    shared.sh_mustRedraw = true; 
    xSemaphoreGive(xMutex);
  }
  
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP(localApSsid, localApPassword);
  WiFi.begin();
  SupabaseSync::setPortalActive(false);
  if(xTaskTFTHandle){ xTaskNotifyGive(xTaskTFTHandle); } 
  portalTaskHandle = NULL; 
  vTaskDelete(NULL);           
}

static void pollResetButton(bool otaRunning) {
  constexpr uint32_t debounceMs = 40;
  static bool lastPressed = true;
  static bool armed = false;
  static uint32_t changedAt = 0;

  const bool pressed = digitalRead(RESET_BUTTON) == LOW;
  const uint32_t now = millis();
  if (pressed != lastPressed) {
    lastPressed = pressed;
    changedAt = now;
  }
  if (now - changedAt < debounceMs) return;

  // Require a stable release before accepting another press, including at boot.
  if (!pressed) {
    armed = true;
  } else if (armed) {
    armed = false;
    if (!otaRunning) ESP.restart();
  }
}

// ====================== TASK ĐỌC CẢM BIẾN (CORE 1) ======================
void TaskSensors(void *pvParameters) {
  unsigned long lastScdRead = 0; unsigned long lastCcsRead = 0; unsigned long lastPmsPacketTime = 0;
  unsigned long lastScdSuccess = 0; unsigned long lastEnvSuccess = 0;
  uint8_t scdReadFailureStreak = 0;
  while(1) {
    const bool otaRunning = isOtaRunning();
    pollResetButton(otaRunning);
    if (otaRunning) { vTaskDelay(pdMS_TO_TICKS(500)); continue; }
    bool hasNewData = false; unsigned long currentMillis = millis();
    if (!scdHardwareReady &&
        currentMillis - lastScdInitAttemptMs >= scdInitRetryIntervalMs) {
      Serial.println("[SCD41] Retrying initialization...");
      scdHardwareReady = startScd41();
      scdReadFailureStreak = 0;
    }

    if (readPMS()) {
      lastPmsPacketTime = currentMillis;
      if (xSemaphoreTake(xMutex, pdMS_TO_TICKS(15)) == pdTRUE) {
        shared.sh_pmsStatus = true;
        shared.lastPmsPacketMs = currentMillis;
        uint16_t pm1_raw  = ((uint16_t)pmsBuffer[10] << 8) | pmsBuffer[11];
        uint16_t pm25_raw = ((uint16_t)pmsBuffer[12] << 8) | pmsBuffer[13];
        uint16_t pm10_raw = ((uint16_t)pmsBuffer[14] << 8) | pmsBuffer[15];
        float pm1Med = pm1Median.update(pm1_raw); float pm25Med = pm25Median.update(pm25_raw); float pm10Med = pm10Median.update(pm10_raw);
        shared.sh_pm1   = (int)pm1EMA.update(pm1Med); shared.sh_pm25  = (int)pm25EMA.update(pm25Med); shared.sh_pm10  = (int)pm10EMA.update(pm10Med);  
        shared.sh_aqi = calcAQI_PM25_US(shared.sh_pm25);
        xSemaphoreGive(xMutex); hasNewData = true;
      }
    }

    if (currentMillis - lastPmsPacketTime > 3500) {
      if (xSemaphoreTake(xMutex, pdMS_TO_TICKS(10)) == pdTRUE) { if(shared.sh_pmsStatus) { shared.sh_pmsStatus = false; hasNewData = true; } xSemaphoreGive(xMutex); }
    }

    if (currentMillis - lastCcsRead >= 1000) {
      lastCcsRead = currentMillis; int local_tvoc = 0; int local_eco2 = 0; bool current_ccs_status = false; float env_t = 25.0; float env_h = 50.0;
      bool envAvailableForCcs = false;
      if (xSemaphoreTake(xMutex, pdMS_TO_TICKS(10)) == pdTRUE) {
        envAvailableForCcs = shared.sh_envStatus;
        if (envAvailableForCcs) { env_t = shared.sh_temp; env_h = shared.sh_hum; }
        xSemaphoreGive(xMutex);
      }
      if (ccsHardwareReady && ccs.available()) {
        // Chỉ bù nhiệt độ/độ ẩm khi SCD41 đã có giá trị hợp lệ.
        if (envAvailableForCcs && isfinite(env_t) && isfinite(env_h) &&
            env_t > -10 && env_t < 60 && env_h >= 0 && env_h <= 100) {
          ccs.setEnvironmentalData(env_h, env_t);
        }
        if (!ccs.readData()) {
          float tvocMed = tvocMedian.update(ccs.getTVOC()); float eco2Med = eco2Median.update(ccs.geteCO2());
          local_tvoc = (int)tvocEMA.update(tvocMed); local_eco2 = (int)eco2EMA.update(eco2Med); current_ccs_status = true;
        }
      }
      if (xSemaphoreTake(xMutex, pdMS_TO_TICKS(15)) == pdTRUE) {
        shared.sh_ccsStatus = current_ccs_status; if (current_ccs_status) { shared.sh_tvoc = local_tvoc; shared.sh_eco2 = local_eco2; shared.lastCcsSuccessMs = currentMillis; }
        xSemaphoreGive(xMutex); hasNewData = true;
      }
    }

    if (currentMillis - lastScdRead >= 5000) {
      lastScdRead = currentMillis; uint16_t co2 = 0; float temperature = 0; float humidity = 0;
      bool current_scd_status = false; bool current_env_status = false; bool isDataReady = false;
      float local_t = 0; float local_h = 0; int local_co2 = 0;
      if (xSemaphoreTake(xMutex, pdMS_TO_TICKS(10)) == pdTRUE) {
        local_t = shared.sh_temp; local_h = shared.sh_hum; local_co2 = shared.sh_co2;
        current_scd_status = shared.sh_scdStatus; current_env_status = shared.sh_envStatus;
        xSemaphoreGive(xMutex);
      }
      uint16_t error = 1;
      if (scdHardwareReady) {
        error = scd4x.getDataReadyStatus(isDataReady);
        if (error) reportScdError("getDataReadyStatus", error);
      }
      if (!error && isDataReady) {
        error = scd4x.readMeasurement(co2, temperature, humidity);
        if (error) reportScdError("readMeasurement", error);
        if (!error) {
          Serial.printf("[SCD41] Raw: CO2=%u ppm, T=%.2f C, RH=%.2f %%\n",
                        (unsigned)co2, temperature, humidity);
          // CO2 and environmental values are validated independently. A bad CO2
          // reading must not hide valid temperature and humidity measurements.
          bool envValid = isfinite(temperature) && isfinite(humidity) &&
            temperature >= -10.0f && temperature <= 60.0f &&
            humidity >= 0.0f && humidity <= 100.0f;
          if (envValid) {
            // Không trừ cứng 2°C khi chưa có hiệu chuẩn thực nghiệm.
            local_t = tempK.updateEstimate(temperature);
            local_h = humK.updateEstimate(humidity);
            current_env_status = true;
            lastEnvSuccess = currentMillis;
          }
          if (co2 > 350) {
            local_co2 = (int)co2EMA.update(co2);
            current_scd_status = true;
            lastScdSuccess = currentMillis;
          }
        }
      }
      if (scdHardwareReady) {
        if (error != 0) {
          if (++scdReadFailureStreak >= 3) {
            Serial.println("[SCD41] Repeated read errors; will reinitialize.");
            scdHardwareReady = false;
            scdReadFailureStreak = 0;
          }
        } else {
          scdReadFailureStreak = 0;
        }
      }
      if (currentMillis - lastScdSuccess > 15000) current_scd_status = false;
      if (currentMillis - lastEnvSuccess > 15000) current_env_status = false;
      if (xSemaphoreTake(xMutex, pdMS_TO_TICKS(15)) == pdTRUE) {
        shared.sh_scdStatus = current_scd_status;
        if (current_scd_status) shared.lastScdSuccessMs = lastScdSuccess;
        shared.sh_envStatus = current_env_status;
        shared.sh_temp = local_t;
        shared.sh_hum = local_h;
        if (current_scd_status) {
          shared.sh_co2 = local_co2;
          shared.sh_co2Estimated = false;
        } else {
          if (shared.sh_ccsStatus) {
            shared.sh_co2 = estimateCo2Fallback(
              shared.sh_eco2, shared.sh_tvoc,
              shared.sh_temp, shared.sh_hum,
              shared.sh_pm25, shared.sh_co2
            );
            shared.sh_co2Estimated = true;
          } else {
            shared.sh_co2Estimated = false; // Không giả lập khi CCS811 mất dữ liệu
          }
        }
        xSemaphoreGive(xMutex);
        hasNewData = true;
      }
      if (!current_scd_status) { digitalWrite(ERROR_LED, HIGH); vTaskDelay(pdMS_TO_TICKS(50)); digitalWrite(ERROR_LED, LOW); }
    }
    recordLiveSample();
    if (hasNewData && (xTaskTFTHandle != NULL)) { xTaskNotifyGive(xTaskTFTHandle); }
    vTaskDelay(pdMS_TO_TICKS(20));
  }
}

// ====================== TASK MẠNG & ĐỒ HỌA + CUSTOM OTA UI (CORE 0) ======================
void TaskNetworkAndTFT(void *pvParameters) {
  unsigned long lastReconnectAttempt = 0;
  unsigned long lastHistorySave = 0;
  unsigned long lastUiRefreshTime = millis();
  bool isFirstConnectDone = false;
  bool autoPortalRequested = false;
  
  // Khởi tạo các Router định tuyến tĩnh cho Server Web tĩnh một lần duy nhất
  server.on("/", [&]() {
      server.sendHeader("Content-Encoding", "gzip");
      server.sendHeader("Cache-Control", "no-cache");
      server.send_P(200, "text/html; charset=utf-8", (const char*)INDEX_HTML_GZ, INDEX_HTML_GZ_LEN);
  });

  server.on("/api/status", HTTP_GET, [&]() {
      int localAqi = 0, localPm1 = 0, localTvoc = 0, localEco2 = 0, localCo2 = 0;
      float localTemp = 0, localHum = 0, localPm25 = 0, localPm10 = 0;
      bool pmsOk = false, scdOk = false, envOk = false, ccsOk = false, co2Estimated = false;
      uint32_t lastPmsMs = 0, lastScdMs = 0, lastCcsMs = 0;

      if (xSemaphoreTake(xMutex, pdMS_TO_TICKS(20)) == pdTRUE) {
        localAqi = shared.sh_aqi; localPm1 = shared.sh_pm1;
        localTvoc = shared.sh_tvoc; localEco2 = shared.sh_eco2;
        localCo2 = shared.sh_co2; localTemp = shared.sh_temp;
        localHum = shared.sh_hum; localPm25 = shared.sh_pm25;
        localPm10 = shared.sh_pm10; pmsOk = shared.sh_pmsStatus;
        scdOk = shared.sh_scdStatus; envOk = shared.sh_envStatus; ccsOk = shared.sh_ccsStatus;
        co2Estimated = shared.sh_co2Estimated;
        lastPmsMs = shared.lastPmsPacketMs;
        lastScdMs = shared.lastScdSuccessMs;
        lastCcsMs = shared.lastCcsSuccessMs;
        xSemaphoreGive(xMutex);
      } else {
        server.send(503, "application/json", "{\"error\":\"busy\"}");
        return;
      }

      uint32_t nowMs = millis();
      char aqiJson[12], pm1Json[12], pm25Json[12], pm10Json[12];
      char tempJson[16], humJson[16], co2Json[12], eco2Json[12], tvocJson[12];
      char pmsAgeJson[16], scdAgeJson[16], ccsAgeJson[16];
      char safeRoomId[16];
      char safeRoomName[104];
      SupabaseSync::copyJsonString(safeRoomId, sizeof(safeRoomId), roomId);
      SupabaseSync::copyJsonString(safeRoomName, sizeof(safeRoomName), roomName);
      if (pmsOk) {
        snprintf(aqiJson, sizeof(aqiJson), "%d", localAqi);
        snprintf(pm1Json, sizeof(pm1Json), "%d", localPm1);
        snprintf(pm25Json, sizeof(pm25Json), "%d", (int)round(localPm25));
        snprintf(pm10Json, sizeof(pm10Json), "%d", (int)round(localPm10));
      } else {
        strcpy(aqiJson, "null"); strcpy(pm1Json, "null");
        strcpy(pm25Json, "null"); strcpy(pm10Json, "null");
      }
      if (envOk) {
        snprintf(tempJson, sizeof(tempJson), "%.1f", localTemp);
        snprintf(humJson, sizeof(humJson), "%.1f", localHum);
      } else {
        strcpy(tempJson, "null"); strcpy(humJson, "null");
      }
      if (scdOk || co2Estimated) snprintf(co2Json, sizeof(co2Json), "%d", localCo2);
      else strcpy(co2Json, "null");
      if (ccsOk) {
        snprintf(eco2Json, sizeof(eco2Json), "%d", localEco2);
        snprintf(tvocJson, sizeof(tvocJson), "%d", localTvoc);
      } else {
        strcpy(eco2Json, "null"); strcpy(tvocJson, "null");
      }
      if (lastPmsMs) snprintf(pmsAgeJson, sizeof(pmsAgeJson), "%lu", (unsigned long)(nowMs - lastPmsMs)); else strcpy(pmsAgeJson, "null");
      if (lastScdMs) snprintf(scdAgeJson, sizeof(scdAgeJson), "%lu", (unsigned long)(nowMs - lastScdMs)); else strcpy(scdAgeJson, "null");
      if (lastCcsMs) snprintf(ccsAgeJson, sizeof(ccsAgeJson), "%lu", (unsigned long)(nowMs - lastCcsMs)); else strcpy(ccsAgeJson, "null");

      char response[1024];
      int responseLength = snprintf(
        response, sizeof(response),
        "{\"room_id\":\"%s\",\"room_name\":\"%s\",\"quality\":\"%s\",\"storage\":\"local\",\"aqi\":%s,\"pm1\":%s,\"pm2_5\":%s,\"pm10\":%s,\"temperature\":%s,\"humidity\":%s,\"co2\":%s,\"co2_source\":\"%s\",\"eco2\":%s,\"tvoc\":%s,\"sensors\":{\"pms\":%s,\"scd\":%s,\"environment\":%s,\"ccs\":%s},\"uptime_s\":%lu,\"age_ms\":{\"pms\":%s,\"scd\":%s,\"ccs\":%s}}",
        safeRoomId, safeRoomName, getQualityLabel(localAqi, pmsOk),
        aqiJson, pm1Json, pm25Json, pm10Json,
        tempJson, humJson, co2Json,
        scdOk ? "sensor" : (co2Estimated ? "estimated" : "unavailable"),
        eco2Json, tvocJson,
        pmsOk ? "true" : "false", scdOk ? "true" : "false",
        envOk ? "true" : "false", ccsOk ? "true" : "false",
        (unsigned long)(nowMs / 1000UL), pmsAgeJson, scdAgeJson, ccsAgeJson
      );
      if (responseLength < 0 || (size_t)responseLength >= sizeof(response)) {
        server.send(500, "application/json", "{\"error\":\"overflow\"}");
        return;
      }
      String json(response);
      json.remove(json.length() - 1);
      json += ",\"buzzer\":{\"state\":\"" + String(buzzerStateName()) +
              "\",\"threshold_ppm\":" + String(BUZZER_CO2_THRESHOLD_PPM) + "}";
      json += ",\"cloud\":" + SupabaseSync::statusJson() + "}";
      server.send(200, "application/json; charset=utf-8", json);
  });

  server.on("/api/info", HTTP_GET, [&]() {
      bool staConnected = WiFi.status() == WL_CONNECTED;
      String staIp = staConnected ? WiFi.localIP().toString() : String("0.0.0.0");
      String rssiJson = staConnected ? String(WiFi.RSSI()) : String("null");
      IPAddress apIp = WiFi.softAPIP();
      char safeId[2 * sizeof(roomId)], safeCode[2 * sizeof(sampleRoomCode)], safeName[2 * sizeof(sampleRoomName)];
      SupabaseSync::copyJsonString(safeId, sizeof(safeId), roomId);
      SupabaseSync::copyJsonString(safeCode, sizeof(safeCode), sampleRoomCode);
      SupabaseSync::copyJsonString(safeName, sizeof(safeName), sampleRoomName);
      String json = "{\"device\":\"iaq-" + String(safeId) + "\",\"firmware\":\"" FIRMWARE_VERSION "\",\"sta\":{\"connected\":" + String(staConnected ? "true" : "false") + ",\"ip\":\"" + staIp + "\",\"rssi\":" + rssiJson + "},\"ap\":{\"ssid\":\"" + String(localApSsid) + "\",\"ip\":\"" + apIp.toString() + "\"},\"heap_free\":" + String(ESP.getFreeHeap()) + ",\"history\":{\"count\":" + String(historyHeader.count) + ",\"capacity\":" + String(historyCapacity) + "}}";
      json.remove(json.length() - 1);
      json += ",\"room_code\":\"" + String(safeCode) + "\",\"room_name\":\"" + safeName +
              "\",\"cloud\":" + SupabaseSync::statusJson(true) + "}";
      server.send(200, "application/json; charset=utf-8", json);
  });

  server.on("/api/trends", HTTP_GET, [&]() {
      const String metric = server.arg("metric");
      const String roomIdArg = server.arg("room_id");
      const String bucket = server.arg("bucket");
      const String fromArg = server.arg("from");
      const String toArg = server.arg("to");
      const auto parseEpoch = [](const String& text, uint32_t& value) {
        if (text.isEmpty() || text.length() > 10) return false;
        uint64_t parsed = 0;
        for (size_t i = 0; i < text.length(); ++i) {
          const char c = text[i];
          if (c < '0' || c > '9') return false;
          parsed = parsed * 10 + (c - '0');
          if (parsed > UINT32_MAX) return false;
        }
        value = static_cast<uint32_t>(parsed);
        return value != 0;
      };
      uint32_t fromEpoch = 0, toEpoch = 0;
      if (!parseEpoch(fromArg, fromEpoch) || !parseEpoch(toArg, toEpoch)) {
        server.send(400, "application/json", "{\"error\":\"invalid_range\"}");
        return;
      }
      String response;
      int upstreamStatus = 503;
      if (SupabaseSync::fetchTrendData(metric.c_str(), roomIdArg.c_str(), fromEpoch,
                                      toEpoch, bucket.c_str(), response, upstreamStatus)) {
        server.send(200, "application/json; charset=utf-8", response);
        return;
      }
      if (!response.isEmpty() && upstreamStatus >= 400 && upstreamStatus <= 599) {
        server.send(upstreamStatus, "application/json; charset=utf-8", response);
      } else if (upstreamStatus == 503 && !SupabaseSync::trendsConfigured()) {
        server.send(503, "application/json", "{\"error\":\"not_configured\"}");
      } else if (upstreamStatus == 503) {
        server.send(503, "application/json", "{\"error\":\"upstream_offline\"}");
      } else {
        server.send(upstreamStatus >= 400 ? upstreamStatus : 502, "application/json",
                    "{\"error\":\"trend_query_failed\"}");
      }
  });

  server.on("/api/history", HTTP_GET, [&]() {
      if (!historyStorageReady) {
        server.send(503, "application/json", "{\"error\":\"storage_unavailable\"}");
        return;
      }

      int requestedLimit = server.hasArg("limit") ? server.arg("limit").toInt() : 120;
      uint32_t limit = (uint32_t)constrain(requestedLimit, 1, 240);
      File file = LittleFS.open(historyFilePath, FILE_READ);
      if (!file) {
        server.send(503, "application/json", "{\"error\":\"storage_unavailable\"}");
        return;
      }

      uint32_t amount = min(historyHeader.count, limit);
      uint32_t firstIndex = historyHeader.count == historyCapacity
        ? (historyHeader.nextIndex + historyCapacity - amount) % historyCapacity
        : historyHeader.count - amount;

      server.setContentLength(CONTENT_LENGTH_UNKNOWN);
      server.send(200, "application/json; charset=utf-8", "");
      server.sendContent("[");
      for (uint32_t i = 0; i < amount; i++) {
        uint32_t index = (firstIndex + i) % historyCapacity;
        HistoryRecord record;
        size_t offset = sizeof(HistoryHeader) + index * sizeof(HistoryRecord);
        if (!file.seek(offset) || file.read((uint8_t*)&record, sizeof(record)) != sizeof(record)) break;
        if (i > 0) server.sendContent(",");
        char row[256];
        snprintf(
          row, sizeof(row),
          "{\"uptime\":%lu,\"aqi\":%d,\"pm1\":%d,\"pm2_5\":%d,\"pm10\":%d,\"temperature\":%.1f,\"humidity\":%.1f,\"co2\":%d,\"co2_source\":\"%s\",\"eco2\":%d,\"tvoc\":%d,\"sensors\":{\"pms\":%s,\"scd\":%s,\"ccs\":%s}}",
          (unsigned long)record.uptimeSeconds, record.aqi, record.pm1,
          record.pm25, record.pm10, record.temperature10 / 10.0f,
          record.humidity10 / 10.0f, record.co2,
          (record.sensorFlags & 2) ? "sensor"
            : ((record.sensorFlags & 8) ? "estimated" : "unavailable"),
          record.eco2, record.tvoc,
          (record.sensorFlags & 1) ? "true" : "false",
          (record.sensorFlags & 2) ? "true" : "false",
          (record.sensorFlags & 4) ? "true" : "false"
        );
        server.sendContent(row);
      }
      server.sendContent("]");
      file.close();
  });

  server.on("/api/export.csv", HTTP_GET, exportHistoryCsv);
  server.on("/api/live-history", HTTP_GET, sendLiveHistory);

  #ifndef IAQ_OTA_USERNAME
  #define IAQ_OTA_USERNAME ""
  #endif
  #ifndef IAQ_OTA_PASSWORD
  #define IAQ_OTA_PASSWORD ""
  #endif
  if (std::strlen(IAQ_OTA_USERNAME) > 0 && std::strlen(IAQ_OTA_PASSWORD) > 0) {
    ElegantOTA.setAuth(IAQ_OTA_USERNAME, IAQ_OTA_PASSWORD);
    ElegantOTA.begin(&server);
    ElegantOTA.onStart(onOTAStart); ElegantOTA.onEnd(onOTAEnd);
    ElegantOTA.setAutoReboot(true);
    otaEnabled = true;
  } else {
    Serial.println("[OTA] Disabled: configure credentials in config/secrets.h");
  }

  while(1) {
    bool localPortalRunning = false;
    bool localMustRedraw = false;
    bool isWifiConnectedNow = (WiFi.status() == WL_CONNECTED);

    if (xSemaphoreTake(xMutex, pdMS_TO_TICKS(10)) == pdTRUE) {
        localPortalRunning = shared.sh_portalRunning;
        localMustRedraw = shared.sh_mustRedraw;
        if (localMustRedraw) shared.sh_mustRedraw = false; 
        xSemaphoreGive(xMutex);
    }
    
    // Khởi tạo mạng ban đầu không chặn (Non-blocking)
    if (!isFirstConnectDone) {
        WiFi.mode(WIFI_AP_STA);
        const bool apStarted = WiFi.softAP(localApSsid, localApPassword);
        Serial.printf("[WiFi] AP %s %s, IP=%s\n", localApSsid,
                      apStarted ? "ready" : "failed", WiFi.softAPIP().toString().c_str());
        WiFi.begin();
        unsigned long startAttempt = millis();
        while (WiFi.status() != WL_CONNECTED && millis() - startAttempt < 4000) { vTaskDelay(pdMS_TO_TICKS(100)); }
        drawInterfaceStatic(); isFirstConnectDone = true;
    }

    // Chỉ chạy Web Server khi đã kết nối WiFi thành công và Portal KHÔNG chạy
    if (!localPortalRunning) {
        if (!isServerRunning) {
            char hostName[32]; snprintf(hostName, sizeof(hostName), "iaq-%s", roomId); 
            MDNS.begin(hostName); server.begin(); MDNS.addService("http", "tcp", 80);
            isServerRunning = true;
        }
        server.handleClient();
        if (otaEnabled) ElegantOTA.loop();
    }

    unsigned long currentUiTime = millis();
    float deltaSecUi = (currentUiTime - lastUiRefreshTime) / 1000.0;
    lastUiRefreshTime = currentUiTime; if (deltaSecUi <= 0.0) deltaSecUi = 0.05; 

    bool localAccessPointReady = WiFi.softAPIP() != IPAddress(0, 0, 0, 0);
    if (xSemaphoreTake(xMutex, pdMS_TO_TICKS(15)) == pdTRUE) {
      shared.sh_isConnected = localAccessPointReady;
      xSemaphoreGive(xMutex);
    }
    if (!isWifiConnectedNow && !localPortalRunning && (millis() - lastReconnectAttempt > 20000)) { lastReconnectAttempt = millis(); WiFi.begin(); }

    // Give a device without a wired CONFIG button a setup path when no saved
    // station network can be reached. The portal runs in its own task.
    if (millis() > 10000 && WiFi.status() != WL_CONNECTED && !localPortalRunning &&
        !autoPortalRequested && portalTaskHandle == NULL) {
      autoPortalRequested = true;
      if (xTaskCreatePinnedToCore(PortalTask, "PortalTask", 6144, NULL, 1,
                                  &portalTaskHandle, 1) != pdPASS) {
        autoPortalRequested = false;
      }
    }

    // XỬ LÝ NÚT BẤM ĐỂ VÀO PORTAL
    bool reading = digitalRead(CONFIG_BUTTON);
    if (reading != lastButtonState) { lastButtonChange = millis(); }
    if ((millis() - lastButtonChange) > 40) {
      if (reading != stableButtonState) { stableButtonState = reading; if (stableButtonState == LOW) { pressStart = millis(); buttonHolding = true; } else { buttonHolding = false; } }
    }
    lastButtonState = reading;
    if (buttonHolding) {
      if (millis() - pressStart > 5000 && !localPortalRunning) { 
        buttonHolding = false; 
        if (portalTaskHandle == NULL) { 
          xTaskCreatePinnedToCore(PortalTask, "PortalTask", 6144, NULL, 1, &portalTaskHandle, 1); 
        } 
      }
    }

    int local_aqi = 0, local_pm1 = 0, local_tvoc = 0, local_eco2 = 0, local_co2 = 0; float local_temp = 0, local_hum = 0, local_pm25 = 0, local_pm10 = 0;
    bool pmsOk = false, scdOk = false, envOk = false, ccsOk = false, co2Estimated = false;
    bool local_push = false, local_wifi = false;
    if (xSemaphoreTake(xMutex, pdMS_TO_TICKS(20)) == pdTRUE) {
      local_aqi   = shared.sh_aqi; local_pm1   = shared.sh_pm1; local_tvoc  = shared.sh_tvoc; local_eco2  = shared.sh_eco2; local_co2 = shared.sh_co2; 
      local_temp  = shared.sh_temp; local_hum   = shared.sh_hum; local_pm25  = shared.sh_pm25; local_pm10  = shared.sh_pm10;
      pmsOk       = shared.sh_pmsStatus; scdOk = shared.sh_scdStatus;
      envOk       = shared.sh_envStatus; ccsOk = shared.sh_ccsStatus;
      co2Estimated = shared.sh_co2Estimated;
      local_push  = shared.sh_isPushSuccess; local_wifi = shared.sh_isConnected;
      xSemaphoreGive(xMutex);
    }

    updateTFTValues(local_aqi, local_tvoc, local_co2, local_pm25, local_temp, local_hum, local_push, local_wifi, pmsOk, scdOk, envOk, ccsOk, co2Estimated, localPortalRunning, deltaSecUi, localMustRedraw);
    
    if ((millis() - lastHistorySave >= historyIntervalMs) &&
        !isOtaRunning() && !localPortalRunning) {
      lastHistorySave = millis();
      const auto sampleTime = SupabaseSync::captureTime(lastHistorySave / 1000UL);
      bool saved = saveHistoryRecord(
        local_aqi, local_pm1, (int)round(local_pm25), (int)round(local_pm10),
        local_temp, local_hum, local_co2, local_eco2, local_tvoc,
        pmsOk, scdOk, ccsOk,
        co2Estimated, sampleTime
      );
      const uint8_t flags = (pmsOk ? SupabaseSync::Pms : 0) | (scdOk ? SupabaseSync::Scd : 0) |
        (envOk ? SupabaseSync::Environment : 0) | (ccsOk ? SupabaseSync::Ccs : 0) |
        (co2Estimated ? SupabaseSync::EstimatedCo2 : 0);
      SupabaseSync::Measurement measurement{sampleTime, {local_aqi, local_pm1, (int32_t)round(local_pm25),
        (int32_t)round(local_pm10), (int32_t)round(local_temp * 10.0f),
        (int32_t)round(local_hum * 10.0f), local_co2, local_eco2, local_tvoc, flags}, {}, {}};
      strlcpy(measurement.roomCode, sampleRoomCode, sizeof(measurement.roomCode));
      strlcpy(measurement.roomName, sampleRoomName, sizeof(measurement.roomName));
      SupabaseSync::enqueue(measurement);
      if (xSemaphoreTake(xMutex, pdMS_TO_TICKS(15)) == pdTRUE) {
        shared.sh_isPushSuccess = saved;
        xSemaphoreGive(xMutex);
      }
    }

    if (millis() - bootTime > 86400000UL) { delay(1000); ESP.restart(); }
    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(10));
    vTaskDelay(pdMS_TO_TICKS(2));
  }
}

// ====================== SETUP THIẾT BỊ ======================
void appSetup() {
  Serial.begin(115200); Serial2.begin(9600, SERIAL_8N1, RXD2, TXD2); Serial2.setTimeout(100); Serial2.setRxBufferSize(256);
  pinMode(ERROR_LED, OUTPUT); pinMode(CONFIG_BUTTON, INPUT_PULLUP);
  pinMode(RESET_BUTTON, INPUT_PULLUP);
  const bool buzzerReady = setupBuzzer();

  Wire.begin(I2C_SDA, I2C_SCL);
  Wire.setClock(100000);
  Wire.setTimeout(100);
  delay(2000);  // Chờ cảm biến ổn định nguồn
  // Bind the driver even if the sensor is absent; TaskSensors may retry later.
  scd4x.begin(Wire, 0x62);

  Serial.printf("[I2C] Scanning SDA=GPIO%d, SCL=GPIO%d...\n", I2C_SDA, I2C_SCL);
  uint8_t i2cDeviceCount = 0;
  bool scd41OnBus = false;
  uint8_t ccsAddress = 0;
  for (uint8_t address = 1; address < 127; address++) {
    Wire.beginTransmission(address);
    if (Wire.endTransmission() == 0) {
      Serial.printf("[I2C] Found device at 0x%02X\n", address);
      i2cDeviceCount++;
      if (address == 0x62) scd41OnBus = true;
      if (address == 0x5A || address == 0x5B) ccsAddress = address;
    }
  }
  Serial.printf("[I2C] Scan complete: %u device(s)\n", i2cDeviceCount);

  if (scd41OnBus) {
    scdHardwareReady = startScd41();
  } else {
    lastScdInitAttemptMs = millis();
    Serial.println("[SCD41] Not found at 0x62; check power, GND, SDA/SCL wiring.");
  }
  if (!scdHardwareReady) {
    Serial.println("SCD41 unavailable; CO2 DEMO fallback will be used if CCS811 is available.");
  }
  tft->begin(); tft->setRotation(1); tft->fillScreen(0x0000);
  ccsHardwareReady = ccsAddress != 0 && ccs.begin(ccsAddress, &Wire);
  if (!ccsHardwareReady) {
    Serial.println("[CCS811] Not initialized; expected I2C address 0x5A or 0x5B.");
  }
  historyStorageReady = initializeHistoryStorage();
  if (!historyStorageReady) {
    Serial.println("ERROR: LittleFS history storage is unavailable");
  }

  prefs.begin("iaq-config", false);
  String savedRoom = prefs.getString("room_id", "H102"); savedRoom.toCharArray(roomId, sizeof(roomId));
  String savedRoomName = prefs.getString("room_name", "Phòng học H102"); savedRoomName.toCharArray(roomName,sizeof(roomName));
  if (prefs.isKey("room_id") && *roomId) strlcpy(sampleRoomCode, roomId, sizeof(sampleRoomCode));
  strlcpy(sampleRoomName, roomName, sizeof(sampleRoomName));
  wm.addParameter(&custom_room_html);
  wm.addParameter(&custom_room);
  wm.addParameter(&custom_room_name);
  SupabaseSync::begin(wm, littleFsMounted);

  bootTime = millis(); xMutex = xSemaphoreCreateMutex();

  if (!buzzerReady ||
      xTaskCreatePinnedToCore(TaskBuzzer, "Buzzer", 3072, nullptr, 1, nullptr, 1) != pdPASS) {
    Serial.println("[Buzzer] Could not initialize GPIO or start task");
  }
  xTaskCreatePinnedToCore(TaskNetworkAndTFT, "TaskNetTFT", 12288, NULL, 1, &xTaskTFTHandle, 0);
  xTaskCreatePinnedToCore(TaskSensors, "TaskSensors", 4096, NULL, 2, NULL, 1);
}


void appLoop() { 
  vTaskDelete(NULL); 
}
