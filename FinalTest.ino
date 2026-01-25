/**
 * ==========================================================================================
 *                                  PANDUAN PEMULA (BEGINNER GUIDE)
 * ==========================================================================================
 * Halo! Ini adalah kode untuk "Smart Dispenser" berbasis ESP32.
 * Kode ini menghubungkan alat hardware (pompa, sensor) ke internet (Firebase).
 *
 * CARA MEMBACA KODE:
 * 1. Bagian atas (Include & Define) adalah "Persiapan" (import library & setting kabel).
 * 2. Bagian tengah (Global Variables) adalah "Ingatan" (menyimpan data sementara).
 * 3. void setup() adalah "Persiapan Awal" (dijalankan sekali saat nyala).
 * 4. void loop() adalah "Otak Utama" (dijalankan terus menerus berulang-ulang).
 * 5. Fungsi-fungsi lain (void ...) adalah "Perintah Khusus" yang dipanggil oleh otak utama.
 *
 * KONSEP UTAMA:
 * - ESP32 menyalakan WiFi untuk internet.
 * - ESP32 membaca data dari Firebase (Server Google) untuk tahu kapan harus jalan (Schedule).
 * - ESP32 mengontrol Relay (Saklar listrik) untuk menyalakan Pompa & Conveyor.
 * - ESP32 membaca Sensor IR (Infrared) untuk melihat apakah ada botol.
 * - ESP32 membaca Sensor Flow (Aliran) untuk menghitung berapa ml air yang keluar.
 */

// ==========================================================================================
// 1. LIBRARY (PUSTAKA)
// ==========================================================================================
// Kita meminjam kode orang lain agar kita tidak perlu membuat semuanya dari nol.
#include <WiFi.h>          // Library untuk menghubungkan ESP32 ke WiFi
#include <FirebaseESP32.h> // Library untuk komunikasi dengan Google Firebase
#include <RTClib.h>        // Library untuk modul jam waktu nyata (DS3231)
#include <ArduinoJson.h>   // Library untuk mengolah data teks format JSON
#include <Preferences.h>   // Library untuk menyimpan setting di memori ESP32 (agar tidak hilang saat mati lampu)
#include <vector>          // Library untuk membuat daftar dinamis (List)
#include "WaterLevel.h"    // File tambahan buatan sendiri untuk sensor level air (Ultrasonic)

Preferences prefs; // Membuat objek 'prefs' untuk menyimpan setting

// ==========================================================================================
// 2. KONFIGURASI (SETTING)
// ==========================================================================================
// Bagian ini HARUS disesuaikan dengan milikmu sendiri.
#define WIFI_SSID "MatthewdanLaser"                                                       // Nama WiFi kamu
#define WIFI_PASSWORD "ProjectThesis"                                                     // Password WiFi kamu
#define FIREBASE_HOST "dispenser-dc485-default-rtdb.asia-southeast1.firebasedatabase.app" // Alamat database Firebase
#define FIREBASE_AUTH "DATABASE_SECRET"                                                   // Password rahasia database (Database Secret)
#define DEVICE_ID "DEVICE123"                                                             // Nama alat ini (bisa dirubah jika punya banyak alat)

// Objek-objek untuk komunikasi Firebase & Jam
FirebaseData fbdo;
FirebaseAuth auth;
FirebaseConfig config;
RTC_DS3231 rtc; // Objek jam (Real Time Clock)

// ==========================================================================================
// 3. PIN DEFINITIONS (PENGKABELAN)
// ==========================================================================================
// Menentukan kabel mana yang dipasang ke pin nomor berapa di ESP32.
/* ULTRASONIC SENSOR (Pengukur Ketinggian Air) */
#define TRIG_A 18 // Pin Trigger Tank A (Mengirim suara)
#define ECHO_A 19 // Pin Echo Tank A (Mendengar suara pantulan)
#define TRIG_B 5  // Pin Trigger Tank B
#define ECHO_B 17 // Pin Echo Tank B

// Output (Aktuator/Penggerak)
const uint8_t PUMP1_RELAY_PIN = 27; // Pin untuk Relay Pompa 1
const uint8_t PUMP2_RELAY_PIN = 14; // Pin untuk Relay Pompa 2
const uint8_t CONV_RELAY_PIN = 16;  // Pin untuk Relay Conveyor (Ban berjalan)

