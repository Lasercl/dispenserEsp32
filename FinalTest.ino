#include <WiFi.h>
#include <FirebaseESP32.h>
#include <RTClib.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include <vector>
#include "WaterLevel.h"

Preferences prefs;

// ========== CONFIG (SESUAIKAN) ==========
#define WIFI_SSID "MatthewdanLaser"
#define WIFI_PASSWORD "ProjectThesis"
#define FIREBASE_HOST "dispenser-dc485-default-rtdb.asia-southeast1.firebasedatabase.app"
#define FIREBASE_AUTH "DATABASE_SECRET"
#define DEVICE_ID "DEVICE123"

FirebaseData fbdo;
FirebaseAuth auth;
FirebaseConfig config;
RTC_DS3231 rtc;

/* ================= ULTRASONIC =========== */
#define TRIG_A 18
#define ECHO_A 19
#define TRIG_B 5
#define ECHO_B 17

// ========== PINS ==========
const uint8_t PUMP1_RELAY_PIN = 27;
const uint8_t PUMP2_RELAY_PIN = 14;
const uint8_t CONV_RELAY_PIN = 16;
const uint8_t PIN_IR_PUMP1 = 25;
const uint8_t PIN_IR_PUMP2 = 26;
const uint8_t FLOW_PIN = 33;
const uint8_t FLOW_PIN2 = 32;
const uint8_t PUMP1_MANUAL = false;
const uint8_t PUMP2_MANUAL = false;
const bool IR_ACTIVE_LOW = true;
const bool RELAY_ACTIVE_LOW = true;

// ========== GLOBAL STATE & CALIBRATION ==========
double ml_per_ms_p1 = 0.010;
double ml_per_ms_p2 = 0.010;
int32_t cut_ahead_ms = 120;
float pulsesPerMl = 4.85f;
float pulsesPerMl2 = 4.85f;

bool lastPump1State = false;
bool lastPump2State = false;

volatile uint32_t flowPulseCount = 0;
volatile uint32_t flowPulseCount2 = 0;
volatile bool pumpBusy = false;

// ========== DYNAMIC SCHEDULER STRUCT ==========
struct Schedule
{
    String id;           // Firebase key
    String categoryName; // ⭐ Tambahan untuk category
    uint8_t enabled;
    uint8_t hour;
    uint8_t minute;
    uint8_t dowMask;
    uint16_t volA;
    uint16_t volB;
    uint16_t count;
    String liquidNameA; // ⭐ Tambahan untuk liquid name A
    String liquidNameB; // ⭐ Tambahan untuk liquid name B
    int32_t lastRunYMD; // Tracking per schedule
};

std::vector<Schedule> schedules; // Dynamic array

// ========== PRODUCTION STATE ==========
bool productionActive = false;
uint16_t targetBottleCount = 0;
uint16_t bottleCounter = 0;
uint16_t volumeAFromFirebase = 0;
uint16_t volumeBFromFirebase = 0;
String categoryNameFromFirebase = "";
String liquidNameAFromFirebase = "Liquid A";
String liquidNameBFromFirebase = "Liquid B";
bool finishingConveyorRun = false;
unsigned long finishingStartMs = 0;
const unsigned long FINISHING_DURATION_MS = 5000;

enum BottleState
{
    WAIT_P1,
    DONE_P1,
    DONE_BOTH
};
BottleState bottleState = WAIT_P1;

String devicePath = "/dispenser/" + String(DEVICE_ID);

// ========== POLLING TIMERS ==========
unsigned long lastPowerCheck = 0;
unsigned long lastCalibCheck = 0;
unsigned long lastScheduleCheck = 0;
unsigned long lastIRDebug = 0;
const unsigned long POWER_CHECK_INTERVAL = 1000;     // 1 detik
const unsigned long CALIB_CHECK_INTERVAL = 2000;     // 2 detik
const unsigned long SCHEDULE_CHECK_INTERVAL = 10000; // 1 menit
const unsigned long IR_DEBUG_INTERVAL = 1000;        // 1 detik

// Debug mode untuk test IR
bool debugIRMode = false;

// ========== HELPERS & ISR ==========
void IRAM_ATTR flowPulseISR() { flowPulseCount++; }
void IRAM_ATTR flowPulseISR2() { flowPulseCount2++; }

