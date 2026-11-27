#pragma once

#include <Arduino.h>

class WiFiManager;

namespace SupabaseSync {

enum SensorFlag : uint8_t { Pms = 1, Scd = 2, Ccs = 4, EstimatedCo2 = 8, Environment = 16 };

struct SampleTime {
  uint64_t bootId;
  uint32_t uptime;
  uint32_t recordedAt;
};

struct Reading {
  int32_t aqi, pm1, pm25, pm10, temperature10, humidity10, co2, eco2, tvoc;
  uint8_t flags;
};

struct Measurement {
  SampleTime time;
  Reading reading;
  char roomCode[8];
  char roomName[50];
};

void copyJsonString(char* output, size_t outputSize, const char* input);

void begin(WiFiManager& manager, bool filesystemMounted);
void preparePortal();
bool savePortalSettings();
void setOtaActive(bool active);
void setPortalActive(bool active);
void enqueue(const Measurement& measurement);
String statusJson(bool includePublicConfig = false);
bool fetchTrendData(const char* metric, const char* roomId, uint32_t fromEpoch,
                    uint32_t toEpoch, const char* bucket, String& response, int& statusCode);
bool trendsConfigured();

SampleTime captureTime(uint32_t uptime);
uint32_t resolveTime(const SampleTime& sample, const char*& source);
void formatBootId(uint64_t boot, char (&output)[31]);
void formatTimestamp(uint32_t epoch, char (&output)[26], bool vietnam = false);
const char* formatReading(const Reading& reading, char (&values)[9][16], const char* missing);

}  // namespace SupabaseSync
