/*
  ESP32-CAM strommalerkamera

  Funksjoner:
  - Wi-Fi konfigureres fra mobil via kortets midlertidige Wi-Fi-nett.
  - Sender bilder automatisk med et intervall som kan settes fra Telegram.
  - Telegram-kommandoen /photo tar bilde med en gang.
  - Alle sendte bilder beholdes i Telegram-chatten.
  - Forste eier aktiverer boten med /claim <CLAIM_CODE>.

  Kort: AI Thinker ESP32-CAM / ESP32-CAM V2 med OV3660

  Arduino IDE:
  - Kort: AI Thinker ESP32-CAM
  - Partition Scheme: Huge APP (3MB No OTA/1MB SPIFFS)
  - Biblioteker: UniversalTelegramBot og ArduinoJson
  - WebServer, Preferences og esp_camera folger med ESP32-kortpakken.
*/

#include <Arduino.h>
#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <UniversalTelegramBot.h>
#include <WebServer.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include "esp_camera.h"
#include "time.h"

// -----------------------------------------------------------------------------
// DETTE MA ENDRES FOR OPPLASTING
// -----------------------------------------------------------------------------

// Hentes fra @BotFather i Telegram. Ikke del tokenet med andre.
const char *BOT_TOKEN = "8938348501:AAE_XPJFh2-ssSJuzZq2YZwTG3szWd4ose4";

// Privat kode for a knytte din Telegram-chat til kameraet.
// Bytt til din egen tilfeldige kode for du laster opp programmet.
const char *CLAIM_CODE = "8282";

// Brukes dersom det ikke allerede er lagret et nett fra oppsettssiden.
const char *DEFAULT_WIFI_SSID = "FullFart";
const char *DEFAULT_WIFI_PASSWORD = "BJOKRI er best!";

// Dersom lagret Wi-Fi ikke virker, lager kameraet dette midlertidige nettet.
// Koble mobilen til nettet og apne http://10.0.0.1 i nettleseren.
const char *SETUP_AP_NAME = "STROMMALER-OPPSETT";
const char *SETUP_AP_PASSWORD = "BJOKRI er best!!";

// Standard er ett automatisk bilde per dogn. Kan endres med /interval.
constexpr uint32_t DEFAULT_AUTO_PHOTO_INTERVAL_MINUTES = 24 * 60;
constexpr uint32_t MIN_AUTO_PHOTO_INTERVAL_MINUTES = 1;
constexpr uint32_t MAX_AUTO_PHOTO_INTERVAL_MINUTES = 30 * 24 * 60;

// Standard for fotolampen. Kan endres med /flash.
constexpr bool DEFAULT_FLASH_ENABLED = true;

// -----------------------------------------------------------------------------
// AI Thinker ESP32-CAM / OV3660 pinout
// -----------------------------------------------------------------------------

#define PWDN_GPIO_NUM 32
#define RESET_GPIO_NUM -1
#define XCLK_GPIO_NUM 0
#define SIOD_GPIO_NUM 26
#define SIOC_GPIO_NUM 27

#define Y9_GPIO_NUM 35
#define Y8_GPIO_NUM 34
#define Y7_GPIO_NUM 39
#define Y6_GPIO_NUM 36
#define Y5_GPIO_NUM 21
#define Y4_GPIO_NUM 19
#define Y3_GPIO_NUM 18
#define Y2_GPIO_NUM 5
#define VSYNC_GPIO_NUM 25
#define HREF_GPIO_NUM 23
#define PCLK_GPIO_NUM 22

constexpr int FLASH_LED_PIN = 4;

// POSIX-tidssone for Norge: CET/CEST med automatisk sommertid.
const char *NORWAY_TZ = "CET-1CEST,M3.5.0,M10.5.0/3";

WiFiClientSecure secureClient;
WiFiClientSecure telegramPollClient;
UniversalTelegramBot bot(BOT_TOKEN, secureClient);
Preferences preferences;
WebServer setupServer(80);

String ownerChatId;
camera_fb_t *frameBuffer = nullptr;
bool frameDataAvailable = false;
bool setupCredentialsReceived = false;
bool cameraReady = false;
bool flashEnabled = DEFAULT_FLASH_ENABLED;
uint8_t flashStrengthPercent = 100;