inline void pump1RelayOn() { digitalWrite(PUMP1_RELAY_PIN, RELAY_ACTIVE_LOW ? LOW : HIGH); }
inline void pump1RelayOff() { digitalWrite(PUMP1_RELAY_PIN, RELAY_ACTIVE_LOW ? HIGH : LOW); }
inline void pump2RelayOn() { digitalWrite(PUMP2_RELAY_PIN, RELAY_ACTIVE_LOW ? LOW : HIGH); }
inline void pump2RelayOff() { digitalWrite(PUMP2_RELAY_PIN, RELAY_ACTIVE_LOW ? HIGH : LOW); }
inline void convRelayOn() { digitalWrite(CONV_RELAY_PIN, RELAY_ACTIVE_LOW ? LOW : HIGH); }
inline void convRelayOff() { digitalWrite(CONV_RELAY_PIN, RELAY_ACTIVE_LOW ? HIGH : LOW); }

// ========== FIREBASE SYNC FUNCTIONS ==========
void loadSchedulesFromFirebase()
{
    schedules.clear();

    String schedulesPath = devicePath + "/schedules";
    Serial.println("[FIREBASE] ========================================");
    Serial.print("[FIREBASE] Loading schedules from: ");
    Serial.println(schedulesPath);

    if (Firebase.getJSON(fbdo, schedulesPath))
    {
        Serial.println("[FIREBASE] ✓ Firebase GET success!");

        String rawJson = fbdo.payload();
        Serial.print("[FIREBASE] Raw JSON length: ");
        Serial.println(rawJson.length());

        if (rawJson.length() < 10 || rawJson == "null" || rawJson == "[]")
        {
            Serial.println("[FIREBASE] ⚠ Empty or null response!");
            Serial.println("[FIREBASE] ========================================");
            return;
        }

        Serial.print("[FIREBASE] Raw JSON: ");
        Serial.println(rawJson);

        // Gunakan ArduinoJson untuk parse array
        DynamicJsonDocument doc(8192);
        DeserializationError error = deserializeJson(doc, rawJson);
        if (error)
        {
            Serial.print("[FIREBASE] ✗ JSON parsing failed: ");
            Serial.println(error.c_str());
            Serial.println("[FIREBASE] ========================================");
            return;
        }

        JsonArray arr = doc.as<JsonArray>();
        Serial.print("[FIREBASE] Total schedules in array: ");
        Serial.println(arr.size());

        for (size_t i = 0; i < arr.size(); i++)
        {
            JsonObject schedObj = arr[i].as<JsonObject>();

            Schedule sched;
            sched.id = String(i); // Bisa tetap pakai index sebagai id
            sched.categoryName = schedObj["categoryName"] | "Unnamed";
            sched.enabled = schedObj["enabled"] | 0;
            sched.hour = schedObj["hour"] | 0;
            sched.minute = schedObj["minute"] | 0;
            sched.dowMask = schedObj["dowMask"] | 0;
            sched.volA = schedObj["volA"] | 0;
            sched.volB = schedObj["volB"] | 0;
            sched.count = schedObj["count"] | 0;
            sched.liquidNameA = schedObj["liquidNameA"] | "Liquid A";
            sched.liquidNameB = schedObj["liquidNameB"] | "Liquid B";
            sched.lastRunYMD = -1;

            schedules.push_back(sched);

            Serial.print("[FIREBASE] ✓ Added: ");
            Serial.print(sched.id);
            Serial.print(" | Category: ");
            Serial.print(sched.categoryName);
            Serial.print(" | En: ");
            Serial.print(sched.enabled);
            Serial.print(" | Time: ");
            if (sched.hour < 10)
                Serial.print("0");
            Serial.print(sched.hour);
            Serial.print(":");
            if (sched.minute < 10)
                Serial.print("0");
            Serial.print(sched.minute);
            Serial.print(" | DOW: ");
            Serial.print(sched.dowMask);
            Serial.print(" | Cnt: ");
            Serial.print(sched.count);
            Serial.print(" | A: ");
            Serial.print(sched.volA);
            Serial.print("ml | B: ");
            Serial.print(sched.volB);
            Serial.println("ml");
        }
    }
    else
    {
        Serial.println("[FIREBASE] ✗ Firebase GET failed!");
        Serial.print("[FIREBASE] Error: ");
        Serial.println(fbdo.errorReason());
        Serial.print("[FIREBASE] HTTP Code: ");
        Serial.println(fbdo.httpCode());
    }

    Serial.print("[FIREBASE] Total schedules loaded: ");
    Serial.println(schedules.size());
    Serial.println("[FIREBASE] ========================================");
}