// Input (Sensor)
const uint8_t PIN_IR_PUMP1 = 25; // Sensor IR di posisi Pompa 1 (mendeteksi botol)
const uint8_t PIN_IR_PUMP2 = 26; // Sensor IR di posisi Pompa 2
const uint8_t FLOW_PIN = 33;     // Sensor Flowmeter Pompa 1 (menghitung putaran air)
const uint8_t FLOW_PIN2 = 32;    // Sensor Flowmeter Pompa 2

// Setting Logika (TRUE/FALSE)
const uint8_t PUMP1_MANUAL = false;
const uint8_t PUMP2_MANUAL = false;
const bool IR_ACTIVE_LOW = true;    // Apakah sensor IR aktif saat sinyal LOW (0 Volt)? Ya.
const bool RELAY_ACTIVE_LOW = true; // Apakah Relay nyala saat sinyal LOW? Ya (Kebanyakan relay module aktif LOW).

// ==========================================================================================
// 4. GLOBAL VARIABLES (DATA SEMENTARA)
// ==========================================================================================
// Variabel ini "hidup" selama alat menyala untuk menyimpan status terkini.

// Kalibrasi (Agar takaran air pas)
double ml_per_ms_p1 = 0.010; // Kecepatan pompa 1 (ml per milidetik) - untuk mode waktu
double ml_per_ms_p2 = 0.010; // Kecepatan pompa 2
int32_t cut_ahead_ms = 120;  // Waktu berhenti lebih awal agar tidak tumpah (karena inersia air)
float pulsesPerMl = 4.85f;   // Berapa pulsa sensor flow untuk 1 ml air (Pompa 1)
float pulsesPerMl2 = 4.85f;  // Berapa pulsa sensor flow untuk 1 ml air (Pompa 2)

// Status Pompa (Nyala/Mati)
bool lastPump1State = false;
bool lastPump2State = false;

// Penghitung Flowmeter (Volatile karena diubah oleh Interrupt mendadak)
volatile uint32_t flowPulseCount = 0;
volatile uint32_t flowPulseCount2 = 0;
volatile bool pumpBusy = false;

// ==========================================================================================
// 5. STRUKTUR DATA (DATA TYPES)
// ==========================================================================================
// Kita membuat tipe data baru bernama 'Schedule' untuk menyimpan data jadwal dengan rapi.
struct Schedule
{
    String id;           // ID unik di Firebase
    String categoryName; // Nama kategori (misal: "Paket Kecil")
    uint8_t enabled;     // 1 = Aktif, 0 = Mati
    uint8_t hour;        // Jam (0-23)
    uint8_t minute;      // Menit (0-59)
    uint8_t dowMask;     // Masker Hari (Bitmask: Senin, Selasa, dst.)
    uint16_t volA;       // Volume air A (ml)
    uint16_t volB;       // Volume air B (ml)
    uint16_t count;      // Jumlah botol yang ingin diproduksi
    String liquidNameA;  // Nama cairan A (misal: "Sirup")
    String liquidNameB;  // Nama cairan B (misal: "Air")
    int32_t lastRunYMD;  // Tanggal terakhir jalan (agar tidak jalan 2x sehari)
};

std::vector<Schedule> schedules; // List (Daftar) untuk menampung banyak jadwal sekaligus

// Status Produksi (Sedang bikin botol atau tidak?)
bool productionActive = false;
uint16_t targetBottleCount = 0; // Target total botol
uint16_t bottleCounter = 0;     // Botol yang sudah selesai
uint16_t volumeAFromFirebase = 0;
uint16_t volumeBFromFirebase = 0;
String categoryNameFromFirebase = "";
String liquidNameAFromFirebase = "Liquid A";
String liquidNameBFromFirebase = "Liquid B";
bool finishingConveyorRun = false;                // Mode mengosongkan conveyor di akhir
unsigned long finishingStartMs = 0;               // Waktu mulai finishing
const unsigned long FINISHING_DURATION_MS = 5000; // Lama conveyor jalan di akhir (5 detik)

// Tahapan Botol (State Machine)
enum BottleState
{
    WAIT_P1,  // Menunggu di Pompa 1
    DONE_P1,  // Selesai Pompa 1
    DONE_BOTH // Selesai Semua
};
BottleState bottleState = WAIT_P1;

String devicePath = "/dispenser/" + String(DEVICE_ID); // Alamat folder alat ini di Firebase