uint32_t autoPhotoIntervalMinutes = DEFAULT_AUTO_PHOTO_INTERVAL_MINUTES;
uint32_t lastAutoPhotoEpoch = 0;

unsigned long lastBotPollMs = 0;
unsigned long lastWiFiRetryMs = 0;
unsigned long lastTelegramHeartbeatMs = 0;
long lastTelegramUpdateId = 0;

constexpr unsigned long BOT_POLL_INTERVAL_MS = 4000;
constexpr unsigned long WIFI_RETRY_INTERVAL_MS = 30000;
constexpr unsigned long WIFI_CONNECT_TIMEOUT_MS = 20000;
constexpr unsigned long SETUP_AP_RETRY_INTERVAL_MS = 5UL * 60UL * 1000UL;
constexpr unsigned long TELEGRAM_HEARTBEAT_INTERVAL_MS = 30000;

// Callbackene brukes av UniversalTelegramBot nar JPEG-bufferet sendes.
bool isMoreFrameDataAvailable() {
  if (!frameDataAvailable) {
    return false;
  }

  frameDataAvailable = false;
  return true;
}

byte *getFrameBuffer() {
  return frameBuffer == nullptr ? nullptr : frameBuffer->buf;
}

int getFrameBufferLength() {
  return frameBuffer == nullptr ? 0 : static_cast<int>(frameBuffer->len);
}

void wifiEvent(arduino_event_t *event) {
  switch (event->event_id) {
    case ARDUINO_EVENT_WIFI_STA_GOT_IP:
      Serial.print("Wi-Fi tilkoblet. IP: ");
      Serial.println(WiFi.localIP());
      break;

    case ARDUINO_EVENT_WIFI_STA_DISCONNECTED:
      Serial.println("Wi-Fi frakoblet");
      break;

    default:
      break;
  }
}

void showWiFiSetupPage() {
  const char page[] PROGMEM = R"HTML(
<!doctype html>
<html lang="no">
<head>
  <meta charset="utf-8">
  <meta name="viewport" content="width=device-width,initial-scale=1">
  <title>Strommaler Wi-Fi</title>
  <style>
    body{font-family:Arial,sans-serif;max-width:420px;margin:40px auto;padding:0 18px}
    label{display:block;margin-top:18px}input{box-sizing:border-box;width:100%;padding:12px;margin-top:6px}
    button{width:100%;padding:13px;margin-top:24px}
  </style>
</head>
<body>
  <h1>Koble til Wi-Fi</h1>
  <p>Skriv inn navnet og passordet til et 2,4 GHz-nett.</p>
  <form method="post" action="/save">
    <label>Nettverksnavn (SSID)<input name="ssid" required maxlength="32"></label>
    <label>Wi-Fi-passord<input name="password" type="password" maxlength="64"></label>
    <button type="submit">Lagre og koble til</button>
  </form>
</body>
</html>)HTML";

  setupServer.sendHeader("Cache-Control", "no-store");
  setupServer.send(200, "text/html; charset=utf-8", page);
}

void saveWiFiSetup() {
  String ssid = setupServer.arg("ssid");
  const String password = setupServer.arg("password");
  ssid.trim();

  if (ssid.length() == 0) {
    setupServer.send(400, "text/plain; charset=utf-8",
                     "Nettverksnavn mangler. Ga tilbake og prov igjen.");
    return;
  }

  preferences.putString("wifi_ssid", ssid);
  preferences.putString("wifi_pass", password);
  setupServer.send(200, "text/html; charset=utf-8",
                   "<h1>Lagret</h1><p>Kameraet prover a koble til. "
                   "Du kan lukke denne siden.</p>");
  setupCredentialsReceived = true;
}