void updateCurrentBottleToFirebase()
{
    Firebase.setInt(fbdo, devicePath + "/currentBottle", bottleCounter);
}

void updateStatusToFirebase(bool isRunning)
{
    Firebase.setBool(fbdo, devicePath + "/status", isRunning);
}

void updatePowerToFirebase(bool powerState)
{
    Firebase.setBool(fbdo, devicePath + "/power", powerState);
}

// ========== POLLING FUNCTIONS ==========
void pollPowerState()
{
    if (millis() - lastPowerCheck < POWER_CHECK_INTERVAL)
        return;
    lastPowerCheck = millis();

    if (Firebase.getBool(fbdo, devicePath + "/power"))
    {
        bool powerState = fbdo.to<bool>();

        if (powerState && !productionActive)
        {
            Serial.println("[POWER] Starting production...");
            productionActive = true;
            bottleCounter = 0;
            bottleState = WAIT_P1;

            if (Firebase.getInt(fbdo, devicePath + "/bottleCount"))
            {
                targetBottleCount = fbdo.to<int>();
                Serial.print("[POWER] Target bottles: ");
                Serial.println(targetBottleCount);
            }

            if (Firebase.getInt(fbdo, devicePath + "/volumeFilledA"))
            {
                volumeAFromFirebase = fbdo.to<int>();
                Serial.print("[POWER] Volume A: ");
                Serial.println(volumeAFromFirebase);
            }

            if (Firebase.getInt(fbdo, devicePath + "/volumeFilledB"))
            {
                volumeBFromFirebase = fbdo.to<int>();
                Serial.print("[POWER] Volume B: ");
                Serial.println(volumeBFromFirebase);
            }
        }
        else if (!powerState && productionActive)
        {
            Serial.println("[POWER] Stopping production");
            productionActive = false;
            convRelayOff();
            pump1RelayOff();
            pump2RelayOff();
        }
    }
}

void pollCalibrationCommands()
{
    if (millis() - lastCalibCheck < CALIB_CHECK_INTERVAL)
        return;
    lastCalibCheck = millis();

    // Check calibration command
    if (Firebase.getString(fbdo, devicePath + "/calibration/command"))
    {
        String cmd = fbdo.to<String>();

        if (cmd == "RUN_P1")
        {
            Serial.println("[CALIB] Running Pump 1");
            pump1RelayOn();
            delay(5000);
            pump1RelayOff();
            Firebase.setString(fbdo, devicePath + "/calibration/command", "IDLE");
        }
        else if (cmd == "RUN_P2")
        {
            Serial.println("[CALIB] Running Pump 2");
            pump2RelayOn();
            delay(5000);
            pump2RelayOff();
            Firebase.setString(fbdo, devicePath + "/calibration/command", "IDLE");
        }
        else if (cmd == "TEST_IR")
        {
            Serial.println("[CALIB] IR Test Mode ON");
            debugIRMode = true;
            Firebase.setString(fbdo, devicePath + "/calibration/command", "IDLE");
        }
        else if (cmd == "TEST_IR_OFF")
        {
            Serial.println("[CALIB] IR Test Mode OFF");
            debugIRMode = false;
            Firebase.setString(fbdo, devicePath + "/calibration/command", "IDLE");
        }
        else if (cmd == "TEST_CONV")
        {
            Serial.println("[CALIB] Testing Conveyor");
            convRelayOn();
            delay(5000);
            convRelayOff();
            Firebase.setString(fbdo, devicePath + "/calibration/command", "IDLE");
        }
    }

    // Check calibration values
    if (Firebase.getDouble(fbdo, devicePath + "/calibration/ml_per_ms_p1"))
    {
        double newVal = fbdo.to<double>();
        if (newVal != ml_per_ms_p1)
        {
            ml_per_ms_p1 = newVal;
            Serial.print("[CALIB] ml_per_ms_p1 = ");
            Serial.println(ml_per_ms_p1, 5);
        }
    }

    if (Firebase.getDouble(fbdo, devicePath + "/calibration/ml_per_ms_p2"))
    {
        double newVal = fbdo.to<double>();
        if (newVal != ml_per_ms_p2)
        {
            ml_per_ms_p2 = newVal;
            Serial.print("[CALIB] ml_per_ms_p2 = ");
            Serial.println(ml_per_ms_p2, 5);
        }
    }

    if (Firebase.getDouble(fbdo, devicePath + "/calibration/pulse1"))
    {
        double newVal = fbdo.to<double>();
        if (newVal != pulsesPerMl)
        {
            pulsesPerMl = newVal;
            Serial.print("[CALIB] pulse1perml = ");
            Serial.println(pulsesPerMl, 5);
        }
    }

    if (Firebase.getDouble(fbdo, devicePath + "/calibration/pulse2"))
    {
        double newVal = fbdo.to<double>();
        if (newVal != pulsesPerMl2)
        {
            pulsesPerMl2 = newVal;
            Serial.print("[CALIB] pulse2 permili = ");
            Serial.println(pulsesPerMl2, 5);
        }
    }
}

