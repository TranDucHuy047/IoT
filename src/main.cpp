#include <Arduino.h>
#include <HardwareSerial.h>
#include "WiFi.h"
#include "PubSubClient.h"
#include "ESP32Servo.h"
#include "DHT.h"
#include <math.h>

// --- Cấu hình Mạng & MQTT Broker ---
const char* ssid = "Wokwi-GUEST";
const char* password = "";
const char* mqtt_server = "broker.hivemq.com";
const int mqtt_port = 1883;

// --- Danh sách Topic MQTT ---
const char* topic_temp    = "smart_clothesline/sensor/temp";
const char* topic_hum     = "smart_clothesline/sensor/hum";
const char* topic_light   = "smart_clothesline/sensor/light";
const char* topic_rain    = "smart_clothesline/sensor/rain";
const char* topic_clothes = "smart_clothesline/status/clothes";
const char* topic_servo   = "smart_clothesline/status/servo";
const char* topic_mode    = "smart_clothesline/status/mode";
const char* topic_control = "smart_clothesline/control";

// --- Chân phần cứng ---
#define DHTPIN 4
#define DHTTYPE DHT22
#define LDR_PIN 34
#define RAIN_SENSOR_PIN 14    
#define CLOTHES_SENSOR_PIN 27
#define SERVO_PIN 18

#define SERVO_OPEN 90         // Góc 90: Kéo giàn phơi ra ngoài
#define SERVO_CLOSE 0         // Góc 0: Thu giàn phơi vào trong

DHT dht(DHTPIN, DHTTYPE);
Servo myServo;
WiFiClient espClient;
PubSubClient client(espClient);

bool isRaining = false;
bool isBadWeather = false;
bool isRetracted = false;
bool isAutoMode = true;
bool hasClothes = true;

bool lastRainReading = false;
unsigned long rainChangeTime = 0;
const unsigned long RAIN_DEBOUNCE = 200;

bool lastClothesReading = true;
unsigned long clothesChangeTime = 0;
const unsigned long CLOTHES_DEBOUNCE = 200;

unsigned long lastMsg = 0;
unsigned long lastReconnectAttempt = 0;
unsigned long lastWifiAttempt = 0;
const unsigned long SENSOR_INTERVAL = 2000;

float adcToLux(int rawADC) {
  if (rawADC <= 0) rawADC = 1;
  if (rawADC >= 4095) rawADC = 4094;
  float voltage = rawADC * (3.3 / 4095.0);
  float resistance = 10000.0 * (3.3 / voltage - 1.0);
  if (resistance <= 0) resistance = 1;
  return pow(350000.0 / resistance, 1.4);
}

void publishStatus() {
  if (!client.connected()) return;
  client.publish(topic_rain, isRaining ? "CO" : "KHONG", true);
  client.publish(topic_clothes, hasClothes ? "CO" : "KHONG", true);
  client.publish(topic_servo, isRetracted ? "THU_VAO" : "KEO_RA", true);
  client.publish(topic_mode, isAutoMode ? "AUTO" : "MANUAL", true);
}

void moveClothesline(bool retract, const char* reason) {
  isRetracted = retract;
  myServo.write(retract ? SERVO_CLOSE : SERVO_OPEN);
  Serial.printf("=> [%s] %s gian phoi.\n", reason, retract ? "THU" : "MO");
}

void mqttCallback(char* topic, byte* payload, unsigned int length) {
  String message = "";
  for (unsigned int i = 0; i < length; i++) {
    message += (char)payload[i];
  }
  Serial.println("\n[MQTT_RX] Nhan lenh: " + message);

  if (String(topic) == topic_control) {
    if (message == "CLOSE") {
      isAutoMode = false;
      if (!isRetracted) {
        moveClothesline(true, "Thu cong: Nguoi dung dong");
      }
      publishStatus();
    } 
    else if (message == "OPEN") {
      if (isRaining) {
        Serial.println("=> [CANH BAO AN TOAN] Dang co mua! Tu choi mo gian phoi de bao ve quan ao.");
        publishStatus();
      } else {
        isAutoMode = false;
        if (isRetracted) {
          moveClothesline(false, "Thu cong: Nguoi dung mo");
        }
        publishStatus();
      }
    } 
    else if (message == "AUTO") {
      isAutoMode = true;
      Serial.println("=> [HE THONG] Chuyen ve che do TU DONG.");
      if (hasClothes) {
        bool shouldRetract = isRaining || isBadWeather;
        if (shouldRetract && !isRetracted) {
          moveClothesline(true, isRaining ? "Tu dong: Phat hien mua" : "Tu dong: Thoi tiet am u");
        } else if (!shouldRetract && isRetracted) {
          moveClothesline(false, "Tu dong: Thoi tiet dep");
        }
      } else {
        Serial.println("=> [HE THONG] Gian trong khong co quan ao - Giu nguyen vi tri hien tai.");
      }
      publishStatus();
    }
  }
}

void setup_wifi() {
  Serial.println("\nDang ket noi Wi-Fi...");
  WiFi.mode(WIFI_STA);
  WiFi.persistent(false);
  WiFi.setAutoReconnect(true);
  WiFi.begin(ssid, password, 6);

  int retries = 0;
  while (WiFi.status() != WL_CONNECTED && retries < 20) {
    delay(250);
    Serial.print(".");
    retries++;
  }

  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("\n=> Wi-Fi da ket noi! IP: " + WiFi.localIP().toString());
  } else {
    Serial.println("\n=> Khong co Wi-Fi! Chay che do Offline.");
  }
}

