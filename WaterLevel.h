#ifndef WATER_LEVEL_H
#define WATER_LEVEL_H

#include <Arduino.h>
#include <FirebaseESP32.h> // SAMAKAN DENGAN FILE UTAMA

#define DEFAULT_TANK_HEIGHT_A_CM 27
#define DEFAULT_TANK_HEIGHT_B_CM 18
#define BLIND_SPOT_CM           3 
#define HEIGHT_TOLERANCE_CM     5 

static int _lastLevelA = 0;
static int _lastLevelB = 0;

static long _readUltrasonic(uint8_t trig, uint8_t echo) {
  pinMode(trig, OUTPUT); // Pastikan mode pin benar
  pinMode(echo, INPUT);
  
  digitalWrite(trig, LOW);
  delayMicroseconds(2);
  digitalWrite(trig, HIGH);
  delayMicroseconds(10);
  digitalWrite(trig, LOW);

  long duration = pulseIn(echo, HIGH, 30000); 
  if (duration == 0) return -1;
  return duration * 0.034 / 2; 
}

static int _getTankHeight(FirebaseData &fbdo, const String &path, int defaultHeight) {
  // DISESUAIKAN ke syntax FirebaseESP32
  if (Firebase.getInt(fbdo, path)) {
    return fbdo.intData();
  }
  return defaultHeight;
}

static int _calcWaterLevel(long distanceCm, int tankHeightCm, int lastValid) {
  if (distanceCm <= 0) return lastValid;
  if (distanceCm <= BLIND_SPOT_CM) return 100;
  if (distanceCm > tankHeightCm + HEIGHT_TOLERANCE_CM) return 0;

  int percent = map(distanceCm, tankHeightCm, BLIND_SPOT_CM, 0, 100);
  return constrain(percent, 0, 100);
}

static void updateWaterLevelTank(
  FirebaseData &fbdo,
  const String &basePath,
  uint8_t trigA, uint8_t echoA,
  uint8_t trigB, uint8_t echoB
) {
  int heightA = _getTankHeight(fbdo, basePath + "/containerHeightTankA", DEFAULT_TANK_HEIGHT_A_CM);
  int heightB = _getTankHeight(fbdo, basePath + "/containerHeightTankB", DEFAULT_TANK_HEIGHT_B_CM);

  long dA = _readUltrasonic(trigA, echoA);
  long dB = _readUltrasonic(trigB, echoB);

  _lastLevelA = _calcWaterLevel(dA, heightA, _lastLevelA);
  _lastLevelB = _calcWaterLevel(dB, heightB, _lastLevelB);

  // DISESUAIKAN ke syntax FirebaseESP32 (Tanpa .RTDB)
  Firebase.setInt(fbdo, basePath + "/waterLevelTankA", _lastLevelA);
  Firebase.setInt(fbdo, basePath + "/waterLevelTankB", _lastLevelB);

  Serial.printf("[WaterLevel] A: %d%% | B: %d%%\n", _lastLevelA, _lastLevelB);
}

#endif