// Debug IR Sensor
void debugIRSensors()
{
    if (!debugIRMode)
        return;
    if (millis() - lastIRDebug < IR_DEBUG_INTERVAL)
        return;
    lastIRDebug = millis();

    bool ir1 = sampleIRActive(PIN_IR_PUMP1);
    bool ir2 = sampleIRActive(PIN_IR_PUMP2);

    Serial.print("[IR DEBUG] IR1: ");
    Serial.print(ir1 ? "DETECTED" : "clear");
    Serial.print(" | IR2: ");
    Serial.print(ir2 ? "DETECTED" : "clear");
    Serial.print(" | Raw IR1: ");
    Serial.print(digitalRead(PIN_IR_PUMP1));
    Serial.print(" | Raw IR2: ");
    Serial.println(digitalRead(PIN_IR_PUMP2));
}

void pollScheduleUpdates()
{
    if (millis() - lastScheduleCheck < SCHEDULE_CHECK_INTERVAL)
        return;
    lastScheduleCheck = millis();

    Serial.println("[SCHEDULE] Checking for updates...");
    loadSchedulesFromFirebase();
}

// ========== LOGIKA PRODUKSI ==========
void dispensePump(uint8_t pumpId, double target_ml)
{
    if (pumpId == 1)
    {
        if (target_ml > 50.0)
        {
            // FLOW-SENSOR MODE
            uint32_t targetPulses = (uint32_t)ceil(target_ml * pulsesPerMl);
            noInterrupts();
            flowPulseCount = 0;
            interrupts();
            pump1RelayOn();
            unsigned long startMs = millis();
            while (flowPulseCount < targetPulses && (millis() - startMs < 50000))
            {
                delay(1);
            }
            pump1RelayOff();
        }
        else
        {
            // TIMED MODE
            long run_ms = (long)round(target_ml / ml_per_ms_p1) - cut_ahead_ms;
            pump1RelayOn();
            delay(max(0L, run_ms));
            pump1RelayOff();
        }
    }
    else if (pumpId == 2)
    {
        if (target_ml > 50.0)
        {
            uint32_t targetPulses = (uint32_t)ceil(target_ml * pulsesPerMl2);
            noInterrupts();
            flowPulseCount2 = 0;
            interrupts();
            pump2RelayOn();
            unsigned long startMs = millis();
            while (flowPulseCount2 < targetPulses && (millis() - startMs < 50000))
            {
                delay(1);
            }
            pump2RelayOff();
        }
        else
        {
            long run_ms = (long)round(target_ml / ml_per_ms_p2) - cut_ahead_ms;
            pump2RelayOn();
            delay(max(0L, run_ms));
            pump2RelayOff();
        }
    }
}

bool sampleIRActive(uint8_t irPin)
{
    return IR_ACTIVE_LOW ? (digitalRead(irPin) == LOW) : (digitalRead(irPin) == HIGH);
}