void startWiFiSetupPortal() {
  setupCredentialsReceived = false;
  WiFi.setAutoReconnect(false);
  WiFi.disconnect(true, false);
  WiFi.mode(WIFI_OFF);
  delay(750);

  // Bruk ren AP-modus under oppsett. Dette sikrer at DHCP-serveren starter
  // uten at en mislykket STA-tilkobling forstyrrer nettverksgrensesnittet.
  WiFi.mode(WIFI_AP);
  delay(250);

  const IPAddress apIp(10, 0, 0, 1);
  const IPAddress subnet(255, 255, 255, 0);
  if (!WiFi.softAPConfig(apIp, apIp, subnet)) {
    Serial.println("Kunne ikke konfigurere IP/DHCP for oppsettsnettet");
    delay(3000);
    return;
  }

  if (!WiFi.softAP(SETUP_AP_NAME, SETUP_AP_PASSWORD, 1, 0, 4)) {
    Serial.println("Kunne ikke starte oppsettsnettet");
    delay(3000);
    return;
  }
  delay(500);

  static bool routesConfigured = false;
  if (!routesConfigured) {
    setupServer.on("/", HTTP_GET, showWiFiSetupPage);
    setupServer.on("/save", HTTP_POST, saveWiFiSetup);
    setupServer.onNotFound(showWiFiSetupPage);
    routesConfigured = true;
  }

  setupServer.begin();
  Serial.println();
  Serial.println("Fant ikke et fungerende lagret Wi-Fi.");
  Serial.print("Koble mobilen til: ");
  Serial.println(SETUP_AP_NAME);
  Serial.print("Passord: ");
  Serial.println(SETUP_AP_PASSWORD);
  Serial.print("Oppsettsadresse: http://");
  Serial.println(WiFi.softAPIP());
  Serial.print("Prover lagret Wi-Fi igjen om ");
  Serial.print(SETUP_AP_RETRY_INTERVAL_MS / 60000);
  Serial.println(" minutter.");

  const unsigned long setupStartedAt = millis();
  while (!setupCredentialsReceived &&
         millis() - setupStartedAt < SETUP_AP_RETRY_INTERVAL_MS) {
    setupServer.handleClient();
    delay(10);
  }

  if (setupCredentialsReceived) {
    // Gi nettleseren tid til a motta bekreftelsen for AP-et stoppes.
    delay(1000);
  } else {
    Serial.println("Oppsettsperioden er over. Prover lagret Wi-Fi igjen.");
  }

  setupServer.stop();
  WiFi.softAPdisconnect(true);
  delay(300);
}

bool connectToSavedWiFi() {
  const String ssid =
      preferences.getString("wifi_ssid", DEFAULT_WIFI_SSID);
  const String password =
      preferences.getString("wifi_pass", DEFAULT_WIFI_PASSWORD);

  if (ssid.length() == 0) {
    return false;
  }

  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(ssid.c_str(), password.c_str());

  Serial.print("Forsoker Wi-Fi ");
  Serial.print(ssid);
  const unsigned long start = millis();
  while (WiFi.status() != WL_CONNECTED &&
         millis() - start < WIFI_CONNECT_TIMEOUT_MS) {
    Serial.print('.');
    delay(500);
  }
  Serial.println();

  return WiFi.status() == WL_CONNECTED;
}

void connectToWiFi() {
  WiFi.onEvent(wifiEvent);

  while (!connectToSavedWiFi()) {
    startWiFiSetupPortal();
  }

  // Stabiliser store JPEG-opplastinger; kortet skal sta pa fast strom.
  WiFi.setSleep(false);
}

