#include <Arduino.h>
#include <DNSServer.h>
#include <ESPmDNS.h>
#include <LittleFS.h>
#include <Preferences.h>
#include <WebServer.h>
#include <WiFi.h>
#include <esp_system.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

constexpr uint8_t RED_PIN = 25;
constexpr uint8_t GREEN_PIN = 26;
constexpr uint8_t BLUE_PIN = 27;
constexpr uint8_t MICROPHONE_PIN = 34;
constexpr uint8_t MAX_SEQUENCE_LENGTH = 12;
constexpr uint32_t AUDIO_SAMPLE_INTERVAL_US = 250;
constexpr uint32_t EFFECT_RENDER_INTERVAL_MS = 5;
constexpr uint32_t CALIBRATION_DURATION_MS = 5000;
constexpr uint32_t CLAP_TRAINING_DURATION_MS = 8000;
constexpr uint16_t FFT_SAMPLE_COUNT = 128;
constexpr uint8_t CLAP_SPECTRAL_BANDS = 8;
constexpr uint32_t WIFI_CONNECT_TIMEOUT_MS = 12000;
constexpr char MDNS_HOSTNAME[] = "smart-rgb-lamp";
constexpr char SETUP_AP_SSID[] = "SmartRGBLamp-Setup";

enum class EffectMode : uint8_t {
  Static,
  Rainbow,
  ColorSequence,
  Breathe,
  Audio,
  Pulse,
  Candle
};

struct RgbColor {
  uint8_t red;
  uint8_t green;
  uint8_t blue;
};

struct ColorStep {
  RgbColor color;
  uint16_t seconds;
};

struct LampState {
  bool on;
  RgbColor color;
  uint8_t brightness;
  EffectMode effect;
  uint8_t rainbowSpeed;
  uint8_t breatheSpeed;
  uint16_t microphoneSensitivity;
  uint16_t clapThreshold;
  uint8_t microphoneGainTenths;
  bool clapEnabled;
  bool bassReactive;
  uint16_t pulseBpm;
  bool pulseSoft;
  bool candleFlicker;
  bool colorTemperatureEnabled;
  uint16_t colorTemperature;
  ColorStep sequence[MAX_SEQUENCE_LENGTH];
  uint8_t sequenceCount;
};

WebServer server(80);
DNSServer dnsServer;
Preferences preferences;
LampState lamp;
File uploadFile;
String uploadPath;

bool filesystemReady = false;
bool setupAccessPoint = false;
bool restartPending = false;
uint32_t restartAt = 0;

uint32_t lastAudioSampleAtMicros = 0;
uint32_t lastEffectRenderAt = 0;
float microphoneBaseline = 0;
float microphoneEnvelope = 0;
float microphoneBassLowPass = 0;
float microphoneBassEnvelope = 0;
float currentMicrophoneAmplitude = 0;
bool microphoneBaselineReady = false;
bool clapLatched = false;
int16_t microphoneSamples[FFT_SAMPLE_COUNT] = {};
uint16_t microphoneSampleHead = 0;
uint16_t microphoneSampleCount = 0;
float clapTemplate[CLAP_SPECTRAL_BANDS] = {};
bool clapTemplateValid = false;
bool clapTrainingRunning = false;
bool clapTrainingComplete = false;
bool clapTrainingFailed = false;
bool clapTrainingTimedOut = false;
uint32_t clapTrainingStartedAt = 0;

bool calibrationRunning = false;
bool calibrationComplete = false;
uint32_t calibrationStartedAt = 0;
float calibrationAmplitudeSum = 0;
uint16_t calibrationSamples = 0;

uint32_t lastRainbowStepAt = 0;
uint16_t rainbowHue = 0;
uint32_t sequenceStepStartedAt = 0;
uint8_t currentSequenceStep = 0;
uint32_t lastCandleFlickerAt = 0;
uint16_t candleFlickerInterval = 85;
uint8_t candleBrightness = 85;

uint8_t lastRedDuty = 0;
uint8_t lastGreenDuty = 0;
uint8_t lastBlueDuty = 0;
bool uploadFailed = false;
bool uploadRequestStarted = false;
bool temperatureColorDirty = true;
RgbColor temperatureColorCache = {255, 249, 253};