bool waitForPumpIRTrigger(uint8_t pumpId)
{
    uint8_t irPin = (pumpId == 1) ? PIN_IR_PUMP1 : PIN_IR_PUMP2;

    Serial.print("[IR] Waiting IR");
    Serial.print(pumpId);
    Serial.println(" CLEAR...");

    // Pastikan CLEAR stabil
    unsigned long clearStart = millis();
    while (sampleIRActive(irPin))
    {
        if (millis() - clearStart > 3000)
        {
            Serial.println("[IR] Stuck ACTIVE, forcing clear");
            break;
        }
        delay(10);
    }

    delay(100); // debounce CLEAR

    Serial.print("[IR] Waiting IR");
    Serial.print(pumpId);
    Serial.println(" DETECT...");

    // Tunggu DETECT baru
    while (true)
    {
        if (sampleIRActive(irPin))
        {
            delay(50); // debounce
            if (sampleIRActive(irPin))
            {
                Serial.print("[IR] IR");
                Serial.print(pumpId);
                Serial.println(" DETECTED (EDGE)");
                return true;
            }
        }
        pollPowerState();
        delay(20);
    }
}

int processOneBottleRealtime()
{
    // SKENARIO 1: Butuh Pump1 DAN Pump2 (CONTINUOUS PROCESSING)
    if (volumeAFromFirebase > 0 && volumeBFromFirebase > 0)
    {
        // ========== FASE 1: TUNGGU & ISI PUMP1 ==========
        Serial.println("[PROD] Waiting for bottle at IR1...");
        if (!waitForPumpIRTrigger(1))
            return -1;

        convRelayOff();
        Serial.println("[PROD] IR1 DETECTED! Conveyor stopped.");
        Serial.println("[PROD] Filling Pump1...");
        dispensePump(1, volumeAFromFirebase);
        Serial.println("[PROD] Pump1 DONE!");
        
        // ========== FASE 2: PINDAH KE PUMP2 (LANGSUNG!) ==========
        convRelayOn();
        Serial.println("[PROD] Conveyor moving to IR2...");
        delay(200);  // Debounce conveyor start & stabilize
        
        Serial.println("[PROD] Waiting for bottle at IR2...");
        if (!waitForPumpIRTrigger(2))
            return -1;

        convRelayOff();
        Serial.println("[PROD] IR2 DETECTED! Conveyor stopped.");
        Serial.println("[PROD] Filling Pump2...");
        dispensePump(2, volumeBFromFirebase);
        Serial.println("[PROD] Pump2 DONE!");

        convRelayOn();
        Serial.println("[PROD] ✓ BOTTLE COMPLETE! Conveyor running...");
        
        return 1;  // 1 botol selesai (kedua pump)
    }
    
    // SKENARIO 2: Hanya Pump1
    else if (volumeAFromFirebase > 0)
    {
        Serial.println("[PROD] Waiting for bottle at IR1 (Pump1 only)...");
        if (!waitForPumpIRTrigger(1))
            return -1;

        convRelayOff();
        Serial.println("[PROD] IR1 DETECTED! Filling Pump1...");
        dispensePump(1, volumeAFromFirebase);
        
        convRelayOn();
        Serial.println("[PROD] ✓ BOTTLE COMPLETE! Pump1 done.");

        return 1;
    }
    
    // SKENARIO 3: Hanya Pump2
    else if (volumeBFromFirebase > 0)
    {
        Serial.println("[PROD] Waiting for bottle at IR2 (Pump2 only)...");
        if (!waitForPumpIRTrigger(2))
            return -1;

        convRelayOff();
        Serial.println("[PROD] IR2 DETECTED! Filling Pump2...");
        dispensePump(2, volumeBFromFirebase);
        
        convRelayOn();
        Serial.println("[PROD] ✓ BOTTLE COMPLETE! Pump2 done.");

        return 1;
    }

    return -1;  // Invalid configuration
}