bool initializeCamera() {
  camera_config_t config = {};
  config.ledc_channel = LEDC_CHANNEL_0;
  config.ledc_timer = LEDC_TIMER_0;
  config.pin_d0 = Y2_GPIO_NUM;
  config.pin_d1 = Y3_GPIO_NUM;
  config.pin_d2 = Y4_GPIO_NUM;
  config.pin_d3 = Y5_GPIO_NUM;
  config.pin_d4 = Y6_GPIO_NUM;
  config.pin_d5 = Y7_GPIO_NUM;
  config.pin_d6 = Y8_GPIO_NUM;
  config.pin_d7 = Y9_GPIO_NUM;
  config.pin_xclk = XCLK_GPIO_NUM;
  config.pin_pclk = PCLK_GPIO_NUM;
  config.pin_vsync = VSYNC_GPIO_NUM;
  config.pin_href = HREF_GPIO_NUM;
  config.pin_sccb_sda = SIOD_GPIO_NUM;
  config.pin_sccb_scl = SIOC_GPIO_NUM;
  config.pin_pwdn = PWDN_GPIO_NUM;
  config.pin_reset = RESET_GPIO_NUM;
  config.xclk_freq_hz = 20000000;
  config.pixel_format = PIXFORMAT_JPEG;
  config.grab_mode = CAMERA_GRAB_WHEN_EMPTY;

  if (psramFound()) {
    config.frame_size = FRAMESIZE_UXGA;  // 1600 x 1200
    config.jpeg_quality = 10;
    // Ett buffer er mer stabilt for enkeltbilder enn kontinuerlig streaming.
    config.fb_count = 1;
    config.fb_location = CAMERA_FB_IN_PSRAM;
  } else {
    config.frame_size = FRAMESIZE_SVGA;  // 800 x 600
    config.jpeg_quality = 12;
    config.fb_count = 1;
    config.fb_location = CAMERA_FB_IN_DRAM;
  }
  const esp_err_t result = esp_camera_init(&config);
  if (result != ESP_OK) {
    Serial.printf("Kameraoppstart feilet: 0x%x\n", result);
    return false;
  }

  sensor_t *sensor = esp_camera_sensor_get();
  if (sensor != nullptr && sensor->id.PID == OV3660_PID) {
    // Standardkorreksjoner fra Espressifs CameraWebServer-eksempel.
    sensor->set_vflip(sensor, 1);
    sensor->set_brightness(sensor, 1);
    sensor->set_saturation(sensor, -2);
  }

  pinMode(FLASH_LED_PIN, OUTPUT);
  digitalWrite(FLASH_LED_PIN, LOW);

  Serial.println("Kamera klart");
  return true;
}

void setFlashOutputPercent(uint8_t percent) {
  const uint32_t duty =
      (static_cast<uint32_t>(constrain(percent, 0, 100)) * 255 + 50) / 100;
  analogWrite(FLASH_LED_PIN, duty);
}

void blinkStartupOk() {
  Serial.println("Oppstart OK");
  for (int i = 0; i < 3; ++i) {
    setFlashOutputPercent(100);
    delay(180);
    setFlashOutputPercent(0);
    delay(180);
  }
}

bool sendCameraPhoto() {
  if (ownerChatId.length() == 0) {
    Serial.println("Ingen Telegram-eier er aktivert enna");
    return false;
  }

  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("Kan ikke sende bilde: Wi-Fi er frakoblet");
    return false;
  }

  bot.sendChatAction(ownerChatId, "upload_photo");

  if (flashEnabled) {
    setFlashOutputPercent(flashStrengthPercent);
    delay(300);
  }

  // Kast forste bilde slik at kameraets eksponering rekker a tilpasse seg lyset.
  camera_fb_t *warmupFrame = esp_camera_fb_get();
  if (warmupFrame != nullptr) {
    esp_camera_fb_return(warmupFrame);
  }
  delay(120);

  // Et enkelt opptak kan av og til feile mens sensoren stabiliserer seg.
  // Prov derfor noen ganger for feilen rapporteres til Telegram.
  frameBuffer = nullptr;
  for (int attempt = 1; attempt <= 3 && frameBuffer == nullptr; ++attempt) {
    frameBuffer = esp_camera_fb_get();
    if (frameBuffer == nullptr) {
      Serial.printf("Bildeopptak feilet, forsok %d av 3\n", attempt);
      delay(300);
    }
  }
  setFlashOutputPercent(0);

  if (frameBuffer == nullptr) {
    Serial.println("Kunne ikke ta bilde");
    bot.sendMessage(ownerChatId, "Kunne ikke ta bilde.", "");
    return false;
  }

  Serial.printf("Sender JPEG, %u byte\n", frameBuffer->len);
  frameDataAvailable = true;

  const String response = bot.sendPhotoByBinary(
      ownerChatId,
      "image/jpeg",
      static_cast<int>(frameBuffer->len),
      isMoreFrameDataAvailable,
      nullptr,
      getFrameBuffer,
      getFrameBufferLength);

  esp_camera_fb_return(frameBuffer);
  frameBuffer = nullptr;

  DynamicJsonDocument responseJson(8192);
  const DeserializationError jsonError =
      deserializeJson(responseJson, response);

  if (jsonError || !(responseJson["ok"] | false)) {
    Serial.print("Telegram-opplasting feilet: ");
    Serial.println(response);
    return false;
  }

  Serial.println("Bildet er sendt");
  return true;
}