const char WIFI_SETUP_PAGE[] PROGMEM = R"rawliteral(
<!doctype html><html lang="en"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Smart RGB Lamp Wi-Fi</title>
<style>body{font:16px Arial;max-width:28rem;margin:3rem auto;padding:0 1rem;background:#181818;color:#eee}
input,button{box-sizing:border-box;width:100%;padding:.8rem;margin:.5rem 0;border-radius:.5rem}
button{background:#57aeff;border:0;color:#111;font-weight:bold}</style>
<h1>Connect Smart RGB Lamp</h1><p>Enter the Wi-Fi network for the lamp.</p>
<form action="/saveWiFi" method="post">
<label>Network name<input name="ssid" required maxlength="32"></label>
<label>Wi-Fi password<input name="password" type="password" minlength="8" maxlength="63"></label>
<button type="submit">Save and restart</button></form></html>
)rawliteral";

void initializeLampState() {
  lamp.on = true;
  lamp.color = {255, 255, 255};
  lamp.brightness = 255;
  lamp.effect = EffectMode::Static;
  lamp.rainbowSpeed = 10;
  lamp.breatheSpeed = 10;
  lamp.microphoneSensitivity = 30;
  lamp.clapThreshold = 265;
  lamp.microphoneGainTenths = 10;
  lamp.clapEnabled = false;
  lamp.bassReactive = false;
  lamp.pulseBpm = 60;
  lamp.pulseSoft = true;
  lamp.candleFlicker = true;
  lamp.colorTemperatureEnabled = false;
  lamp.colorTemperature = 6500;
  lamp.sequenceCount = 3;
  lamp.sequence[0] = {{255, 0, 0}, 10};
  lamp.sequence[1] = {{255, 255, 255}, 10};
  lamp.sequence[2] = {{0, 255, 0}, 10};
}

bool parseIntegerArgument(const char *name, int minimum, int maximum, int &value) {
  if (!server.hasArg(name)) {
    return true;
  }

  String raw = server.arg(name);
  raw.trim();
  if (raw.length() == 0) {
    return false;
  }

  char *end = nullptr;
  long parsed = strtol(raw.c_str(), &end, 10);
  if (end == raw.c_str() || *end != '\0' || parsed < minimum || parsed > maximum) {
    return false;
  }

  value = static_cast<int>(parsed);
  return true;
}

bool parseBooleanArgument(const char *name, bool &value) {
  if (!server.hasArg(name)) {
    return true;
  }

  String raw = server.arg(name);
  raw.trim();
  if (raw == "1" || raw.equalsIgnoreCase("true")) {
    value = true;
    return true;
  }
  if (raw == "0" || raw.equalsIgnoreCase("false")) {
    value = false;
    return true;
  }
  return false;
}

bool parseEffect(const String &name, EffectMode &effect) {
  if (name == "static") {
    effect = EffectMode::Static;
  } else if (name == "rainbow") {
    effect = EffectMode::Rainbow;
  } else if (name == "colorSequence") {
    effect = EffectMode::ColorSequence;
  } else if (name == "breathe") {
    effect = EffectMode::Breathe;
  } else if (name == "audio") {
    effect = EffectMode::Audio;
  } else if (name == "pulse") {
    effect = EffectMode::Pulse;
  } else if (name == "candle") {
    effect = EffectMode::Candle;
  } else {
    return false;
  }
  return true;
}

int hexDigit(char character) {
  if (character >= '0' && character <= '9') {
    return character - '0';
  }
  if (character >= 'a' && character <= 'f') {
    return character - 'a' + 10;
  }
  if (character >= 'A' && character <= 'F') {
    return character - 'A' + 10;
  }
  return -1;
}

bool parseHexColor(const String &value, RgbColor &color) {
  if (value.length() != 6) {
    return false;
  }

  int digits[6];
  for (uint8_t index = 0; index < 6; index++) {
    digits[index] = hexDigit(value[index]);
    if (digits[index] < 0) {
      return false;
    }
  }

  color = {
    static_cast<uint8_t>(digits[0] * 16 + digits[1]),
    static_cast<uint8_t>(digits[2] * 16 + digits[3]),
    static_cast<uint8_t>(digits[4] * 16 + digits[5])
  };
  return true;
}

bool parseSequence(const String &encoded, LampState &candidate) {
  if (encoded.length() == 0 || encoded.endsWith(",")) {
    return false;
  }

  uint8_t count = 0;
  int start = 0;
  while (start < encoded.length()) {
    int separator = encoded.indexOf(',', start);
    int end = separator < 0 ? encoded.length() : separator;
    String item = encoded.substring(start, end);
    int colon = item.indexOf(':');
    if (colon != 6 || count >= MAX_SEQUENCE_LENGTH) {
      return false;
    }

    RgbColor color;
    if (!parseHexColor(item.substring(0, colon), color)) {
      return false;
    }

    String secondsText = item.substring(colon + 1);
    char *secondsEnd = nullptr;
    long seconds = strtol(secondsText.c_str(), &secondsEnd, 10);
    if (secondsEnd == secondsText.c_str() || *secondsEnd != '\0' || seconds < 1 || seconds > 60) {
      return false;
    }

    candidate.sequence[count++] = {color, static_cast<uint16_t>(seconds)};
    if (separator < 0) {
      break;
    }
    start = separator + 1;
  }

  if (count == 0) {
    return false;
  }
  candidate.sequenceCount = count;
  return true;
}

bool parseLampUpdate(LampState &candidate) {
  int value = 0;
  bool booleanValue = false;
  EffectMode effect = candidate.effect;

  if (!parseBooleanArgument("on", candidate.on)
      || !parseIntegerArgument("red", 0, 255, value)) {
    return false;
  }
  if (server.hasArg("red")) candidate.color.red = static_cast<uint8_t>(value);
  if (!parseIntegerArgument("green", 0, 255, value)) return false;
  if (server.hasArg("green")) candidate.color.green = static_cast<uint8_t>(value);
  if (!parseIntegerArgument("blue", 0, 255, value)) return false;
  if (server.hasArg("blue")) candidate.color.blue = static_cast<uint8_t>(value);
  if (!parseIntegerArgument("brightness", 0, 255, value)) return false;
  if (server.hasArg("brightness")) candidate.brightness = static_cast<uint8_t>(value);
  if (server.hasArg("effect") && !parseEffect(server.arg("effect"), effect)) return false;
  candidate.effect = effect;

  if (!parseIntegerArgument("rainbowSpeed", 1, 100, value)) return false;
  if (server.hasArg("rainbowSpeed")) candidate.rainbowSpeed = static_cast<uint8_t>(value);
  if (!parseIntegerArgument("breatheSpeed", 1, 100, value)) return false;
  if (server.hasArg("breatheSpeed")) candidate.breatheSpeed = static_cast<uint8_t>(value);
  if (!parseIntegerArgument("microphoneSensitivity", 30, 500, value)) return false;
  if (server.hasArg("microphoneSensitivity")) candidate.microphoneSensitivity = static_cast<uint16_t>(value);
  if (!parseIntegerArgument("clapThreshold", 30, 500, value)) return false;
  if (server.hasArg("clapThreshold")) candidate.clapThreshold = static_cast<uint16_t>(value);
  if (!parseIntegerArgument("microphoneGain", 10, 30, value)) return false;
  if (server.hasArg("microphoneGain")) candidate.microphoneGainTenths = static_cast<uint8_t>(value);
  if (!parseBooleanArgument("clapEnabled", booleanValue)) return false;
  if (server.hasArg("clapEnabled")) candidate.clapEnabled = booleanValue;
  if (!parseBooleanArgument("bassReactive", booleanValue)) return false;
  if (server.hasArg("bassReactive")) candidate.bassReactive = booleanValue;

  if (!parseIntegerArgument("pulseBpm", 10, 300, value)) return false;
  if (server.hasArg("pulseBpm")) candidate.pulseBpm = static_cast<uint16_t>(value);
  if (!parseBooleanArgument("pulseSoft", booleanValue)) return false;
  if (server.hasArg("pulseSoft")) candidate.pulseSoft = booleanValue;
  if (!parseBooleanArgument("candleFlicker", booleanValue)) return false;
  if (server.hasArg("candleFlicker")) candidate.candleFlicker = booleanValue;
  if (!parseBooleanArgument("colorTemperatureEnabled", booleanValue)) return false;
  if (server.hasArg("colorTemperatureEnabled")) candidate.colorTemperatureEnabled = booleanValue;
  if (!parseIntegerArgument("colorTemperature", 1000, 12000, value)) return false;
  if (server.hasArg("colorTemperature")) candidate.colorTemperature = static_cast<uint16_t>(value);

  if (server.hasArg("sequence") && !parseSequence(server.arg("sequence"), candidate)) {
    return false;
  }
  return true;
}

void handleLampUpdate() {
  LampState candidate = lamp;
  if (!parseLampUpdate(candidate)) {
    server.send(400, "text/plain", "Invalid lamp settings");
    return;
  }

  bool modeChanged = candidate.effect != lamp.effect;
  bool sequenceChanged = server.hasArg("sequence");
  bool temperatureChanged = candidate.colorTemperature != lamp.colorTemperature;
  lamp = candidate;
  if (temperatureChanged) {
    temperatureColorDirty = true;
  }
  if (modeChanged || sequenceChanged) {
    currentSequenceStep = 0;
    sequenceStepStartedAt = millis();
  }
  server.send(200, "text/plain", "OK");
}

String effectName(EffectMode effect) {
  switch (effect) {
    case EffectMode::Rainbow: return "rainbow";
    case EffectMode::ColorSequence: return "colorSequence";
    case EffectMode::Breathe: return "breathe";
    case EffectMode::Audio: return "audio";
    case EffectMode::Pulse: return "pulse";
    case EffectMode::Candle: return "candle";
    case EffectMode::Static:
    default: return "static";
  }
}

void handleLampStatus() {
  String body = "{\"on\":";
  body += lamp.on ? "true" : "false";
  body += ",\"effect\":\"";
  body += effectName(lamp.effect);
  body += "\",\"brightness\":";
  body += String(lamp.brightness);
  body += ",\"bassReactive\":";
  body += lamp.bassReactive ? "true" : "false";
  body += ",\"clapTemplateReady\":";
  body += clapTemplateValid ? "true" : "false";
  body += "}";
  server.send(200, "application/json", body);
}

void handleStartCalibration() {
  calibrationRunning = true;
  calibrationComplete = false;
  calibrationStartedAt = millis();
  calibrationAmplitudeSum = 0;
  calibrationSamples = 0;
  server.send(202, "text/plain", "Calibration started");
}

void handleCalibrationStatus() {
  String status = calibrationRunning ? "running" : (calibrationComplete ? "complete" : "idle");
  String body = "{\"status\":\"";
  body += status;
  body += "\",\"threshold\":";
  body += String(lamp.clapThreshold);
  body += "}";
  server.send(200, "application/json", body);
}

bool computeClapSpectrum(float *features) {
  if (microphoneSampleCount < FFT_SAMPLE_COUNT) {
    return false;
  }

  float real[FFT_SAMPLE_COUNT];
  float imaginary[FFT_SAMPLE_COUNT] = {};
  for (uint16_t index = 0; index < FFT_SAMPLE_COUNT; index++) {
    uint16_t sampleIndex = (microphoneSampleHead + index) % FFT_SAMPLE_COUNT;
    float window = 0.5f - 0.5f * cosf(6.2831853f * index / (FFT_SAMPLE_COUNT - 1));
    real[index] = microphoneSamples[sampleIndex] * window;
  }

  uint16_t reversed = 0;
  for (uint16_t index = 1; index < FFT_SAMPLE_COUNT; index++) {
    uint16_t bit = FFT_SAMPLE_COUNT >> 1;
    while (reversed & bit) {
      reversed ^= bit;
      bit >>= 1;
    }
    reversed ^= bit;
    if (index < reversed) {
      float realValue = real[index];
      real[index] = real[reversed];
      real[reversed] = realValue;
    }
  }

  for (uint16_t size = 2; size <= FFT_SAMPLE_COUNT; size <<= 1) {
    float angle = -6.2831853f / size;
    float stepReal = cosf(angle);
    float stepImaginary = sinf(angle);
    for (uint16_t start = 0; start < FFT_SAMPLE_COUNT; start += size) {
      float factorReal = 1.0f;
      float factorImaginary = 0.0f;
      uint16_t halfSize = size >> 1;
      for (uint16_t offset = 0; offset < halfSize; offset++) {
        uint16_t even = start + offset;
        uint16_t odd = even + halfSize;
        float oddReal = factorReal * real[odd] - factorImaginary * imaginary[odd];
        float oddImaginary = factorReal * imaginary[odd] + factorImaginary * real[odd];
        real[odd] = real[even] - oddReal;
        imaginary[odd] = imaginary[even] - oddImaginary;
        real[even] += oddReal;
        imaginary[even] += oddImaginary;
        float nextFactorReal = factorReal * stepReal - factorImaginary * stepImaginary;
        factorImaginary = factorReal * stepImaginary + factorImaginary * stepReal;
        factorReal = nextFactorReal;
      }
    }
  }

  const uint8_t bandEdges[CLAP_SPECTRAL_BANDS + 1] = {1, 4, 7, 11, 16, 23, 31, 41, 64};
  float total = 0;
  for (uint8_t band = 0; band < CLAP_SPECTRAL_BANDS; band++) {
    float energy = 0;
    for (uint8_t bin = bandEdges[band]; bin < bandEdges[band + 1]; bin++) {
      energy += sqrtf(real[bin] * real[bin] + imaginary[bin] * imaginary[bin]);
    }
    features[band] = energy;
    total += energy;
  }
  if (total <= 0.001f) {
    return false;
  }
  for (uint8_t band = 0; band < CLAP_SPECTRAL_BANDS; band++) {
    features[band] /= total;
  }
  return true;
}

bool saveClapTemplate() {
  if (!preferences.begin("lamp-audio", false)) {
    return false;
  }
  size_t savedBytes = preferences.putBytes("clapSpectrum", clapTemplate, sizeof(clapTemplate));
  preferences.end();
  return savedBytes == sizeof(clapTemplate);
}

void loadClapTemplate() {
  if (!preferences.begin("lamp-audio", true)) {
    Serial.println("Could not open clap calibration storage");
    return;
  }
  if (preferences.getBytesLength("clapSpectrum") == sizeof(clapTemplate)) {
    size_t readBytes = preferences.getBytes("clapSpectrum", clapTemplate, sizeof(clapTemplate));
    if (readBytes == sizeof(clapTemplate)) {
      float total = 0;
      clapTemplateValid = true;
      for (uint8_t band = 0; band < CLAP_SPECTRAL_BANDS; band++) {
        if (isnan(clapTemplate[band]) || isinf(clapTemplate[band]) || clapTemplate[band] < 0) {
          clapTemplateValid = false;
          break;
        }
        total += clapTemplate[band];
      }
      clapTemplateValid = clapTemplateValid && fabsf(total - 1.0f) < 0.05f;
    }
  }
  preferences.end();
}

float clapSpectrumSimilarity(const float *features) {
  float dotProduct = 0;
  float sampleMagnitude = 0;
  float templateMagnitude = 0;
  for (uint8_t band = 0; band < CLAP_SPECTRAL_BANDS; band++) {
    dotProduct += features[band] * clapTemplate[band];
    sampleMagnitude += features[band] * features[band];
    templateMagnitude += clapTemplate[band] * clapTemplate[band];
  }
  if (sampleMagnitude <= 0 || templateMagnitude <= 0) {
    return 0;
  }
  return dotProduct / sqrtf(sampleMagnitude * templateMagnitude);
}

void handleStartClapTraining() {
  clapTemplateValid = false;
  clapTrainingRunning = true;
  clapTrainingComplete = false;
  clapTrainingFailed = false;
  clapTrainingTimedOut = false;
  clapTrainingStartedAt = millis();
  server.send(202, "text/plain", "Clap recording started");
}

void handleClapTrainingStatus() {
  const char *status = "idle";
  if (clapTrainingRunning) {
    status = "waiting";
  } else if (clapTrainingComplete) {
    status = "complete";
  } else if (clapTrainingFailed) {
    status = "failed";
  } else if (clapTrainingTimedOut) {
    status = "timeout";
  }
  String body = "{\"status\":\"";
  body += status;
  body += "\",\"ready\":";
  body += clapTemplateValid ? "true" : "false";
  body += "}";
  server.send(200, "application/json", body);
}

String contentTypeForPath(const String &path) {
  if (path.endsWith(".html")) return "text/html";
  if (path.endsWith(".css")) return "text/css";
  if (path.endsWith(".js")) return "application/javascript";
  if (path.endsWith(".svg")) return "image/svg+xml";
  if (path.endsWith(".png")) return "image/png";
  if (path.endsWith(".jpg") || path.endsWith(".jpeg")) return "image/jpeg";
  if (path.endsWith(".ico")) return "image/x-icon";
  return "text/plain";
}

void serveFile(String path) {
  if (setupAccessPoint) {
    server.send_P(200, "text/html", WIFI_SETUP_PAGE);
    return;
  }
  if (!filesystemReady) {
    server.send(503, "text/plain", "LittleFS is unavailable");
    return;
  }

  if (path == "/fileUploader") {
    path = "/fileUploader.html";
  } else if (path == "/") {
    path = "/index.html";
  }
  if (path.indexOf("..") >= 0) {
    server.send(400, "text/plain", "Invalid path");
    return;
  }

  File file = LittleFS.open(path, "r");
  if (!file || file.isDirectory()) {
    server.send(404, "text/plain", "File not found");
    return;
  }
  server.streamFile(file, contentTypeForPath(path));
  file.close();
}

void handleRoot() {
  if (setupAccessPoint) {
    server.send_P(200, "text/html", WIFI_SETUP_PAGE);
    return;
  }
  serveFile("/");
}

void handleNotFound() {
  if (setupAccessPoint && server.method() == HTTP_GET) {
    server.send_P(200, "text/html", WIFI_SETUP_PAGE);
    return;
  }
  if (server.method() != HTTP_GET) {
    server.send(405, "text/plain", "Method not allowed");
    return;
  }
  serveFile(server.uri());
}

void handleSaveWiFi() {
  String ssid = server.arg("ssid");
  String password = server.arg("password");
  ssid.trim();
  if (ssid.length() == 0 || ssid.length() > 32 || password.length() > 63
      || (password.length() > 0 && password.length() < 8)) {
    server.send(400, "text/plain", "Invalid Wi-Fi credentials");
    return;
  }

  if (!preferences.begin("lamp-network", false)) {
    server.send(500, "text/plain", "Could not open Wi-Fi settings storage");
    return;
  }
  size_t ssidBytes = preferences.putString("ssid", ssid);
  size_t passwordBytes = preferences.putString("password", password);
  preferences.end();
  if (ssidBytes == 0 || (password.length() > 0 && passwordBytes == 0)) {
    server.send(500, "text/plain", "Could not save Wi-Fi settings");
    return;
  }

  server.send(200, "text/plain", "Wi-Fi settings saved. The lamp is restarting.");
  restartPending = true;
  restartAt = millis() + 500;
}

void handleDeleteAllUploads() {
  if (!filesystemReady) {
    server.send(503, "text/plain", "LittleFS is unavailable");
    return;
  }

  File directory = LittleFS.open("/uploads");
  if (!directory || !directory.isDirectory()) {
    server.send(200, "text/plain", "No uploaded files");
    return;
  }
  bool allRemoved = true;
  File entry = directory.openNextFile();
  while (entry) {
    String path = entry.name();
    entry.close();
    if (!LittleFS.remove(path)) {
      Serial.printf("Failed to remove upload: %s\n", path.c_str());
      allRemoved = false;
    }
    entry = directory.openNextFile();
  }
  directory.close();
  if (!allRemoved) {
    server.send(500, "text/plain", "One or more uploaded files could not be deleted");
    return;
  }
  server.send(200, "text/plain", "Uploaded files deleted");
}

void handleListUploads() {
  if (!filesystemReady) {
    server.send(503, "text/plain", "LittleFS is unavailable");
    return;
  }

  String files;
  File directory = LittleFS.open("/uploads");
  if (directory && directory.isDirectory()) {
    File entry = directory.openNextFile();
    while (entry) {
      files += entry.name();
      files += '\n';
      entry = directory.openNextFile();
    }
    directory.close();
  }
  server.send(200, "text/plain", files);
}

void handleDeleteWiFiConfig() {
  if (!preferences.begin("lamp-network", false)) {
    server.send(500, "text/plain", "Could not open Wi-Fi settings storage");
    return;
  }
  bool cleared = preferences.clear();
  preferences.end();
  if (!cleared) {
    server.send(500, "text/plain", "Could not delete Wi-Fi settings");
    return;
  }
  server.send(200, "text/plain", "Wi-Fi settings deleted. The lamp is restarting.");
  restartPending = true;
  restartAt = millis() + 500;
}

void handleUpload() {
  if (!filesystemReady) {
    uploadFailed = true;
    return;
  }

  HTTPUpload &upload = server.upload();
  if (upload.status == UPLOAD_FILE_START) {
    if (!uploadRequestStarted) {
      uploadFailed = false;
      uploadRequestStarted = true;
    }
    String filename = upload.filename;
    filename.replace('\\', '/');
    int separator = filename.lastIndexOf('/');
    if (separator >= 0) {
      filename = filename.substring(separator + 1);
    }
    if (filename.length() == 0 || filename.indexOf("..") >= 0) {
      uploadPath = "";
      uploadFailed = true;
      return;
    }
    uploadPath = "/uploads/" + filename;
    uploadFile = LittleFS.open(uploadPath, "w");
    if (!uploadFile) {
      Serial.printf("Failed to open upload: %s\n", uploadPath.c_str());
      uploadFailed = true;
    }
  } else if (upload.status == UPLOAD_FILE_WRITE) {
    if (uploadFile && uploadFile.write(upload.buf, upload.currentSize) != upload.currentSize) {
      Serial.printf("Failed writing upload: %s\n", uploadPath.c_str());
      uploadFile.close();
      uploadFailed = true;
    }
  } else if (upload.status == UPLOAD_FILE_END || upload.status == UPLOAD_FILE_ABORTED) {
    if (uploadFile) {
      uploadFile.close();
    }
    if (upload.status == UPLOAD_FILE_ABORTED) {
      uploadFailed = true;
      if (uploadPath.length() > 0) {
        LittleFS.remove(uploadPath);
      }
    }
  }
}

void handleUploadResult() {
  if (!filesystemReady) {
    server.send(503, "text/plain", "LittleFS is unavailable");
    uploadRequestStarted = false;
    return;
  }
  if (uploadFailed) {
    server.send(500, "text/plain", "File upload failed");
    uploadRequestStarted = false;
    uploadFailed = false;
    return;
  }
  server.send(200, "text/plain", "Files uploaded successfully");
  uploadRequestStarted = false;
  uploadFailed = false;
}

void configureRoutes() {
  server.on("/", HTTP_GET, handleRoot);
  server.on("/fileUploader", HTTP_GET, []() { serveFile("/fileUploader.html"); });
  server.on("/saveWiFi", HTTP_POST, handleSaveWiFi);
  server.on("/changeLampStatus", HTTP_POST, handleLampUpdate);
  server.on("/lampStatus", HTTP_GET, handleLampStatus);
  server.on("/calibrateAudio", HTTP_POST, handleStartCalibration);
  server.on("/calibrationStatus", HTTP_GET, handleCalibrationStatus);
  server.on("/trainClap", HTTP_POST, handleStartClapTraining);
  server.on("/clapTrainingStatus", HTTP_GET, handleClapTrainingStatus);
  server.on("/upload", HTTP_POST, handleUploadResult, handleUpload);
  server.on("/deleteAllFiles", HTTP_DELETE, handleDeleteAllUploads);
  server.on("/deleteWifiConfig", HTTP_DELETE, handleDeleteWiFiConfig);
  server.on("/listAllFiles", HTTP_GET, handleListUploads);
  server.onNotFound(handleNotFound);
}

void connectNetwork() {
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.setHostname(MDNS_HOSTNAME);

  if (!preferences.begin("lamp-network", true)) {
    Serial.println("Could not open Wi-Fi settings storage");
    setupAccessPoint = true;
    WiFi.mode(WIFI_AP);
    char fallbackPassword[9];
    snprintf(fallbackPassword, sizeof(fallbackPassword), "%08lx", static_cast<unsigned long>(esp_random()));
    if (WiFi.softAP(SETUP_AP_SSID, fallbackPassword)) {
      Serial.printf("Connect to Wi-Fi %s with password %s, then open http://192.168.4.1/\n",
                    SETUP_AP_SSID, fallbackPassword);
      if (!dnsServer.start(53, "*", WiFi.softAPIP())) {
        Serial.println("Failed to start captive portal DNS");
      }
    } else {
      Serial.println("Failed to start Wi-Fi setup access point");
    }
    return;
  }
  String ssid = preferences.getString("ssid", "");
  String password = preferences.getString("password", "");
  preferences.end();

  if (ssid.length() > 0) {
    WiFi.begin(ssid.c_str(), password.c_str());
    uint32_t startedAt = millis();
    while (WiFi.status() != WL_CONNECTED
           && static_cast<uint32_t>(millis() - startedAt) < WIFI_CONNECT_TIMEOUT_MS) {
      yield();
    }
  }

  if (WiFi.status() == WL_CONNECTED) {
    setupAccessPoint = false;
    Serial.print("Wi-Fi connected: ");
    Serial.println(WiFi.localIP());
    if (MDNS.begin(MDNS_HOSTNAME)) {
      MDNS.addService("http", "tcp", 80);
      Serial.printf("Open http://%s.local/\n", MDNS_HOSTNAME);
    } else {
      Serial.println("mDNS setup failed");
    }
    return;
  }

  setupAccessPoint = true;
  WiFi.mode(WIFI_AP);
  char apPassword[9];
  snprintf(apPassword, sizeof(apPassword), "%08lx", static_cast<unsigned long>(esp_random()));
  if (!WiFi.softAP(SETUP_AP_SSID, apPassword)) {
    Serial.println("Failed to start Wi-Fi setup access point");
    return;
  }
  Serial.printf("Connect to Wi-Fi %s with password %s, then open http://192.168.4.1/\n",
                SETUP_AP_SSID, apPassword);
  if (!dnsServer.start(53, "*", WiFi.softAPIP())) {
    Serial.println("Failed to start captive portal DNS");
  }
}

RgbColor rainbowColor(uint16_t hue) {
  uint8_t region = hue / 60;
  uint8_t offset = static_cast<uint8_t>((hue % 60) * 255 / 60);
  uint8_t inverse = 255 - offset;
  switch (region) {
    case 0: return {255, offset, 0};
    case 1: return {inverse, 255, 0};
    case 2: return {0, 255, offset};
    case 3: return {0, inverse, 255};
    case 4: return {offset, 0, 255};
    default: return {255, 0, inverse};
  }
}

RgbColor colorFromTemperature(uint16_t kelvin) {
  float temperature = kelvin / 100.0f;
  float red;
  float green;
  float blue;

  if (temperature <= 66.0f) {
    red = 255.0f;
    green = 99.4708f * logf(temperature) - 161.1196f;
    blue = temperature <= 19.0f ? 0.0f : 138.5177f * logf(temperature - 10.0f) - 305.0448f;
  } else {
    red = 329.6987f * powf(temperature - 60.0f, -0.1332f);
    green = 288.1222f * powf(temperature - 60.0f, -0.0755f);
    blue = 255.0f;
  }

  return {
    static_cast<uint8_t>(constrain(static_cast<int>(red), 0, 255)),
    static_cast<uint8_t>(constrain(static_cast<int>(green), 0, 255)),
    static_cast<uint8_t>(constrain(static_cast<int>(blue), 0, 255))
  };
}

uint8_t effectBrightness(uint32_t now, RgbColor &color) {
  switch (lamp.effect) {
    case EffectMode::Rainbow: {
      uint32_t interval = static_cast<uint32_t>(map(lamp.rainbowSpeed, 1, 100, 120, 8));
      if (static_cast<uint32_t>(now - lastRainbowStepAt) >= interval) {
        lastRainbowStepAt = now;
        rainbowHue = (rainbowHue + 2) % 360;
      }
      color = rainbowColor(rainbowHue);
      return 255;
    }
    case EffectMode::ColorSequence: {
      if (lamp.sequenceCount == 0) return 0;
      if (currentSequenceStep >= lamp.sequenceCount) currentSequenceStep = 0;
      while (static_cast<uint32_t>(now - sequenceStepStartedAt)
             >= static_cast<uint32_t>(lamp.sequence[currentSequenceStep].seconds) * 1000) {
        sequenceStepStartedAt += static_cast<uint32_t>(lamp.sequence[currentSequenceStep].seconds) * 1000;
        currentSequenceStep = (currentSequenceStep + 1) % lamp.sequenceCount;
      }
      color = lamp.sequence[currentSequenceStep].color;
      return 255;
    }
    case EffectMode::Breathe: {
      uint32_t duration = static_cast<uint32_t>(map(lamp.breatheSpeed, 1, 100, 20000, 1000));
      float phase = static_cast<float>(now % duration) / duration;
      float wave = (1.0f - cosf(phase * 6.2831853f)) * 0.5f;
      return static_cast<uint8_t>(32 + wave * 223);
    }
    case EffectMode::Audio: {
      float gainedLevel = microphoneEnvelope * lamp.microphoneGainTenths / 10.0f;
      float range = 1023.0f - lamp.microphoneSensitivity;
      float level = fmaxf(0.0f, (gainedLevel - lamp.microphoneSensitivity) / range);
      if (lamp.bassReactive) {
        float bassLevel = microphoneBassEnvelope * lamp.microphoneGainTenths / 10.0f;
        bassLevel = fmaxf(0.0f, (bassLevel - lamp.microphoneSensitivity * 0.5f) / range);
        level = level * 0.65f + bassLevel * 1.4f;
      }
      if (level <= 0) return 0;
      return static_cast<uint8_t>(40 + fminf(1.0f, level) * 215);
    }
    case EffectMode::Pulse: {
      uint32_t duration = 60000UL / lamp.pulseBpm;
      float phase = static_cast<float>(now % duration) / duration;
      if (!lamp.pulseSoft) {
        return phase < 0.5f ? 255 : 0;
      }
      float wave = (1.0f - cosf(phase * 6.2831853f)) * 0.5f;
      return static_cast<uint8_t>(20 + wave * 235);
    }
    case EffectMode::Candle:
      if (lamp.colorTemperatureEnabled) {
        if (temperatureColorDirty) {
          temperatureColorCache = colorFromTemperature(lamp.colorTemperature);
          temperatureColorDirty = false;
        }
        color = temperatureColorCache;
      }
      if (lamp.candleFlicker
          && static_cast<uint32_t>(now - lastCandleFlickerAt) >= candleFlickerInterval) {
        lastCandleFlickerAt = now;
        candleFlickerInterval = static_cast<uint16_t>(random(45, 150));
        candleBrightness = static_cast<uint8_t>(random(58, 101));
      }
      return lamp.candleFlicker ? candleBrightness : 255;
    case EffectMode::Static:
    default:
      return 255;
  }
}

void writeLampOutput(RgbColor color, uint8_t effectLevel) {
  uint8_t redDuty = 0;
  uint8_t greenDuty = 0;
  uint8_t blueDuty = 0;
  if (lamp.on) {
    uint32_t divisor = 255UL * 255UL;
    redDuty = static_cast<uint8_t>((static_cast<uint32_t>(color.red) * lamp.brightness * effectLevel + divisor / 2) / divisor);
    greenDuty = static_cast<uint8_t>((static_cast<uint32_t>(color.green) * lamp.brightness * effectLevel + divisor / 2) / divisor);
    blueDuty = static_cast<uint8_t>((static_cast<uint32_t>(color.blue) * lamp.brightness * effectLevel + divisor / 2) / divisor);
  }

  if (redDuty != lastRedDuty) {
    analogWrite(RED_PIN, redDuty);
    lastRedDuty = redDuty;
  }
  if (greenDuty != lastGreenDuty) {
    analogWrite(GREEN_PIN, greenDuty);
    lastGreenDuty = greenDuty;
  }
  if (blueDuty != lastBlueDuty) {
    analogWrite(BLUE_PIN, blueDuty);
    lastBlueDuty = blueDuty;
  }
}

void updateMicrophone(uint32_t now) {
  uint32_t sampleTime = micros();
  if (static_cast<uint32_t>(sampleTime - lastAudioSampleAtMicros) < AUDIO_SAMPLE_INTERVAL_US) {
    return;
  }
  lastAudioSampleAtMicros = sampleTime;

  int raw = analogRead(MICROPHONE_PIN);
  if (!microphoneBaselineReady) {
    microphoneBaseline = raw;
    microphoneBaselineReady = true;
  } else {
    microphoneBaseline += (raw - microphoneBaseline) * 0.001f;
  }

  float centeredSample = raw - microphoneBaseline;
  currentMicrophoneAmplitude = fabsf(centeredSample) / 4.0f;
  microphoneEnvelope += (currentMicrophoneAmplitude - microphoneEnvelope) * 0.01f;
  microphoneBassLowPass += (centeredSample - microphoneBassLowPass) * 0.14f;
  float bassAmplitude = fabsf(microphoneBassLowPass) / 4.0f;
  microphoneBassEnvelope += (bassAmplitude - microphoneBassEnvelope) * 0.01f;
  microphoneSamples[microphoneSampleHead] = static_cast<int16_t>(constrain(static_cast<int>(centeredSample), -2048, 2047));
  microphoneSampleHead = (microphoneSampleHead + 1) % FFT_SAMPLE_COUNT;
  if (microphoneSampleCount < FFT_SAMPLE_COUNT) {
    microphoneSampleCount++;
  }

  if (calibrationRunning) {
    calibrationAmplitudeSum += microphoneEnvelope;
    calibrationSamples++;
    if (static_cast<uint32_t>(now - calibrationStartedAt) >= CALIBRATION_DURATION_MS) {
      float average = calibrationSamples == 0 ? 0 : calibrationAmplitudeSum / calibrationSamples;
      lamp.clapThreshold = static_cast<uint16_t>(constrain(static_cast<int>(average * 3.0f + 30), 30, 500));
      calibrationRunning = false;
      calibrationComplete = true;
    }
  }

  if (clapTrainingRunning) {
    if (static_cast<uint32_t>(now - clapTrainingStartedAt) >= CLAP_TRAINING_DURATION_MS) {
      clapTrainingRunning = false;
      clapTrainingTimedOut = true;
    } else if (currentMicrophoneAmplitude >= fmaxf(
                   12.0f,
                   lamp.clapThreshold * 5.0f / lamp.microphoneGainTenths)) {
      float features[CLAP_SPECTRAL_BANDS];
      if (computeClapSpectrum(features)) {
        memcpy(clapTemplate, features, sizeof(clapTemplate));
        if (saveClapTemplate()) {
          clapTemplateValid = true;
          clapTrainingComplete = true;
        } else {
          Serial.println("Could not save clap calibration");
          clapTrainingFailed = true;
        }
        clapTrainingRunning = false;
      }
    }
  }

  if (!lamp.clapEnabled || lamp.effect != EffectMode::Audio || !lamp.on || !clapTemplateValid) {
    if (currentMicrophoneAmplitude < lamp.clapThreshold * 0.5f) clapLatched = false;
    return;
  }

  float clapLevel = currentMicrophoneAmplitude * lamp.microphoneGainTenths / 10.0f;
  if (clapLevel >= lamp.clapThreshold && !clapLatched) {
    clapLatched = true;
    float features[CLAP_SPECTRAL_BANDS];
    if (computeClapSpectrum(features) && clapSpectrumSimilarity(features) >= 0.82f) {
      lamp.on = false;
    }
  } else if (clapLevel < lamp.clapThreshold * 0.5f) {
    clapLatched = false;
  }
}

void updateEffects(uint32_t now) {
  RgbColor color = lamp.color;
  uint8_t level = effectBrightness(now, color);
  writeLampOutput(color, level);
}

void setup() {
  Serial.begin(115200);
  initializeLampState();
  loadClapTemplate();

  pinMode(RED_PIN, OUTPUT);
  pinMode(GREEN_PIN, OUTPUT);
  pinMode(BLUE_PIN, OUTPUT);
  pinMode(MICROPHONE_PIN, INPUT);
  analogReadResolution(12);
  analogSetPinAttenuation(MICROPHONE_PIN, ADC_11db);
  analogWrite(RED_PIN, 0);
  analogWrite(GREEN_PIN, 0);
  analogWrite(BLUE_PIN, 0);

  randomSeed(esp_random());
  filesystemReady = LittleFS.begin(false);
  if (!filesystemReady) {
    Serial.println("LittleFS mount failed; upload the ArduinoLamp/data filesystem image");
  } else if (!LittleFS.exists("/uploads")) {
    if (!LittleFS.mkdir("/uploads")) {
      Serial.println("Could not create /uploads directory");
    }
  }

  configureRoutes();
  connectNetwork();
  server.begin();
}

void loop() {
  if (setupAccessPoint) {
    dnsServer.processNextRequest();
  }
  server.handleClient();
  uint32_t now = millis();
  updateMicrophone(now);
  if (static_cast<uint32_t>(now - lastEffectRenderAt) >= EFFECT_RENDER_INTERVAL_MS) {
    lastEffectRenderAt = now;
    updateEffects(now);
  }

  if (restartPending && static_cast<int32_t>(now - restartAt) >= 0) {
    ESP.restart();
  }
}