// ========== SCHEDULER (FIXED) ==========
void checkAndArmProduction()
{
    // Jangan check schedule kalau production sudah jalan
    if (productionActive)
        return;

    DateTime now = rtc.now();
    int32_t today = now.year() * 10000 + now.month() * 100 + now.day();

    for (size_t i = 0; i < schedules.size(); i++)
    {
        Schedule &sched = schedules[i];

        // Skip jika disabled
        if (!sched.enabled)
            continue;

        // 🔥 Skip jika sudah jalan hari ini
        if (sched.lastRunYMD == today)
            continue;

        // Skip jika bukan hari yang tepat (day of week)
        if (!(sched.dowMask & (1 << now.dayOfTheWeek())))
            continue;

        // Skip jika bukan jam & menit yang tepat
        if (sched.hour != now.hour() || sched.minute != now.minute())
            continue;

        // ✅ SEMUA KONDISI TERPENUHI - JALANKAN SCHEDULE
        Serial.println("=================================");
        Serial.print("[SCHEDULE] 🚀 Triggering: ");
        Serial.println(sched.id);
        Serial.print("[SCHEDULE] ⏰ Time: ");
        Serial.print(now.hour());
        Serial.print(":");
        if (now.minute() < 10)
            Serial.print("0");
        Serial.println(now.minute());
        Serial.print("[SCHEDULE] 🍾 Bottles: ");
        Serial.println(sched.count);
        Serial.print("[SCHEDULE] 💧 VolA: ");
        Serial.print(sched.volA);
        Serial.print("ml | VolB: ");
        Serial.print(sched.volB);
        Serial.println("ml");
        Serial.println("=================================");

        // Set production parameters
        productionActive = true;
        targetBottleCount = sched.count;
        volumeAFromFirebase = sched.volA;
        volumeBFromFirebase = sched.volB;
        categoryNameFromFirebase = sched.categoryName;
        liquidNameAFromFirebase = sched.liquidNameA;
        liquidNameBFromFirebase = sched.liquidNameB;
        bottleCounter = 0;
        // --- UPDATE KE RTDB AGAR APP ANDROID TAHU KATEGORI SAAT INI ---
        Firebase.setInt(fbdo, devicePath + "/bottleCount", targetBottleCount);
        Firebase.setInt(fbdo, devicePath + "/volumeFilledA", volumeAFromFirebase);
        Firebase.setInt(fbdo, devicePath + "/volumeFilledB", volumeBFromFirebase);

        // ⭐ UPDATE PATH "category" DI FIREBASE
        Firebase.setString(fbdo, devicePath + "/category", categoryNameFromFirebase);
        Firebase.setString(fbdo, devicePath + "/liquidNameA", liquidNameAFromFirebase);
        Firebase.setString(fbdo, devicePath + "/liquidNameB", liquidNameBFromFirebase);
        Firebase.setInt(fbdo, devicePath + "/currentBottle", 0);
        bottleState = WAIT_P1;

        // Update Firebase
        updateStatusToFirebase(true);
        updatePowerToFirebase(true);

        // 🔥 KUNCI: Tandai schedule ini sudah jalan hari ini
        sched.lastRunYMD = today;

        // Hanya jalankan 1 schedule per check
        break;
    }
}

// ========== RESET SCHEDULE DI TENGAH MALAM ==========
void resetScheduleAtMidnight()
{
    static int lastCheckedDay = -1;
    DateTime now = rtc.now();

    // Cek apakah hari sudah berganti
    if (lastCheckedDay != now.day())
    {
        Serial.println("[SCHEDULE] 🌅 New day detected - resetting all schedules");

        for (size_t i = 0; i < schedules.size(); i++)
        {
            schedules[i].lastRunYMD = -1;
        }

        lastCheckedDay = now.day();
    }
}

void pollpumpUpdates()
{
    if (productionActive)
        return;

    static unsigned long lastPollManual = 0;
    if (millis() - lastPollManual < 1000)
        return;
    lastPollManual = millis();

    bool remotePump1 = lastPump1State;
    bool remotePump2 = lastPump2State;

    if (Firebase.getBool(fbdo, devicePath + "/pump1"))
    {
        remotePump1 = fbdo.to<bool>();
    }
    if (Firebase.getBool(fbdo, devicePath + "/pump2"))
    {
        remotePump2 = fbdo.to<bool>();
    }

    // Edge Detection untuk Pump 1
    if (remotePump1 != lastPump1State)
    {
        if (remotePump1)
        {
            pump1RelayOn();
            Serial.println("[MANUAL] Pump1 ON");
        }
        else
        {
            pump1RelayOff();
            Serial.println("[MANUAL] Pump1 OFF");
        }
        lastPump1State = remotePump1;
    }

    // Edge Detection untuk Pump 2
    if (remotePump2 != lastPump2State)
    {
        if (remotePump2)
        {
            pump2RelayOn();
            Serial.println("[MANUAL] Pump2 ON");
        }
        else
        {
            pump2RelayOff();
            Serial.println("[MANUAL] Pump2 OFF");
        }
        lastPump2State = remotePump2;
    }
}