String formatInterval(uint32_t minutes) {
  if (minutes == 0) {
    return "av";
  }
  if (minutes % (24 * 60) == 0) {
    const uint32_t days = minutes / (24 * 60);
    return String(days) + " dogn";
  }
  if (minutes % 60 == 0) {
    const uint32_t hours = minutes / 60;
    return String(hours) + (hours == 1 ? " time" : " timer");
  }
  return String(minutes) + (minutes == 1 ? " minutt" : " minutter");
}

bool parseInterval(String value, uint32_t &minutes) {
  value.trim();
  value.toLowerCase();

  if (value == "off" || value == "av" || value == "0") {
    minutes = 0;
    return true;
  }

  if (value.length() == 0) {
    return false;
  }

  uint32_t multiplier = 1;
  const char suffix = value.charAt(value.length() - 1);
  if (suffix == 'm' || suffix == 'h' || suffix == 'd') {
    value.remove(value.length() - 1);
    multiplier = suffix == 'm' ? 1 : (suffix == 'h' ? 60 : 24 * 60);
  }

  if (value.length() == 0) {
    return false;
  }
  for (size_t i = 0; i < value.length(); ++i) {
    if (!isDigit(value.charAt(i))) {
      return false;
    }
  }

  const uint64_t calculatedMinutes =
      static_cast<uint64_t>(value.toInt()) * multiplier;
  if (calculatedMinutes < MIN_AUTO_PHOTO_INTERVAL_MINUTES ||
      calculatedMinutes > MAX_AUTO_PHOTO_INTERVAL_MINUTES) {
    return false;
  }

  minutes = static_cast<uint32_t>(calculatedMinutes);
  return true;
}

uint32_t currentEpoch() {
  const time_t now = time(nullptr);
  return now > 1700000000 ? static_cast<uint32_t>(now) : 0;
}

void restartAutomaticPhotoTimer() {
  lastAutoPhotoEpoch = currentEpoch();
  preferences.putULong("last_auto", lastAutoPhotoEpoch);
}

String currentStatusText() {
  String status = "Strommalerkamera\n";
  status += "Wi-Fi: ";
  status += WiFi.status() == WL_CONNECTED ? "tilkoblet" : "frakoblet";

  if (WiFi.status() == WL_CONNECTED) {
    status += "\nSignal: ";
    status += String(WiFi.RSSI());
    status += " dBm";
    status += "\nIP: ";
    status += WiFi.localIP().toString();
  }

  struct tm localTime = {};
  if (getLocalTime(&localTime, 100)) {
    char timeText[32];
    strftime(timeText, sizeof(timeText), "%d.%m.%Y %H:%M", &localTime);
    status += "\nTid: ";
    status += timeText;
  }

  status += "\nFlash: ";
  if (flashEnabled) {
    status += "pa (";
    status += String(flashStrengthPercent);
    status += " %)";
  } else {
    status += "av";
  }

  status += "\nAutomatisk bilde: ";
  if (autoPhotoIntervalMinutes == 0) {
    status += "av";
  } else {
    status += "hvert ";
    status += formatInterval(autoPhotoIntervalMinutes);
  }

  return status;
}