void setup() {
  Serial.begin(115200);
  delay(1000);
  Serial.println("\n=================================");
  Serial.println(">>> HE THONG KHOI DONG THANH CONG! <<<");
  Serial.println("=================================");

  dht.begin();
  pinMode(LDR_PIN, INPUT);
  pinMode(RAIN_SENSOR_PIN, INPUT_PULLUP);
  pinMode(CLOTHES_SENSOR_PIN, INPUT_PULLUP);

  ESP32PWM::allocateTimer(0);
  myServo.setPeriodHertz(50);
  myServo.attach(SERVO_PIN, 500, 2400);

  isRaining = (digitalRead(RAIN_SENSOR_PIN) == LOW);
  lastRainReading = isRaining;
  hasClothes = (digitalRead(CLOTHES_SENSOR_PIN) == LOW);
  lastClothesReading = hasClothes;
  isRetracted = false; 
  myServo.write(SERVO_OPEN);

  setup_wifi();
  client.setServer(mqtt_server, mqtt_port);
  client.setCallback(mqttCallback);
  client.setSocketTimeout(2);
  client.setKeepAlive(30);
}

void loop() {
  unsigned long now = millis();

  // 1. Kiem tra mua khan cap
  bool reading = (digitalRead(RAIN_SENSOR_PIN) == LOW);
  if (reading != lastRainReading) {
    lastRainReading = reading;
    rainChangeTime = now;
  }
  if ((now - rainChangeTime) > RAIN_DEBOUNCE) {
    if (reading != isRaining) {
      isRaining = reading;
      publishStatus();
    }
  }

  // 2. Kiem tra cam bien quan ao tren gian
  bool clothesReading = (digitalRead(CLOTHES_SENSOR_PIN) == LOW);
  if (clothesReading != lastClothesReading) {
    lastClothesReading = clothesReading;
    clothesChangeTime = now;
  }
  if ((now - clothesChangeTime) > CLOTHES_DEBOUNCE) {
    if (clothesReading != hasClothes) {
      hasClothes = clothesReading;
      Serial.printf("=> [CAM BIEN] Quan ao tren gian: %s\n", hasClothes ? "CO" : "KHONG");
      publishStatus();
    }
  }

  // 3. Doc cam bien dinh ky
  if (now - lastMsg >= SENSOR_INTERVAL) {
    lastMsg = now;

    float temp = dht.readTemperature();
    float hum = dht.readHumidity();
    int rawLight = analogRead(LDR_PIN);
    float lux = adcToLux(rawLight);

    // Mô phỏng dao động vật lý tự nhiên của môi trường (Natural atmospheric micro-variation & ADC thermal noise)
    // Giúp đồ thị thời gian thực phản ánh đúng bản chất dao động sóng liên tục của cảm biến ngoài đời thực
    if (!isnan(temp)) {
      temp += (random(-2, 3)) * 0.1f; // dao động nhẹ ±0.1°C ~ ±0.2°C
    }
    if (!isnan(hum)) {
      hum += (random(-4, 5)) * 0.1f;  // dao động nhẹ ±0.2% ~ ±0.4%
    }
    lux = max(5.0f, lux + (random(-25, 26)) * 0.1f); // dao động nhẹ ±1 ~ ±2.5 lux

    if (!isnan(hum) && hum > 85.0 && (lux <= 100.0 || rawLight <= 1500)) {
      isBadWeather = true;
    } else {
      isBadWeather = false;
    }

    Serial.printf("Che do: %s | Nhiet: %.1fC | Am: %.1f%% | Sang: %.1f lux | Mua: %s | Quan ao: %s\n",
                  isAutoMode ? "TU_DONG" : "THU_CONG", temp, hum, lux,
                  isRaining ? "CO" : "KHONG", hasClothes ? "CO" : "KHONG");

    if (client.connected()) {
      char buf[16];
      if (!isnan(temp)) {
        snprintf(buf, sizeof(buf), "%.1f", temp);
        client.publish(topic_temp, buf, true);
      }
      if (!isnan(hum)) {
        snprintf(buf, sizeof(buf), "%.1f", hum);
        client.publish(topic_hum, buf, true);
      }
      snprintf(buf, sizeof(buf), "%.1f", lux);
      client.publish(topic_light, buf, true);
      publishStatus();
    }
  }

  // 4. Logic thu/keo gian phoi:
  if (isAutoMode) {
    // Neu khong co quan ao tren gian, che do tu dong se giu nguyen gian phoi tai vi tri hien tai
    if (hasClothes) {
      if (isRaining) {
        if (!isRetracted) {
          moveClothesline(true, "Mua khan cap (Bao ve quan ao)");
          publishStatus();
        }
      } else if (isBadWeather && !isRetracted) {
        moveClothesline(true, "Thoi tiet am u / xau");
        publishStatus();
      } else if (!isBadWeather && isRetracted) {
        moveClothesline(false, "Thoi tiet kho rao, co nang");
        publishStatus();
      }
    }
  } else {
    // Che do thu cong (Manual):
    // Uu tien an toan: Neu co quan ao va troi mua thi bao ve quan ao
    if (isRaining && hasClothes && !isRetracted) {
      moveClothesline(true, "Mua khan cap (Uu tien an toan)");
      publishStatus();
    }
  }

  // 4. Duy tri ket noi Mang & MQTT
  if (WiFi.status() != WL_CONNECTED) {
    if (now - lastWifiAttempt > 10000) {
      lastWifiAttempt = now;
      WiFi.reconnect();
    }
  } else if (!client.connected()) {
    if (now - lastReconnectAttempt > 5000) {
      lastReconnectAttempt = now;
      char clientId[32];
      snprintf(clientId, sizeof(clientId), "ESP32-SmartClothesline-%04lu", random(0, 10000));
      if (client.connect(clientId)) {
        Serial.println("MQTT Ket noi thanh cong!");
        client.subscribe(topic_control);
        publishStatus();
      }
    }
  } else {
    client.loop();
  }
}