void setup()
{
    Serial.begin(115200);
    delay(200);

    Serial.println("=================================");
    Serial.println("   ESP32 Auto Dispenser v2.0    ");
    Serial.println("   Fixed Dynamic Schedule        ");
    Serial.println("=================================");
    Serial.print("BOOT REASON: ");
    Serial.println(esp_reset_reason());

    pinMode(PUMP1_RELAY_PIN, OUTPUT);
    pinMode(PUMP2_RELAY_PIN, OUTPUT);
    pinMode(CONV_RELAY_PIN, OUTPUT);
    pinMode(PIN_IR_PUMP1, INPUT);
    pinMode(PIN_IR_PUMP2, INPUT);
    pinMode(FLOW_PIN, INPUT_PULLUP);
    pinMode(FLOW_PIN2, INPUT_PULLUP);

    pump1RelayOff();
    pump2RelayOff();
    convRelayOff();

    attachInterrupt(digitalPinToInterrupt(FLOW_PIN), flowPulseISR, RISING);
    attachInterrupt(digitalPinToInterrupt(FLOW_PIN2), flowPulseISR2, RISING);

    Serial.println("\n[WIFI] Connecting...");
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
    while (WiFi.status() != WL_CONNECTED)
    {
        delay(500);
        Serial.print(".");
    }
    Serial.println("\n[WIFI] ✓ Connected!");
    Serial.print("[WIFI] IP Address: ");
    Serial.println(WiFi.localIP());

    // Setup Firebase
    config.host = FIREBASE_HOST;
    config.signer.tokens.legacy_token = FIREBASE_AUTH;
    config.timeout.serverResponse = 10 * 1000;

    Firebase.begin(&config, &auth);
    Firebase.reconnectWiFi(true);

    Serial.println("[FIREBASE] Connecting...");
    delay(2000);

    if (Firebase.setString(fbdo, devicePath + "/test", "connected"))
    {
        Serial.println("[FIREBASE] ✓ Connected successfully!");
    }
    else
    {
        Serial.println("[FIREBASE] ✗ Connection failed!");
        Serial.println("Reason: " + fbdo.errorReason());
    }

    if (!rtc.begin())
    {
        Serial.println("[RTC] ✗ Failed to initialize!");
    }
    else
    {
        Serial.println("[RTC] ✓ Initialized");
        DateTime now = rtc.now();
        Serial.print("[RTC] Current time: ");
        Serial.print(now.year());
        Serial.print("/");
        Serial.print(now.month());
        Serial.print("/");
        Serial.print(now.day());
        Serial.print(" ");
        Serial.print(now.hour());
        Serial.print(":");
        Serial.print(now.minute());
        Serial.print(":");
        Serial.println(now.second());
    }

    // Test Firebase paths
    Serial.println("\n[DEBUG] Testing Firebase paths...");

    // Test 1: Root device path
    Serial.print("[DEBUG] Device path: ");
    Serial.println(devicePath);
    if (Firebase.getString(fbdo, devicePath + "/test"))
    {
        Serial.print("[DEBUG] ✓ Device path exists: ");
        Serial.println(fbdo.to<String>());
    }
    else
    {
        Serial.println("[DEBUG] ✗ Device path failed!");
    }

    // Test 2: Check if schedules node exists
    String schedulesPath = devicePath + "/schedules";
    Serial.print("[DEBUG] Schedules path: ");
    Serial.println(schedulesPath);

    if (Firebase.getJSON(fbdo, schedulesPath))
    {
        String json = fbdo.jsonString();
        Serial.print("[DEBUG] ✓ Schedules JSON: ");
        Serial.println(json);
    }
    else
    {
        Serial.println("[DEBUG] ✗ Schedules not found!");
        Serial.print("[DEBUG] Error: ");
        Serial.println(fbdo.errorReason());

        // Create dummy schedule untuk test
        Serial.println("[DEBUG] Creating test schedule...");
        FirebaseJson testSched;
        testSched.set("enabled", 1);
        testSched.set("hour", 10);
        testSched.set("minute", 30);
        testSched.set("dowMask", 127);
        testSched.set("volA", 100);
        testSched.set("volB", 50);
        testSched.set("count", 5);

        if (Firebase.setJSON(fbdo, schedulesPath + "/1", testSched))
        {
            Serial.println("[DEBUG] ✓ Test schedule created!");
        }
        else
        {
            Serial.println("[DEBUG] ✗ Failed to create test schedule");
        }
    }

    loadSchedulesFromFirebase();
    Serial.println("\n=================================");
    Serial.println("[SETUP] ✓ Complete - Polling Mode Active");
    Serial.println("=================================\n");
}