void processTelegramMessage(const String &chatId, String text) {
  text.trim();

  Serial.print("Telegram fra chat ");
  Serial.print(chatId);
  Serial.print(": ");
  Serial.println(text);

  // Forste eier knytter sin private chat til kameraet med en hemmelig kode.
  if (ownerChatId.length() == 0 && text == String("/claim ") + CLAIM_CODE) {
    ownerChatId = chatId;
    preferences.putString("owner", ownerChatId);
    bot.sendMessage(ownerChatId,
                    "Kameraet er knyttet til denne private chatten. "
                    "Bruk /photo, /status, /flash eller /interval.",
                    "");
    return;
  }

  if (chatId != ownerChatId) {
    if (text.startsWith("/claim")) {
      bot.sendMessage(chatId,
                      "Feil aktiveringskode eller kameraet har allerede en eier.",
                      "");
    }
    return;
  }

  String commandText = text;
  commandText.toLowerCase();

  if (commandText == "/photo" || commandText.startsWith("/photo@")) {
    sendCameraPhoto();
  } else if (commandText == "/status" || commandText.startsWith("/status@")) {
    bot.sendMessage(ownerChatId, currentStatusText(), "");
  } else if (commandText == "/flash" || commandText == "/flash status") {
    String reply = "Flash: ";
    if (flashEnabled) {
      reply += "pa (";
      reply += String(flashStrengthPercent);
      reply += " %)";
    } else {
      reply += "av";
    }
    reply += "\nBruk /flash 0-100, /flash on eller /flash off.";
    bot.sendMessage(ownerChatId, reply, "");
  } else if (commandText == "/flash on") {
    flashEnabled = true;
    preferences.putBool("flash_on", true);
    bot.sendMessage(ownerChatId,
                    "Flash er pa med " + String(flashStrengthPercent) + " % styrke.",
                    "");
  } else if (commandText == "/flash off") {
    flashEnabled = false;
    setFlashOutputPercent(0);
    preferences.putBool("flash_on", false);
    bot.sendMessage(ownerChatId, "Flash er av.", "");
  } else if (commandText.startsWith("/flash ")) {
    String value = commandText.substring(7);
    value.trim();
    bool valid = value.length() > 0;
    for (size_t i = 0; valid && i < value.length(); ++i) {
      valid = isDigit(value.charAt(i));
    }
    const int percent = valid ? value.toInt() : -1;
    if (percent < 0 || percent > 100) {
      bot.sendMessage(ownerChatId,
                      "Ugyldig flash-styrke. Bruk et tall fra 0 til 100.",
                      "");
    } else if (percent == 0) {
      flashEnabled = false;
      setFlashOutputPercent(0);
      preferences.putBool("flash_on", false);
      bot.sendMessage(ownerChatId, "Flash er av.", "");
    } else {
      flashStrengthPercent = static_cast<uint8_t>(percent);
      flashEnabled = true;
      preferences.putUInt("flash_pct", flashStrengthPercent);
      preferences.putBool("flash_on", true);
      bot.sendMessage(ownerChatId,
                      "Flash-styrke er satt til " + String(percent) + " %.",
                      "");
    }
  } else if (commandText == "/interval") {
    String reply = "Automatisk bilde: ";
    if (autoPhotoIntervalMinutes == 0) {
      reply += "av";
    } else {
      reply += "hvert ";
      reply += formatInterval(autoPhotoIntervalMinutes);
    }
    reply += "\nBruk for eksempel /interval 30m, /interval 6h, "
             "/interval 1d eller /interval off.";
    bot.sendMessage(ownerChatId, reply, "");
  } else if (commandText.startsWith("/interval ")) {
    uint32_t newIntervalMinutes = 0;
    if (!parseInterval(commandText.substring(10), newIntervalMinutes)) {
      bot.sendMessage(ownerChatId,
                      "Ugyldig intervall. Bruk 1m til 30d, eller /interval off.",
                      "");
    } else {
      autoPhotoIntervalMinutes = newIntervalMinutes;
      preferences.putUInt("interval_min", autoPhotoIntervalMinutes);
      restartAutomaticPhotoTimer();

      if (autoPhotoIntervalMinutes == 0) {
        bot.sendMessage(ownerChatId, "Automatiske bilder er skrudd av.", "");
      } else {
        bot.sendMessage(ownerChatId,
                        "Automatisk bilde blir tatt hvert " +
                            formatInterval(autoPhotoIntervalMinutes) + ".",
                        "");
      }
    }
  } else if (commandText == "/start" || commandText.startsWith("/start@")) {
    bot.sendMessage(ownerChatId,
                      "/photo - ta nytt bilde\n"
                      "/status - vis tilkobling og innstillinger\n"
                      "/flash - vis eller endre flash\n"
                      "/interval - vis eller endre automatisk intervall",
                      "");
  }
}

