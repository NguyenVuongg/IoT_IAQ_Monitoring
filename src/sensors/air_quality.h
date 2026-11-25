#pragma once

int estimateCo2Fallback(int eco2, int tvoc, float temperature, float humidity,
                         int pm25, int previousEstimate);
const char* getQualityLabel(int aqi, bool sensorOk);
int calcAQI_PM25_US(float pm25);