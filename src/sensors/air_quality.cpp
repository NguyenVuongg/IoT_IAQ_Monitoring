#include "air_quality.h"
#include <Arduino.h>
#include <math.h>

int estimateCo2Fallback(int eco2, int tvoc, float temperature, float humidity,
                        int pm25, int previousEstimate) {
  if (eco2 < 400) eco2 = 400; // Chỉ gọi khi CCS811 có dữ liệu hợp lệ

  int estimate = eco2;
  estimate += constrain((tvoc - 300) / 8, 0, 150);
  estimate += constrain((pm25 - 12) * 3, -30, 180);
  estimate += constrain((int)round(temperature - 25.0f) * 8, -80, 120);
  estimate += constrain((int)round(humidity - 50.0f) * 2, -60, 80);
  estimate = constrain(estimate, 400, 5000);

  if (previousEstimate <= 0) return estimate;
  float alpha = 0.12f;
  return (int)round((alpha * estimate) + ((1.0f - alpha) * previousEstimate));
}

const char* getQualityLabel(int aqi, bool sensorOk) {
  if (!sensorOk) return "Chưa đủ dữ liệu";
  if (aqi <= 50) return "Tốt";
  if (aqi <= 100) return "Trung bình";
  if (aqi <= 150) return "Không tốt cho nhóm nhạy cảm";
  if (aqi <= 200) return "Không tốt";
  if (aqi <= 300) return "Rất không tốt";
  return "Nguy hại";
}

int calcAQI_PM25_US(float pm25) {
    float Clow, Chigh;
    int Ilow, Ihigh;
    if (pm25 < 0) return 0;
    if (pm25 <= 12.0) { Clow = 0.0;   Chigh = 12.0;   Ilow = 0;     Ihigh = 50;
    } else if (pm25 <= 35.4) { Clow = 12.1;  Chigh = 35.4; Ilow = 51;    Ihigh = 100;
    } else if (pm25 <= 55.4) { Clow = 35.5;  Chigh = 55.4; Ilow = 101;   Ihigh = 150;
    } else if (pm25 <= 150.4) {  Clow = 55.5;  Chigh = 150.4; Ilow = 151;   Ihigh = 200;
    } else if (pm25 <= 250.4) { Clow = 150.5; Chigh = 250.4;  Ilow = 201;   Ihigh = 300;
    } else if (pm25 <= 350.4) {  Clow = 250.5; Chigh = 350.4;  Ilow = 301;   Ihigh = 400;
    } else if (pm25 <= 500.4) {  Clow = 350.5; Chigh = 500.4;  Ilow = 401;   Ihigh = 500;
    } else { return 500;
    }
    return round(
        ((float)(Ihigh - Ilow) / (Chigh - Clow)) * (pm25 - Clow) + Ilow
    );
}