void loop()
{
    // Debug IR sensors jika mode debug aktif
    debugIRSensors();

    // Reset schedule setiap hari baru
    resetScheduleAtMidnight();

    // Polling Firebase
    pollPowerState();
    pollCalibrationCommands();
    pollScheduleUpdates();

    // Pump manual (hanya saat IDLE)
    if (!productionActive)
    {
        pollpumpUpdates();
    }

    // Check scheduler
    checkAndArmProduction();

    // LOGIKA PRODUKSI UTAMA
    if (productionActive)
    {
        // Safety: matikan pump manual jika ada
        if (lastPump1State || lastPump2State)
        {
            pump1RelayOff();
            pump2RelayOff();
            lastPump1State = false;
            lastPump2State = false;
            Firebase.setBool(fbdo, devicePath + "/pump1", false);
            Firebase.setBool(fbdo, devicePath + "/pump2", false);
            Serial.println("[SAFETY] Manual pumps forced OFF for production");
        }

        if (bottleCounter >= targetBottleCount)
        {
            // Finishing conveyor run
            if (!finishingConveyorRun)
            {
                Serial.println("[PROD] All bottles done! Finishing conveyor run...");
                finishingConveyorRun = true;
                finishingStartMs = millis();
                convRelayOn();
            }
            if (millis() - finishingStartMs >= FINISHING_DURATION_MS)
            {
                Serial.println("[PROD] ✓ Production complete!");
                convRelayOff();
                productionActive = false;
                finishingConveyorRun = false;
                updateStatusToFirebase(false);
                updatePowerToFirebase(false);
            }
        }
        else
        {
            // Produksi aktif, proses botol
            bool convIsOn = (digitalRead(CONV_RELAY_PIN) == (RELAY_ACTIVE_LOW ? LOW : HIGH));

            if (!convIsOn)
            {
                convRelayOn();
                Serial.println("[PROD] Conveyor started, waiting for bottle...");
                delay(100);
            }

            int res = processOneBottleRealtime();

            if (res == 1)
            {
                bottleCounter++;
                Serial.print("[PROD] ✓ Bottle completed: ");
                Serial.print(bottleCounter);
                Serial.print("/");
                Serial.println(targetBottleCount);
                updateCurrentBottleToFirebase();
                delay(500);
            }
            else if (res < 0)
            {
                Serial.println("[PROD] ✗ Error or timeout - stopping production");
                productionActive = false;
                convRelayOff();
                pump1RelayOff();
                pump2RelayOff();
                updateStatusToFirebase(false);
            }
        }
    }
    else
    {
        // Produksi tidak aktif
        convRelayOff();

        if (!lastPump1State)
        {
            pump1RelayOff();
        }
        if (!lastPump2State)
        {
            pump2RelayOff();
        }
    }

    // Update water level
    static unsigned long lastWL = 0;
    String basePath = devicePath;
    if (millis() - lastWL >= 500)
    {
        updateWaterLevelTank(
            fbdo,
            basePath,
            TRIG_A,
            ECHO_A,
            TRIG_B,
            ECHO_B);
        lastWL = millis();
    }

    delay(10);
}