// Timer (Untuk melakukan cek berkala tanpa menghentikan program)
unsigned long lastPowerCheck = 0;
unsigned long lastCalibCheck = 0;
unsigned long lastScheduleCheck = 0;
unsigned long lastIRDebug = 0;
const unsigned long POWER_CHECK_INTERVAL = 1000;     // Cek tombol power tiap 1 detik
const unsigned long CALIB_CHECK_INTERVAL = 2000;     // Cek kalibrasi tiap 2 detik
const unsigned long SCHEDULE_CHECK_INTERVAL = 10000; // Cek jadwal tiap 10 detik (seharusnya 1 menit)
const unsigned long IR_DEBUG_INTERVAL = 1000;        // Print status IR tiap 1 detik

bool debugIRMode = false; // Mode tes sensor IR

// ==========================================================================================
// 6. FUNGSI PEMBANTU (HELPER FUNCTIONS)
// ==========================================================================================

// Ini dipanggil OTOMATIS saat sensor flowmeter berputar (Interrupt)
void IRAM_ATTR flowPulseISR() { flowPulseCount++; }   // Tambah hitungan pompa 1
void IRAM_ATTR flowPulseISR2() { flowPulseCount2++; } // Tambah hitungan pompa 2

// Fungsi simpel untuk menyalakan/mematikan relay dengan logika yang benar (Active Low/High)
inline void pump1RelayOn() { digitalWrite(PUMP1_RELAY_PIN, RELAY_ACTIVE_LOW ? LOW : HIGH); }
inline void pump1RelayOff() { digitalWrite(PUMP1_RELAY_PIN, RELAY_ACTIVE_LOW ? HIGH : LOW); }
inline void pump2RelayOn() { digitalWrite(PUMP2_RELAY_PIN, RELAY_ACTIVE_LOW ? LOW : HIGH); }
inline void pump2RelayOff() { digitalWrite(PUMP2_RELAY_PIN, RELAY_ACTIVE_LOW ? HIGH : LOW); }
inline void convRelayOn() { digitalWrite(CONV_RELAY_PIN, RELAY_ACTIVE_LOW ? LOW : HIGH); }
inline void convRelayOff() { digitalWrite(CONV_RELAY_PIN, RELAY_ACTIVE_LOW ? HIGH : LOW); }

// ==========================================================================================
// 7. FIREBASE & DATA
// ==========================================================================================

// Fungsi untuk mengambil DATA JADWAL dari Firebase
void loadSchedulesFromFirebase()
{
    // Gunakan vektor sementara agar jika download gagal, jadwal lama TIDAK HILANG.
    std::vector<Schedule> tempSchedules;

    String schedulesPath = devicePath + "/schedules";

    // Hanya print sesekali atau jika debug (opsional), tapi di sini kita biarkan agar user tahu prosesnya
    Serial.println("[FIREBASE] Loading schedules...");

    // Minta data JSON dari Firebase
    if (Firebase.getJSON(fbdo, schedulesPath))
    {
        String rawJson = fbdo.payload();

        // Cek apakah datanya kosong atau rusak
        if (rawJson.length() < 10 || rawJson == "null" || rawJson == "[]")
            return;

        // Parse (terjemahkan) JSON
        DynamicJsonDocument doc(8192);
        DeserializationError error = deserializeJson(doc, rawJson);
        if (error)
        {
            Serial.print("[FIREBASE] JSON parsing failed: ");
            Serial.println(error.c_str());
            return;
        }

        JsonArray arr = doc.as<JsonArray>();

        // Loop untuk membaca setiap jadwal
        for (size_t i = 0; i < arr.size(); i++)
        {
            JsonObject schedObj = arr[i].as<JsonObject>();

            Schedule sched;
            sched.id = String(i);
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

            // LOGIKA PENTING: Preserve State
            // Defaultnya reset (-1), TAPI jika kita punya data lama di index yang sama,
            // salin status 'lastRunYMD' agar tidak jalan 2 kali sehari cuma gara-gara reload.
            sched.lastRunYMD = -1;
            if (i < schedules.size())
            {
                // Kita asumsi index tidak berubah (user tidak hapus jadwal di tengah)
                // Jika ingin lebih aman, bisa cek string comparison categoryName dulu.
                sched.lastRunYMD = schedules[i].lastRunYMD;
            }

            tempSchedules.push_back(sched);

            Serial.print("Loaded Scheduel: ");
            Serial.println(sched.categoryName);
        }

        // SWAP: Update jadwal utama HANYA jika semua berhasil
        schedules = tempSchedules;
        Serial.println("[FIREBASE] Schedules updated successfully (Safe).");
    }
    else
    {
        // JIKA GAGAL (SINYAL JELEK)
        Serial.print("[FIREBASE] Error loading schedules: ");
        Serial.println(fbdo.errorReason());
        Serial.println("[FIREBASE] KEEPING OLD SCHEDULES (Signal Trouble Protection)");
    }
}