void pollTelegram() {
  String url = "https://api.telegram.org/bot";
  url += BOT_TOKEN;
  url += "/getUpdates?offset=";
  url += String(lastTelegramUpdateId + 1);
  url += "&limit=10&timeout=0";

  HTTPClient http;
  http.setConnectTimeout(10000);
  http.setTimeout(15000);

  if (!http.begin(telegramPollClient, url)) {
    Serial.println("Telegram getUpdates: kunne ikke starte HTTPS");
    return;
  }

  const int httpCode = http.GET();
  if (httpCode != HTTP_CODE_OK) {
    Serial.print("Telegram getUpdates: HTTP-feil ");
    Serial.print(httpCode);
    if (httpCode < 0) {
      Serial.print(" (");
      Serial.print(HTTPClient::errorToString(httpCode));
      Serial.print(')');
    }
    Serial.println();
    http.end();
    telegramPollClient.stop();
    return;
  }

  const String response = http.getString();
  http.end();
  telegramPollClient.stop();

  if (response.length() == 0) {
    Serial.println("Telegram getUpdates: HTTP 200, men tomt svar");
    return;
  }

  DynamicJsonDocument updateJson(16384);
  const DeserializationError jsonError =
      deserializeJson(updateJson, response);

  if (jsonError) {
    Serial.print("Telegram getUpdates: ugyldig JSON: ");
    Serial.println(jsonError.c_str());
    return;
  }

  if (!(updateJson["ok"] | false)) {
    Serial.print("Telegram getUpdates feilet, kode ");
    Serial.print(updateJson["error_code"] | 0);
    Serial.print(": ");
    Serial.println(updateJson["description"] | "ukjent feil");
    return;
  }

  JsonArray updates = updateJson["result"].as<JsonArray>();
  if (updates.size() == 0) {
    if (millis() - lastTelegramHeartbeatMs >=
        TELEGRAM_HEARTBEAT_INTERVAL_MS) {
      lastTelegramHeartbeatMs = millis();
      Serial.println("Telegram-polling OK, ingen nye meldinger");
    }
    return;
  }

  Serial.printf("Telegram mottok %u oppdatering(er)\n",
                static_cast<unsigned int>(updates.size()));

  for (JsonObject update : updates) {
    const long updateId = update["update_id"].as<long>();
    if (updateId > lastTelegramUpdateId) {
      lastTelegramUpdateId = updateId;
    }

    JsonObject message = update["message"].as<JsonObject>();
    if (message.isNull()) {
      message = update["edited_message"].as<JsonObject>();
    }

    if (message.isNull()) {
      continue;
    }

    const String chatId = message["chat"]["id"].as<String>();
    const String text = message["text"].as<String>();
    if (chatId.length() > 0 && text.length() > 0) {
      processTelegramMessage(chatId, text);
    }
  }
}

void checkAutomaticPhoto() {
  if (ownerChatId.length() == 0 || autoPhotoIntervalMinutes == 0) {
    return;
  }

  const uint32_t now = currentEpoch();
  if (now == 0) {
    return;
  }

  if (lastAutoPhotoEpoch == 0 || now < lastAutoPhotoEpoch) {
    lastAutoPhotoEpoch = now;
    preferences.putULong("last_auto", lastAutoPhotoEpoch);
    return;
  }

  const uint64_t intervalSeconds =
      static_cast<uint64_t>(autoPhotoIntervalMinutes) * 60;
  if (static_cast<uint64_t>(now - lastAutoPhotoEpoch) >= intervalSeconds) {
    // Registrer forsøket forst. Da gir en kamerafeil ikke kontinuerlig spam.
    lastAutoPhotoEpoch = now;
    preferences.putULong("last_auto", lastAutoPhotoEpoch);
    sendCameraPhoto();
  }
}

bool prepareTelegramPolling() {
  if (!bot.getMe()) {
    Serial.println("Telegram getMe feilet - kontroller BOT_TOKEN");
    return false;
  }

  Serial.print("Telegram-token tilhorer boten: @");
  Serial.println(bot.userName);

  // getUpdates virker ikke dersom boten har en aktiv webhook.
  const String response = bot.sendGetToTelegram(
      bot.buildCommand("deleteWebhook?drop_pending_updates=false"));
  secureClient.stop();

  DynamicJsonDocument responseJson(2048);
  const DeserializationError jsonError =
      deserializeJson(responseJson, response);

  if (jsonError || !(responseJson["ok"] | false)) {
    Serial.print("Kunne ikke klargjore Telegram-polling: ");
    if (jsonError) {
      Serial.println(jsonError.c_str());
    } else {
      Serial.println(responseJson["description"] | "ukjent feil");
    }
    return false;
  }

  Serial.println("Telegram-polling klargjort");
  return true;
}