// Fungsi untuk setor update ke Firebase
void updateCurrentBottleToFirebase()
{
    // Mengirim angka botol yang sudah jadi
    Firebase.setInt(fbdo, devicePath + "/currentBottle", bottleCounter);
}

void updateStatusToFirebase(bool isRunning)
{
    // Memberitahu Firebase apakah alat sedang jalan atau diam
    Firebase.setBool(fbdo, devicePath + "/status", isRunning);
}

void updatePowerToFirebase(bool powerState)
{
    Firebase.setBool(fbdo, devicePath + "/power", powerState);
}

// ==========================================================================================
// 8. CEK STATUS (POLLING)
// ==========================================================================================

// Cek tombol Power/Start dari Aplikasi
void pollPowerState()
{
    // Cek waktu dulu, jangan terlalu sering (spam)
    if (millis() - lastPowerCheck < POWER_CHECK_INTERVAL)
        return;
    lastPowerCheck = millis();

    // Baca status 'power' dari Firebase
    if (Firebase.getBool(fbdo, devicePath + "/power"))
    {
        bool powerState = fbdo.to<bool>();

        // Jika Power ON tapi produksi belum mulai -> MULAI PRODUKSI
        if (powerState && !productionActive)
        {
            Serial.println("[POWER] Starting production...");
            productionActive = true;
            bottleCounter = 0;
            bottleState = WAIT_P1;

            // Ambil target setting dari Firebase langsung jika start manual
            if (Firebase.getInt(fbdo, devicePath + "/bottleCount"))
                targetBottleCount = fbdo.to<int>();
            if (Firebase.getInt(fbdo, devicePath + "/volumeFilledA"))
                volumeAFromFirebase = fbdo.to<int>();
            if (Firebase.getInt(fbdo, devicePath + "/volumeFilledB"))
                volumeBFromFirebase = fbdo.to<int>();
        }
        // Jika Power OFF tapi produksi sedang jalan -> STOP PRODUKSI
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

// Cek perintah Kalibrasi (Setting akurasi pompa) dari Aplikasi
void pollCalibrationCommands()
{
    if (millis() - lastCalibCheck < CALIB_CHECK_INTERVAL)
        return;
    lastCalibCheck = millis();

    // 1. Cek Apakah ada perintah command? (misal: "RUN_P1")
    if (Firebase.getString(fbdo, devicePath + "/calibration/command"))
    {
        String cmd = fbdo.to<String>();

        if (cmd == "RUN_P1")
        {
            Serial.println("[CALIB] Running Pump 1 (Test 5 Detik)");
            pump1RelayOn();
            delay(5000);
            pump1RelayOff();
            Firebase.setString(fbdo, devicePath + "/calibration/command", "IDLE"); // Reset jadi IDLE
        }
        else if (cmd == "RUN_P2")
        {
            Serial.println("[CALIB] Running Pump 2 (Test 5 Detik)");
            pump2RelayOn();
            delay(5000);
            pump2RelayOff();
            Firebase.setString(fbdo, devicePath + "/calibration/command", "IDLE");
        }
        else if (cmd == "TEST_IR")
        {
            Serial.println("[CALIB] Debug Mode IR ON");
            debugIRMode = true;
            Firebase.setString(fbdo, devicePath + "/calibration/command", "IDLE");
        }
        else if (cmd == "TEST_IR_OFF")
        {
            Serial.println("[CALIB] Debug Mode IR OFF");
            debugIRMode = false;
            Firebase.setString(fbdo, devicePath + "/calibration/command", "IDLE");
        }
        else if (cmd == "TEST_CONV")
        {
            Serial.println("[CALIB] Test Conveyor (5 Detik)");
            convRelayOn();
            delay(5000);
            convRelayOff();
            Firebase.setString(fbdo, devicePath + "/calibration/command", "IDLE");
        }
    }

    // 2. Update Nilai Kalibrasi jika ada perubahan di Firebase
    if (Firebase.getDouble(fbdo, devicePath + "/calibration/ml_per_ms_p1"))
    {
        double newVal = fbdo.to<double>();
        if (newVal != ml_per_ms_p1)
            ml_per_ms_p1 = newVal;
    }
    // ... (kode serupa untuk pump2 dan pulse config) ...
    // Saya persingkat komen disini, tapi logikanya sama: baca firebase -> update variabel lokal.
    if (Firebase.getDouble(fbdo, devicePath + "/calibration/ml_per_ms_p2"))
        ml_per_ms_p2 = fbdo.to<double>();
    if (Firebase.getDouble(fbdo, devicePath + "/calibration/pulse1"))
        pulsesPerMl = fbdo.to<double>();
    if (Firebase.getDouble(fbdo, devicePath + "/calibration/pulse2"))
        pulsesPerMl2 = fbdo.to<double>();
}

void debugIRSensors()
{
    if (!debugIRMode)
        return;
    if (millis() - lastIRDebug < IR_DEBUG_INTERVAL)
        return;
    lastIRDebug = millis();

    // Baca sensor IR dan lapor ke Serial Monitor
    bool ir1 = sampleIRActive(PIN_IR_PUMP1);
    bool ir2 = sampleIRActive(PIN_IR_PUMP2);

    Serial.print("[IR DEBUG] IR1: ");
    Serial.print(ir1 ? "DETECTED" : "clear");
    Serial.print(" | IR2: ");
    Serial.println(ir2 ? "DETECTED" : "clear");
}

void pollScheduleUpdates()
{
    if (millis() - lastScheduleCheck < SCHEDULE_CHECK_INTERVAL)
        return;
    lastScheduleCheck = millis();
    loadSchedulesFromFirebase(); // Reload data jadwal
}

// ==========================================================================================
// 9. LOGIKA INTELIJEN (CORE LOGIC)
// ==========================================================================================

// Fungsi untuk mengeluarkan air sejumlah 'target_ml'
void dispensePump(uint8_t pumpId, double target_ml)
{
    if (pumpId == 1) // POMPA 1
    {
        if (target_ml > 50.0) // Jika volume besar, pakai Flow Sensor
        {
            uint32_t targetPulses = (uint32_t)ceil(target_ml * pulsesPerMl); // Hitung target pulsa
            noInterrupts();
            flowPulseCount = 0;
            interrupts(); // Reset hitungan

            pump1RelayOn(); // NYALAKAN POMPA

            unsigned long startMs = millis();
            // Tunggu sampai target tercapai ATAU timeout 50 detik (biar gak banjir kalau sensor rusak)
            while (flowPulseCount < targetPulses && (millis() - startMs < 50000))
            {
                delay(1);
            }
            pump1RelayOff(); // MATIKAN POMPA
        }
        else // Jika volume kecil, pakai Timer (Waktu)
        {
            long run_ms = (long)round(target_ml / ml_per_ms_p1) - cut_ahead_ms; // Hitung waktu
            pump1RelayOn();
            delay(max(0L, run_ms)); // Tunggu
            pump1RelayOff();
        }
    }
    else if (pumpId == 2) // POMPA 2 (Logika sama persis)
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

// Membaca status IR apakah mendeteksi benda (memperhitungkan Active Low/High)
bool sampleIRActive(uint8_t irPin)
{
    // Jika active low: LOW artinya ada benda. Jika active high: HIGH artinya ada benda.
    return IR_ACTIVE_LOW ? (digitalRead(irPin) == LOW) : (digitalRead(irPin) == HIGH);
}

// Fungsi PENTING: Menunggu botol lewat di depan sensor IR
bool waitForPumpIRTrigger(uint8_t pumpId)
{
    uint8_t irPin = (pumpId == 1) ? PIN_IR_PUMP1 : PIN_IR_PUMP2;

    Serial.print("[IR] Waiting IR");
    Serial.print(pumpId);
    Serial.println(" CLEAR...");

    // 1. Tunggu sampai sensor BERSIH dulu (tidak ada tangan/botol nyangkut)
    unsigned long clearStart = millis();
    while (sampleIRActive(irPin))
    {
        if (millis() - clearStart > 3000)
        { // Kalau 3 detik tertutup terus, error/force clear
            Serial.println("[IR] Stuck ACTIVE, forcing clear (Asumsi sensor kotor)");
            break;
        }
        delay(10);
    }
    delay(100); // Jeda sedikit

    Serial.print("[IR] Waiting IR");
    Serial.print(pumpId);
    Serial.println(" DETECT...");

    // 2. Tunggu sampai ada botol DATANG
    while (true)
    {
        if (sampleIRActive(irPin)) // Ada sesuatu!
        {
            delay(50);                 // Debounce (pastikan bukan noise/gangguan sesaat)
            if (sampleIRActive(irPin)) // Masih ada? Oke valid.
            {
                Serial.print("[IR] IR");
                Serial.print(pumpId);
                Serial.println(" DETECTED!");
                return true;
            }
        }
        pollPowerState(); // Tetap cek tombol power emergency stop saat menunggu

        // Logic tambahan: Kalau user mematikan mesin saat nunggu botol, keluar loop
        if (!productionActive)
            return false;

        delay(20);
    }
}

// LOGIKA UTAMA SATU SIKLUS BOTOL
int processOneBottleRealtime()
{
    // SKENARIO 1: ISI DUA JENIS CAIRAN (Pump 1 + Pump 2)
    if (volumeAFromFirebase > 0 && volumeBFromFirebase > 0)
    {
        // --- STEP 1: PUMP 1 ---
        Serial.println("[PROD] Waiting for bottle at IR1...");
        if (!waitForPumpIRTrigger(1))
            return -1; // Tunggu botol sampai

        convRelayOff(); // Stop conveyor agar botol diam pas di bawah nozzle
        Serial.println("[PROD] Filling Pump1...");
        dispensePump(1, volumeAFromFirebase); // Isi air
        Serial.println("[PROD] Pump1 DONE!");

        // --- STEP 2: PINDAH KE PUMP 2 ---
        convRelayOn(); // Jalan lagi conveyor
        Serial.println("[PROD] Moving to IR2...");
        delay(200);

        Serial.println("[PROD] Waiting for bottle at IR2...");
        if (!waitForPumpIRTrigger(2))
            return -1; // Tunggu botol sampai di sensor 2

        convRelayOff(); // Stop conveyor lagi
        Serial.println("[PROD] Filling Pump2...");
        dispensePump(2, volumeBFromFirebase); // Isi air kedua
        Serial.println("[PROD] Pump2 DONE!");

        convRelayOn(); // Jalan lagi conveyor untuk buang botol
        Serial.println("[PROD] ✓ BOTTLE COMPLETE!");

        return 1; // Sukses
    }

    // SKENARIO 2: HANYA PUMP 1
    else if (volumeAFromFirebase > 0)
    {
        Serial.println("[PROD] Waiting for bottle at IR1 (Pump1 only)...");
        if (!waitForPumpIRTrigger(1))
            return -1;

        convRelayOff();
        dispensePump(1, volumeAFromFirebase);

        convRelayOn();
        Serial.println("[PROD] ✓ BOTTLE COMPLETE!");
        return 1;
    }

    // SKENARIO 3: HANYA PUMP 2
    else if (volumeBFromFirebase > 0)
    {
        Serial.println("[PROD] Waiting for bottle at IR2 (Pump2 only)...");
        if (!waitForPumpIRTrigger(2))
            return -1;

        convRelayOff();
        dispensePump(2, volumeBFromFirebase);

        convRelayOn();
        Serial.println("[PROD] ✓ BOTTLE COMPLETE!");
        return 1;
    }

    return -1; // Error konfigurasi (0 ml)
}

// ==========================================================================================
// 10. SCHEDULER (PENJADWALAN)
// ==========================================================================================

// Fungsi ini mengecek apakah sekarang saatnya menjalankan jadwal otomatis
void checkAndArmProduction()
{
    if (productionActive)
        return; // Kalau lagi kerja, jangan diganggu

    DateTime now = rtc.now();                                           // Cek jam sekarang
    int32_t today = now.year() * 10000 + now.month() * 100 + now.day(); // Contoh: 20241025

    // Loop semua jadwal yang ada
    for (size_t i = 0; i < schedules.size(); i++)
    {
        Schedule &sched = schedules[i];

        if (!sched.enabled)
            continue; // Skip kalau dimatikan
        if (sched.lastRunYMD == today)
            continue; // Skip kalau sudah jalan hari ini

        // Cek Hari (Bitmasking logic)
        // Jika bit hari ini 1, berarti schedule aktif hari ini.
        if (!(sched.dowMask & (1 << now.dayOfTheWeek())))
            continue;

        // Cek Waktu (Catch-up Logic)
        // Hitung total menit dari tengah malam agar perbandingan lebih mudah
        int currentMinutes = now.hour() * 60 + now.minute();
        int schedMinutes = sched.hour * 60 + sched.minute;

        // Jika waktu sekarang < waktu jadwal, berarti BELUM SAATNYA -> Skip
        // Jika waktu sekarang >= waktu jadwal, DAN belum jalan hari ini (cek lastRunYMD diatas) -> JALANKAN (Catch-up)
        if (currentMinutes < schedMinutes)
            continue;

        // Optional: Log jika ini adalah jadwal susulan (telat lebih dari 1 menit)
        if (currentMinutes > schedMinutes + 1)
        {
            Serial.print("[SCHEDULE] ⚠️ Catching up missed schedule from: ");
            Serial.printf("%02d:%02d", sched.hour, sched.minute);
            Serial.println(" (Signal/Power was lost?)");
        }

        // === JADWAL COCOK! EKSEKUSI ===
        Serial.print("[SCHEDULE] 🚀 Triggering: ");
        Serial.println(sched.categoryName);
        Serial.print("[SCHEDULE] Vol A: ");
        Serial.println(sched.volA);

        // Setup Produksi otomatis
        productionActive = true;
        targetBottleCount = sched.count;
        volumeAFromFirebase = sched.volA;
        volumeBFromFirebase = sched.volB;
        categoryNameFromFirebase = sched.categoryName;
        liquidNameAFromFirebase = sched.liquidNameA;
        liquidNameBFromFirebase = sched.liquidNameB;
        bottleCounter = 0;

        // Update Info ke Firebase agar user tahu lagi ngerjain apa
        Firebase.setInt(fbdo, devicePath + "/bottleCount", targetBottleCount);
        Firebase.setInt(fbdo, devicePath + "/volumeFilledA", volumeAFromFirebase);
        Firebase.setInt(fbdo, devicePath + "/volumeFilledB", volumeBFromFirebase);
        Firebase.setString(fbdo, devicePath + "/category", categoryNameFromFirebase);
        Firebase.setString(fbdo, devicePath + "/liquidNameA", liquidNameAFromFirebase);
        Firebase.setString(fbdo, devicePath + "/liquidNameB", liquidNameBFromFirebase);
        Firebase.setInt(fbdo, devicePath + "/currentBottle", 0);

        bottleState = WAIT_P1;

        updateStatusToFirebase(true); // Status: RUNNING
        updatePowerToFirebase(true);

        sched.lastRunYMD = today; // Tandai sudah jalan hari ini
        break;                    // Cukup 1 jadwal triggernya
    }
}

// Reset status "sudah jalan" setiap berganti hari (tengah malam)
void resetScheduleAtMidnight()
{
    static int lastCheckedDay = -1;
    DateTime now = rtc.now();

    if (lastCheckedDay != now.day()) // Tanggal berubah
    {
        Serial.println("[SCHEDULE] 🌅 New day detected - Resetting schedules");
        for (size_t i = 0; i < schedules.size(); i++)
        {
            schedules[i].lastRunYMD = -1; // Reset agar bisa jalan lagi besok
        }
        lastCheckedDay = now.day();
    }
}

// Cek tombol manual di aplikasi (Pompa dipencet manual lewat HP)
void pollpumpUpdates()
{
    if (productionActive)
        return; // Manual pump disable saat produksi

    static unsigned long lastPollManual = 0;
    if (millis() - lastPollManual < 1000)
        return;
    lastPollManual = millis();

    bool remotePump1 = lastPump1State;
    bool remotePump2 = lastPump2State;

    if (Firebase.getBool(fbdo, devicePath + "/pump1"))
        remotePump1 = fbdo.to<bool>();
    if (Firebase.getBool(fbdo, devicePath + "/pump2"))
        remotePump2 = fbdo.to<bool>();

    // Jika status berubah (dari OFF ke ON atau sebaliknya), gerakkan relay
    if (remotePump1 != lastPump1State)
    {
        if (remotePump1)
            pump1RelayOn();
        else
            pump1RelayOff();
        lastPump1State = remotePump1;
    }
    if (remotePump2 != lastPump2State)
    {
        if (remotePump2)
            pump2RelayOn();
        else
            pump2RelayOff();
        lastPump2State = remotePump2;
    }
}

// ==========================================================================================
// 11. SETUP (PERSIAPAN AWAL)
// ==========================================================================================
void setup()
{
    Serial.begin(115200); // Mulai komunikasi Serial
    delay(200);

    Serial.println("=== ESP32 Auto Dispenser Starting ===");

    // Setting mode PIN (Input/Output)
    pinMode(PUMP1_RELAY_PIN, OUTPUT);
    pinMode(PUMP2_RELAY_PIN, OUTPUT);
    pinMode(CONV_RELAY_PIN, OUTPUT);
    pinMode(PIN_IR_PUMP1, INPUT);
    pinMode(PIN_IR_PUMP2, INPUT);
    pinMode(FLOW_PIN, INPUT_PULLUP);
    pinMode(FLOW_PIN2, INPUT_PULLUP);

    // Matikan semua di awal agar aman
    pump1RelayOff();
    pump2RelayOff();
    convRelayOff();

    // Pasang sensor flowmeter ke interrupt
    attachInterrupt(digitalPinToInterrupt(FLOW_PIN), flowPulseISR, RISING);
    attachInterrupt(digitalPinToInterrupt(FLOW_PIN2), flowPulseISR2, RISING);

    // Konek WiFi
    Serial.println("\n[WIFI] Connecting...");
    WiFi.setAutoReconnect(true); // Auto reconnect jika putus
    WiFi.persistent(true);       // Simpan setting
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
    while (WiFi.status() != WL_CONNECTED)
    {
        delay(500);
        Serial.print(".");
    }
    Serial.println("\n[WIFI] ✓ Connected!");

    // Setup Firebase
    config.host = FIREBASE_HOST;
    config.signer.tokens.legacy_token = FIREBASE_AUTH;
    config.timeout.serverResponse = 10 * 1000;
    Firebase.begin(&config, &auth);
    Firebase.reconnectWiFi(true);

    // Cek RTC (Jam)
    if (!rtc.begin())
        Serial.println("[RTC] ✗ Failed!");
    else
        Serial.println("[RTC] ✓ OK");

    // Load jadwal awal
    loadSchedulesFromFirebase();

    Serial.println("[SETUP] ✓ READY!");
}

// ==========================================================================================
// 12. LOOP (PROGRAM UTAMA / PERULANGAN)
// ==========================================================================================
void loop()
{
    // 1. Cek sensor & timer background task
    debugIRSensors();
    resetScheduleAtMidnight();
    pollPowerState();
    pollCalibrationCommands();
    pollScheduleUpdates();

    // 2. Cek Manual Control (Jika tidak sedang produksi otomatis)
    if (!productionActive)
    {
        pollpumpUpdates();
    }

    // 3. Cek Scheduler (Apakah saatnya produksi otomatis?)
    checkAndArmProduction();

    // 4. LOGIKA PRODUKSI UTAMA
    if (productionActive)
    {
        // Safety: Pastikan pompa manual mati saat otomatis jalan
        if (lastPump1State || lastPump2State)
        {
            pump1RelayOff();
            pump2RelayOff();
            lastPump1State = false;
            lastPump2State = false;
        }

        // Cek apakah target jumlah botol sudah tercapai?
        if (bottleCounter >= targetBottleCount)
        {
            // Sudah selesai semua botol! Jalan conveyor sebentar untuk membuang botol terakhir.
            if (!finishingConveyorRun)
            {
                Serial.println("[PROD] All bottles done! Clearing conveyor...");
                finishingConveyorRun = true;
                finishingStartMs = millis();
                convRelayOn();
            }
            // Tunggu 5 detik, lalu matikan semua.
            if (millis() - finishingStartMs >= FINISHING_DURATION_MS)
            {
                Serial.println("[PROD] ✓ JOB COMPLETED!");
                convRelayOff();
                productionActive = false;
                finishingConveyorRun = false;
                updateStatusToFirebase(false);
                updatePowerToFirebase(false);
            }
        }
        else
        {
            // Belum selesai, lanjut proses botol.

            // Nyalakan conveyor jika mati (untuk mencari botol)
            bool convIsOn = (digitalRead(CONV_RELAY_PIN) == (RELAY_ACTIVE_LOW ? LOW : HIGH));
            if (!convIsOn)
            {
                convRelayOn();
                Serial.println("[PROD] Conveyor running, searching for bottle...");
                delay(100);
            }

            // Jalankan proses 1 botol
            int res = processOneBottleRealtime();

            if (res == 1) // Sukses 1 botol
            {
                bottleCounter++;
                Serial.print("[PROD] Count: ");
                Serial.println(bottleCounter);
                updateCurrentBottleToFirebase();
                delay(500);
            }
            else if (res < 0) // Error
            {
                Serial.println("[PROD] ✗ Error detected - Stopping.");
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
        // Jika IDLE (tidak produksi), pastikan conveyor mati
        convRelayOff();
    }

    // 5. Update Water Level Tank (Ultrasonic) ke Firebase
    static unsigned long lastWL = 0;
    if (millis() - lastWL >= 5000)
    { // Ubah dari 500ms ke 5000ms (5 detik) agar tidak membebani WiFi
        updateWaterLevelTank(fbdo, devicePath, TRIG_A, ECHO_A, TRIG_B, ECHO_B);
        lastWL = millis();
    }

    delay(10); // Istirahat sejenak agar CPU tidak panas/hang
}