void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println();
  Serial.println("Starter strommalerkamera");

  preferences.begin("metercam", false);
  ownerChatId = preferences.getString("owner", "");
  flashEnabled = preferences.getBool("flash_on", DEFAULT_FLASH_ENABLED);
  flashStrengthPercent = static_cast<uint8_t>(
      preferences.getUInt("flash_pct", 100));
  if (flashStrengthPercent < 1 || flashStrengthPercent > 100) {
    flashStrengthPercent = 100;
  }

  autoPhotoIntervalMinutes = preferences.getUInt(
      "interval_min", DEFAULT_AUTO_PHOTO_INTERVAL_MINUTES);
  if (autoPhotoIntervalMinutes > MAX_AUTO_PHOTO_INTERVAL_MINUTES ||
      (autoPhotoIntervalMinutes > 0 &&
       autoPhotoIntervalMinutes < MIN_AUTO_PHOTO_INTERVAL_MINUTES)) {
    autoPhotoIntervalMinutes = DEFAULT_AUTO_PHOTO_INTERVAL_MINUTES;
  }
  lastAutoPhotoEpoch = preferences.getULong("last_auto", 0);

  // Kameraets DMA trenger en stor, sammenhengende blokk i internminnet.
  // Start derfor kameraet for Wi-Fi, NTP og TLS rekker a fragmentere heapen.
  cameraReady = initializeCamera();
  if (!cameraReady) {
    Serial.println("Stopper fordi kameraet ikke kunne startes");
    return;
  }

  connectToWiFi();

  // Sertifikatkontroll trenger riktig klokke.
  configTzTime(NORWAY_TZ, "pool.ntp.org", "time.google.com", "time.cloudflare.com");

  struct tm localTime = {};
  Serial.print("Henter klokke");
  while (!getLocalTime(&localTime, 1000)) {
    Serial.print('.');
    delay(500);
  }
  Serial.println();

  secureClient.setCACert(TELEGRAM_CERTIFICATE_ROOT);
  secureClient.setHandshakeTimeout(30);
  secureClient.setTimeout(15000);
  telegramPollClient.setCACert(TELEGRAM_CERTIFICATE_ROOT);
  telegramPollClient.setHandshakeTimeout(30);
  telegramPollClient.setTimeout(15000);
  bot.maxMessageLength = 8192;
  bot.waitForResponse = 10000;
  const bool pollingReady = prepareTelegramPolling();
  const bool commandsReady = pollingReady && bot.setMyCommands(
      "[{\"command\":\"photo\",\"description\":\"Ta nytt bilde\"},"
      "{\"command\":\"status\",\"description\":\"Vis kamerastatus\"},"
      "{\"command\":\"flash\",\"description\":\"Still inn fotolampen\"},"
      "{\"command\":\"interval\",\"description\":\"Still automatisk bildeintervall\"}]");
  const bool telegramReady = pollingReady && commandsReady;

  if (!telegramReady) {
    Serial.println("Telegram-test feilet - ingen OK-blinking");
  }

  if (ownerChatId.length() == 0) {
    Serial.print("Telegram venter pa: /claim ");
    Serial.println(CLAIM_CODE);
  } else {
    Serial.println("Telegram-eier lastet fra minnet");
  }

  if (telegramReady) {
    blinkStartupOk();
  }
}

void loop() {
  if (!cameraReady) {
    delay(1000);
    return;
  }

  if (WiFi.status() != WL_CONNECTED) {
    if (millis() - lastWiFiRetryMs >= WIFI_RETRY_INTERVAL_MS) {
      lastWiFiRetryMs = millis();
      WiFi.reconnect();
    }
    delay(50);
    return;
  }

  if (millis() - lastBotPollMs >= BOT_POLL_INTERVAL_MS) {
    lastBotPollMs = millis();
    pollTelegram();
  }

  checkAutomaticPhoto();
  delay(20);
}