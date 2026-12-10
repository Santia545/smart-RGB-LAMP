#include <Arduino.h>
#include <DNSServer.h>
#include <ESPmDNS.h>
#include <LittleFS.h>
#include <Preferences.h>
#include <WebServer.h>
#include <WiFi.h>
#include <atomic>
#include <esp_system.h>
#include <esp_timer.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

constexpr uint8_t RED_PIN = 25;
constexpr uint8_t GREEN_PIN = 26;
constexpr uint8_t BLUE_PIN = 27;
constexpr uint8_t MICROPHONE_PIN = 34;
constexpr uint8_t MAX_SEQUENCE_LENGTH = 12;
constexpr uint32_t EFFECT_RENDER_INTERVAL_MS = 5;

// Microphone sampling: an esp_timer callback reads the ADC at a fixed rate into a
// ring buffer, and loop() drains it. 8 kHz gives a 0-4 kHz spectrum for clap analysis.
constexpr uint32_t AUDIO_SAMPLE_RATE_HZ = 8000;
constexpr uint32_t AUDIO_SAMPLE_PERIOD_US = 1000000UL / AUDIO_SAMPLE_RATE_HZ;
constexpr uint32_t AUDIO_RING_SIZE = 4096;  // Power of two; ~0.5 s of headroom.
constexpr float MICROPHONE_BASELINE_SECONDS = 0.050f;
constexpr float MICROPHONE_ENVELOPE_SECONDS = 0.0035f;
constexpr float CLAP_ATTACK_SECONDS = 0.001f;
constexpr float CLAP_RELEASE_SECONDS = 0.015f;

// FIR (finite impulse response) filter applied to the microphone signal.
constexpr uint8_t FIR_TAPS = 63;  // Odd, so high-pass and band-stop designs are valid.
constexpr uint16_t FILTER_MIN_HZ = 20;
constexpr uint16_t FILTER_MAX_HZ = AUDIO_SAMPLE_RATE_HZ / 2 - 50;
constexpr uint16_t FILTER_MIN_BANDWIDTH_HZ = 50;

// Clap analysis.
constexpr uint16_t FFT_SIZE = 256;  // 32 ms at 8 kHz, 31.25 Hz per bin.
constexpr uint16_t FFT_BINS = FFT_SIZE / 2;
constexpr uint16_t CLAP_PRE_TRIGGER_SAMPLES = 80;  // Keeps the clap onset near the window centre.
constexpr uint8_t CLAP_BANDS = 20;
constexpr uint32_t CLAP_MAX_DURATION_MS = 200;
constexpr uint32_t CLAP_COOLDOWN_MS = 120;
constexpr uint32_t CLAP_RECORD_TIMEOUT_MS = 6000;
constexpr float CLAP_RECORD_THRESHOLD_SCALE = 0.6f;
constexpr float CLAP_RELEASE_SCALE = 0.5f;
constexpr float CLAP_DISTANCE_SCALE_DB = 20.0f;  // RMS band difference that scores 0 %.
constexpr float FILTER_STOPBAND_DB = -20.0f;
constexpr int8_t SPECTRUM_FLOOR_DB = -80;
constexpr uint8_t CLAP_TEMPLATE_VERSION = 1;
constexpr uint8_t DEFAULT_MINIMUM_SIMILARITY = 65;
constexpr uint32_t CALIBRATION_DURATION_MS = 5000;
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
  uint16_t pulseBpm;
  bool pulseSoft;
  bool candleFlicker;
  bool colorTemperatureEnabled;
  uint16_t colorTemperature;
  ColorStep sequence[MAX_SEQUENCE_LENGTH];
  uint8_t sequenceCount;
};

enum class FilterType : uint8_t {
  None,
  LowPass,
  HighPass,
  BandPass,
  BandStop
};

struct AudioSettings {
  FilterType filterType;
  uint16_t filterFrequencyHz;  // Cut-off, or lower edge for band filters.
  uint16_t filterUpperHz;      // Upper edge for band filters.
  uint8_t minimumSimilarity;   // Percent.
};

struct ClapTemplate {
  uint8_t version;
  uint8_t filterType;
  uint16_t filterFrequencyHz;
  uint16_t filterUpperHz;
  int8_t spectrumDb[FFT_BINS];
  float bandDb[CLAP_BANDS];
};

enum class ClapStage : uint8_t {
  Idle,
  Capturing,
  WaitingDecay,
  Cooldown
};

enum class RecordStatus : uint8_t {
  Idle,
  Recording,
  Recorded,
  Timeout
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

uint32_t lastEffectRenderAt = 0;
float microphoneBaseline = 0;
float microphoneEnvelope = 0;
float clapEnvelope = 0;
bool microphoneBaselineReady = false;
float baselineAlpha = 0;
float envelopeAlpha = 0;
float clapAttackAlpha = 0;
float clapReleaseAlpha = 0;

// Ring buffer between the sampling timer (producer) and loop() (consumer).
esp_timer_handle_t microphoneTimer = nullptr;
uint16_t audioRing[AUDIO_RING_SIZE];
std::atomic<uint32_t> audioRingHead{0};
std::atomic<uint32_t> audioRingTail{0};
std::atomic<uint32_t> audioOverruns{0};

AudioSettings audioSettings = {FilterType::None, 1000, 3000, DEFAULT_MINIMUM_SIMILARITY};
float firCoefficients[FIR_TAPS];
float firHistory[FIR_TAPS * 2];  // Stored twice so the convolution reads contiguously.
uint8_t firPosition = 0;
int8_t filterResponseDb[FFT_BINS];

float fftWindow[FFT_SIZE];
float fftReal[FFT_SIZE];
float fftImag[FFT_SIZE];
float sampleHistory[FFT_SIZE];
uint16_t sampleHistoryPosition = 0;
uint8_t bandEdges[CLAP_BANDS + 1];

ClapTemplate clapTemplate;
bool clapTemplateValid = false;
ClapStage clapStage = ClapStage::Idle;
RecordStatus recordStatus = RecordStatus::Idle;
uint32_t recordStartedAt = 0;
bool eventIsRecording = false;
uint16_t captureSamplesRemaining = 0;
uint32_t eventSamples = 0;
uint32_t eventDurationSamples = 0;
bool eventDecayed = false;
float eventReleaseLevel = 0;
uint32_t cooldownSamples = 0;
float eventBandDb[CLAP_BANDS];

bool lastEventAvailable = false;
int8_t lastEventSpectrumDb[FFT_BINS];
int16_t lastEventSimilarity = -1;
uint16_t lastEventDurationMs = 0;
const char *lastEventVerdict = "none";
bool lastEventTurnedOff = false;
uint32_t lastEventId = 0;

bool calibrationRunning = false;
bool calibrationComplete = false;
uint32_t calibrationStartedAt = 0;
float calibrationAmplitudeSum = 0;
uint32_t calibrationSamples = 0;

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
  body += "}";
  server.send(200, "application/json", body);
}

// ---------------------------------------------------------------------------
// Microphone sampling
// ---------------------------------------------------------------------------

// Runs in the esp_timer task (not an ISR), so analogRead() is allowed here.
void sampleMicrophone(void *) {
  uint32_t head = audioRingHead.load(std::memory_order_relaxed);
  uint32_t tail = audioRingTail.load(std::memory_order_acquire);
  uint16_t value = static_cast<uint16_t>(analogRead(MICROPHONE_PIN));
  if (head - tail >= AUDIO_RING_SIZE) {
    audioOverruns.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  audioRing[head & (AUDIO_RING_SIZE - 1)] = value;
  audioRingHead.store(head + 1, std::memory_order_release);
}

void startMicrophoneSampling() {
  esp_timer_create_args_t timerArgs = {};
  timerArgs.callback = &sampleMicrophone;
  timerArgs.arg = nullptr;
  timerArgs.dispatch_method = ESP_TIMER_TASK;
  timerArgs.name = "mic-sampler";
  timerArgs.skip_unhandled_events = true;
  if (esp_timer_create(&timerArgs, &microphoneTimer) != ESP_OK
      || esp_timer_start_periodic(microphoneTimer, AUDIO_SAMPLE_PERIOD_US) != ESP_OK) {
    Serial.println("Could not start microphone sampling timer");
  }
}

float smoothingAlpha(float timeConstantSeconds) {
  return 1.0f - expf(-1.0f / (timeConstantSeconds * AUDIO_SAMPLE_RATE_HZ));
}

// ---------------------------------------------------------------------------
// FIR filter (windowed-sinc design, Hamming window)
// ---------------------------------------------------------------------------

const char *filterTypeName(FilterType type) {
  switch (type) {
    case FilterType::LowPass: return "lowpass";
    case FilterType::HighPass: return "highpass";
    case FilterType::BandPass: return "bandpass";
    case FilterType::BandStop: return "bandstop";
    case FilterType::None:
    default: return "none";
  }
}

bool parseFilterType(const String &name, FilterType &type) {
  if (name == "none") type = FilterType::None;
  else if (name == "lowpass") type = FilterType::LowPass;
  else if (name == "highpass") type = FilterType::HighPass;
  else if (name == "bandpass") type = FilterType::BandPass;
  else if (name == "bandstop") type = FilterType::BandStop;
  else return false;
  return true;
}

bool isBandFilter(FilterType type) {
  return type == FilterType::BandPass || type == FilterType::BandStop;
}

bool audioSettingsValid(const AudioSettings &settings) {
  if (static_cast<uint8_t>(settings.filterType) > static_cast<uint8_t>(FilterType::BandStop)
      || settings.filterFrequencyHz < FILTER_MIN_HZ || settings.filterFrequencyHz > FILTER_MAX_HZ
      || settings.filterUpperHz < FILTER_MIN_HZ || settings.filterUpperHz > FILTER_MAX_HZ
      || settings.minimumSimilarity > 100) {
    return false;
  }
  return !isBandFilter(settings.filterType)
         || settings.filterUpperHz >= settings.filterFrequencyHz + FILTER_MIN_BANDWIDTH_HZ;
}

// Unity-DC-gain low-pass prototype.
void designLowPass(float cutoffHz, float *coefficients) {
  const int middle = (FIR_TAPS - 1) / 2;
  const float normalizedCutoff = cutoffHz / AUDIO_SAMPLE_RATE_HZ;
  float sum = 0;
  for (int index = 0; index < FIR_TAPS; index++) {
    int offset = index - middle;
    float ideal = offset == 0
                    ? 2.0f * normalizedCutoff
                    : sinf(2.0f * PI * normalizedCutoff * offset) / (PI * offset);
    float window = 0.54f - 0.46f * cosf(2.0f * PI * index / (FIR_TAPS - 1));
    coefficients[index] = ideal * window;
    sum += coefficients[index];
  }
  for (int index = 0; index < FIR_TAPS; index++) {
    coefficients[index] /= sum;
  }
}

void computeFilterResponse() {
  for (uint16_t bin = 0; bin < FFT_BINS; bin++) {
    if (audioSettings.filterType == FilterType::None) {
      filterResponseDb[bin] = 0;
      continue;
    }
    float omega = 2.0f * PI * bin / FFT_SIZE;
    float real = 0;
    float imaginary = 0;
    for (uint8_t index = 0; index < FIR_TAPS; index++) {
      real += firCoefficients[index] * cosf(omega * index);
      imaginary -= firCoefficients[index] * sinf(omega * index);
    }
    float decibels = 20.0f * log10f(sqrtf(real * real + imaginary * imaginary) + 1e-6f);
    filterResponseDb[bin] = static_cast<int8_t>(constrain(lroundf(decibels), SPECTRUM_FLOOR_DB, 6));
  }
}

void designFirFilter() {
  const int middle = (FIR_TAPS - 1) / 2;
  float lower[FIR_TAPS];
  switch (audioSettings.filterType) {
    case FilterType::LowPass:
      designLowPass(audioSettings.filterFrequencyHz, firCoefficients);
      break;
    case FilterType::HighPass:
      designLowPass(audioSettings.filterFrequencyHz, firCoefficients);
      for (int index = 0; index < FIR_TAPS; index++) firCoefficients[index] = -firCoefficients[index];
      firCoefficients[middle] += 1.0f;
      break;
    case FilterType::BandPass:
    case FilterType::BandStop:
      designLowPass(audioSettings.filterUpperHz, firCoefficients);
      designLowPass(audioSettings.filterFrequencyHz, lower);
      for (int index = 0; index < FIR_TAPS; index++) firCoefficients[index] -= lower[index];
      if (audioSettings.filterType == FilterType::BandStop) {
        for (int index = 0; index < FIR_TAPS; index++) firCoefficients[index] = -firCoefficients[index];
        firCoefficients[middle] += 1.0f;
      }
      break;
    case FilterType::None:
    default:
      for (int index = 0; index < FIR_TAPS; index++) firCoefficients[index] = index == middle ? 1.0f : 0.0f;
      break;
  }
  memset(firHistory, 0, sizeof(firHistory));
  firPosition = 0;
  computeFilterResponse();
}

float applyFirFilter(float input) {
  if (audioSettings.filterType == FilterType::None) {
    return input;
  }
  // Newest sample at firPosition, older samples follow: x[n - k] = firHistory[firPosition + k].
  firPosition = firPosition == 0 ? FIR_TAPS - 1 : firPosition - 1;
  firHistory[firPosition] = input;
  firHistory[firPosition + FIR_TAPS] = input;
  const float *samples = &firHistory[firPosition];
  float output = 0;
  for (uint8_t index = 0; index < FIR_TAPS; index++) {
    output += firCoefficients[index] * samples[index];
  }
  return output;
}

// ---------------------------------------------------------------------------
// FFT and clap spectrum comparison
// ---------------------------------------------------------------------------

void computeFft(float *real, float *imaginary) {
  for (uint16_t index = 1, reversed = 0; index < FFT_SIZE; index++) {
    uint16_t bit = FFT_SIZE >> 1;
    for (; reversed & bit; bit >>= 1) reversed ^= bit;
    reversed ^= bit;
    if (index < reversed) {
      float swapReal = real[index];
      real[index] = real[reversed];
      real[reversed] = swapReal;
      float swapImaginary = imaginary[index];
      imaginary[index] = imaginary[reversed];
      imaginary[reversed] = swapImaginary;
    }
  }

  for (uint16_t length = 2; length <= FFT_SIZE; length <<= 1) {
    float angle = -2.0f * PI / length;
    float stepReal = cosf(angle);
    float stepImaginary = sinf(angle);
    uint16_t half = length >> 1;
    for (uint16_t start = 0; start < FFT_SIZE; start += length) {
      float twiddleReal = 1.0f;
      float twiddleImaginary = 0.0f;
      for (uint16_t offset = 0; offset < half; offset++) {
        uint16_t top = start + offset;
        uint16_t bottom = top + half;
        float productReal = real[bottom] * twiddleReal - imaginary[bottom] * twiddleImaginary;
        float productImaginary = real[bottom] * twiddleImaginary + imaginary[bottom] * twiddleReal;
        real[bottom] = real[top] - productReal;
        imaginary[bottom] = imaginary[top] - productImaginary;
        real[top] += productReal;
        imaginary[top] += productImaginary;
        float nextReal = twiddleReal * stepReal - twiddleImaginary * stepImaginary;
        twiddleImaginary = twiddleReal * stepImaginary + twiddleImaginary * stepReal;
        twiddleReal = nextReal;
      }
    }
  }
}

void initializeAudioProcessing() {
  baselineAlpha = smoothingAlpha(MICROPHONE_BASELINE_SECONDS);
  envelopeAlpha = smoothingAlpha(MICROPHONE_ENVELOPE_SECONDS);
  clapAttackAlpha = smoothingAlpha(CLAP_ATTACK_SECONDS);
  clapReleaseAlpha = smoothingAlpha(CLAP_RELEASE_SECONDS);

  for (uint16_t index = 0; index < FFT_SIZE; index++) {
    fftWindow[index] = 0.5f - 0.5f * cosf(2.0f * PI * index / (FFT_SIZE - 1));  // Hann
  }

  // Log-spaced bands from 62.5 Hz (bin 2) to Nyquist, at least one bin each.
  bandEdges[0] = 2;
  for (uint8_t band = 1; band < CLAP_BANDS; band++) {
    long edge = lroundf(2.0f * powf(FFT_BINS / 2.0f, static_cast<float>(band) / CLAP_BANDS));
    if (edge <= bandEdges[band - 1]) edge = bandEdges[band - 1] + 1;
    bandEdges[band] = static_cast<uint8_t>(edge);
  }
  bandEdges[CLAP_BANDS] = FFT_BINS;
  memset(lastEventSpectrumDb, SPECTRUM_FLOOR_DB, sizeof(lastEventSpectrumDb));
}

bool bandInPassband(uint8_t band) {
  if (audioSettings.filterType == FilterType::None) return true;
  uint8_t centre = (bandEdges[band] + bandEdges[band + 1] - 1) / 2;
  return filterResponseDb[centre] >= FILTER_STOPBAND_DB;
}

// Level-independent shape comparison: RMS of the mean-removed per-band dB
// difference, mapped to 0-100 %. Bands the filter rejects are ignored.
float spectralSimilarity(const float *eventBands, const float *templateBands) {
  float differences[CLAP_BANDS];
  uint8_t count = 0;
  for (uint8_t band = 0; band < CLAP_BANDS; band++) {
    if (bandInPassband(band)) differences[count++] = eventBands[band] - templateBands[band];
  }
  if (count < 4) {
    count = 0;
    for (uint8_t band = 0; band < CLAP_BANDS; band++) differences[count++] = eventBands[band] - templateBands[band];
  }

  float mean = 0;
  for (uint8_t index = 0; index < count; index++) mean += differences[index];
  mean /= count;
  float variance = 0;
  for (uint8_t index = 0; index < count; index++) {
    float centred = differences[index] - mean;
    variance += centred * centred;
  }
  float rmsDistance = sqrtf(variance / count);
  return constrain(100.0f * (1.0f - rmsDistance / CLAP_DISTANCE_SCALE_DB), 0.0f, 100.0f);
}

// FFT of the last FFT_SIZE filtered samples: fills lastEventSpectrumDb and eventBandDb.
void analyzeCapturedEvent() {
  for (uint16_t index = 0; index < FFT_SIZE; index++) {
    fftReal[index] = sampleHistory[(sampleHistoryPosition + index) % FFT_SIZE] * fftWindow[index];
    fftImag[index] = 0;
  }
  computeFft(fftReal, fftImag);

  float maximumPower = 1e-12f;
  for (uint16_t bin = 0; bin < FFT_BINS; bin++) {
    float power = fftReal[bin] * fftReal[bin] + fftImag[bin] * fftImag[bin];
    fftReal[bin] = power;  // Reuse the buffer for the power spectrum.
    if (bin > 0 && power > maximumPower) maximumPower = power;
  }

  for (uint16_t bin = 0; bin < FFT_BINS; bin++) {
    float decibels = 10.0f * log10f(fftReal[bin] / maximumPower + 1e-9f);
    lastEventSpectrumDb[bin] = static_cast<int8_t>(constrain(lroundf(decibels), SPECTRUM_FLOOR_DB, 0));
  }
  for (uint8_t band = 0; band < CLAP_BANDS; band++) {
    float energy = 0;
    for (uint8_t bin = bandEdges[band]; bin < bandEdges[band + 1]; bin++) energy += fftReal[bin] / maximumPower;
    eventBandDb[band] = 10.0f * log10f(energy + 1e-9f);
  }

  lastEventAvailable = true;
  lastEventSimilarity = (clapTemplateValid && !eventIsRecording)
                          ? static_cast<int16_t>(lroundf(spectralSimilarity(eventBandDb, clapTemplate.bandDb)))
                          : -1;
}

bool templateMatchesCurrentFilter() {
  if (!clapTemplateValid) return true;
  FilterType type = static_cast<FilterType>(clapTemplate.filterType);
  if (type != audioSettings.filterType) return false;
  if (type == FilterType::None) return true;
  if (clapTemplate.filterFrequencyHz != audioSettings.filterFrequencyHz) return false;
  return !isBandFilter(type) || clapTemplate.filterUpperHz == audioSettings.filterUpperHz;
}

// ---------------------------------------------------------------------------
// Persistence of audio settings and the recorded clap
// ---------------------------------------------------------------------------

void loadAudioSettings() {
  if (!preferences.begin("lamp-audio", true)) {
    return;  // Nothing saved yet.
  }
  AudioSettings stored = {
    static_cast<FilterType>(preferences.getUChar("filterType", static_cast<uint8_t>(audioSettings.filterType))),
    preferences.getUShort("filterFreq", audioSettings.filterFrequencyHz),
    preferences.getUShort("filterUpper", audioSettings.filterUpperHz),
    preferences.getUChar("minSimilarity", audioSettings.minimumSimilarity)
  };
  if (audioSettingsValid(stored)) {
    audioSettings = stored;
  }
  if (preferences.getBytesLength("clapTemplate") == sizeof(ClapTemplate)) {
    preferences.getBytes("clapTemplate", &clapTemplate, sizeof(ClapTemplate));
    clapTemplateValid = clapTemplate.version == CLAP_TEMPLATE_VERSION;
  }
  preferences.end();
}

bool saveAudioSettings() {
  if (!preferences.begin("lamp-audio", false)) return false;
  bool saved = preferences.putUChar("filterType", static_cast<uint8_t>(audioSettings.filterType)) > 0
               && preferences.putUShort("filterFreq", audioSettings.filterFrequencyHz) > 0
               && preferences.putUShort("filterUpper", audioSettings.filterUpperHz) > 0
               && preferences.putUChar("minSimilarity", audioSettings.minimumSimilarity) > 0;
  preferences.end();
  return saved;
}

bool saveClapTemplate() {
  if (!preferences.begin("lamp-audio", false)) return false;
  bool saved = preferences.putBytes("clapTemplate", &clapTemplate, sizeof(ClapTemplate)) == sizeof(ClapTemplate);
  preferences.end();
  return saved;
}

bool removeClapTemplate() {
  if (!preferences.begin("lamp-audio", false)) return false;
  bool removed = !preferences.isKey("clapTemplate") || preferences.remove("clapTemplate");
  preferences.end();
  return removed;
}

void storeClapTemplate() {
  clapTemplate.version = CLAP_TEMPLATE_VERSION;
  clapTemplate.filterType = static_cast<uint8_t>(audioSettings.filterType);
  clapTemplate.filterFrequencyHz = audioSettings.filterFrequencyHz;
  clapTemplate.filterUpperHz = audioSettings.filterUpperHz;
  memcpy(clapTemplate.spectrumDb, lastEventSpectrumDb, sizeof(clapTemplate.spectrumDb));
  memcpy(clapTemplate.bandDb, eventBandDb, sizeof(clapTemplate.bandDb));
  clapTemplateValid = true;
  recordStatus = RecordStatus::Recorded;
  if (!saveClapTemplate()) {
    Serial.println("Could not save the clap template; it will be lost on restart");
  }
}

// ---------------------------------------------------------------------------
// Clap detection: trigger on level, analyse the spectrum, then confirm the
// sound decayed quickly enough to be a clap.
// ---------------------------------------------------------------------------

bool clapAnalysisActive() {
  return recordStatus == RecordStatus::Recording || lamp.effect == EffectMode::Audio;
}

float clapTriggerLevel() {
  return recordStatus == RecordStatus::Recording
           ? lamp.clapThreshold * CLAP_RECORD_THRESHOLD_SCALE
           : lamp.clapThreshold;
}

void finishClapEvent(const char *verdict) {
  uint32_t durationMs = (eventDecayed ? eventDurationSamples : eventSamples) * 1000UL / AUDIO_SAMPLE_RATE_HZ;
  lastEventDurationMs = static_cast<uint16_t>(durationMs > 65535 ? 65535 : durationMs);
  lastEventVerdict = verdict;
  lastEventId++;
  clapStage = ClapStage::Cooldown;
  cooldownSamples = 0;
}

void decideClapEvent() {
  lastEventTurnedOff = false;
  if (eventDurationSamples > CLAP_MAX_DURATION_MS * AUDIO_SAMPLE_RATE_HZ / 1000) {
    finishClapEvent("tooLong");
    return;
  }
  if (clapTemplateValid && lastEventSimilarity < audioSettings.minimumSimilarity) {
    finishClapEvent("spectrum");
    return;
  }
  if (lamp.clapEnabled && lamp.effect == EffectMode::Audio && lamp.on) {
    lamp.on = false;
    lastEventTurnedOff = true;
  }
  finishClapEvent("clap");
}

void updateClapDetector(float level) {
  if (clapStage == ClapStage::Idle) {
    if (!clapAnalysisActive() || level < clapTriggerLevel()) return;
    eventIsRecording = recordStatus == RecordStatus::Recording;
    eventReleaseLevel = clapTriggerLevel() * CLAP_RELEASE_SCALE;
    eventSamples = 0;
    eventDurationSamples = 0;
    eventDecayed = false;
    captureSamplesRemaining = FFT_SIZE - CLAP_PRE_TRIGGER_SAMPLES - 1;
    clapStage = ClapStage::Capturing;
    return;
  }

  if (clapStage == ClapStage::Cooldown) {
    cooldownSamples = level < eventReleaseLevel ? cooldownSamples + 1 : 0;
    if (cooldownSamples >= CLAP_COOLDOWN_MS * AUDIO_SAMPLE_RATE_HZ / 1000) clapStage = ClapStage::Idle;
    return;
  }

  eventSamples++;
  if (!eventDecayed && level < eventReleaseLevel) {
    eventDecayed = true;
    eventDurationSamples = eventSamples;
  }

  if (clapStage == ClapStage::Capturing) {
    if (--captureSamplesRemaining > 0) return;
    analyzeCapturedEvent();
    if (eventIsRecording) {
      storeClapTemplate();
      lastEventTurnedOff = false;
      finishClapEvent("template");
      return;
    }
    clapStage = ClapStage::WaitingDecay;
  }

  if (eventDecayed) {
    decideClapEvent();
  } else if (eventSamples > CLAP_MAX_DURATION_MS * AUDIO_SAMPLE_RATE_HZ / 1000) {
    lastEventTurnedOff = false;
    finishClapEvent("tooLong");
  }
}

void processAudioSample(uint16_t raw) {
  if (!microphoneBaselineReady) {
    microphoneBaseline = raw;
    microphoneBaselineReady = true;
  } else {
    microphoneBaseline += (raw - microphoneBaseline) * baselineAlpha;
  }

  // Scale the 12-bit ADC to the 0-1023 range the thresholds and sliders use.
  float filtered = applyFirFilter((raw - microphoneBaseline) / 4.0f);
  float amplitude = fabsf(filtered);
  microphoneEnvelope += (amplitude - microphoneEnvelope) * envelopeAlpha;
  clapEnvelope += (amplitude - clapEnvelope) * (amplitude > clapEnvelope ? clapAttackAlpha : clapReleaseAlpha);

  sampleHistory[sampleHistoryPosition] = filtered;
  sampleHistoryPosition = (sampleHistoryPosition + 1) % FFT_SIZE;

  float clapLevel = clapEnvelope * lamp.microphoneGainTenths / 10.0f;
  if (calibrationRunning) {
    calibrationAmplitudeSum += clapLevel;
    calibrationSamples++;
  }
  updateClapDetector(clapLevel);
}

void processAudioSamples() {
  uint32_t tail = audioRingTail.load(std::memory_order_relaxed);
  uint32_t head = audioRingHead.load(std::memory_order_acquire);
  while (tail != head) {
    processAudioSample(audioRing[tail & (AUDIO_RING_SIZE - 1)]);
    tail++;
  }
  audioRingTail.store(tail, std::memory_order_release);
}

void updateAudioTimers(uint32_t now) {
  if (calibrationRunning && static_cast<uint32_t>(now - calibrationStartedAt) >= CALIBRATION_DURATION_MS) {
    float average = calibrationSamples == 0 ? 0 : calibrationAmplitudeSum / calibrationSamples;
    lamp.clapThreshold = static_cast<uint16_t>(constrain(static_cast<int>(average * 3.0f + 30), 30, 500));
    calibrationRunning = false;
    calibrationComplete = true;
  }

  bool capturingRecording = eventIsRecording && clapStage == ClapStage::Capturing;
  if (recordStatus == RecordStatus::Recording && !capturingRecording
      && static_cast<uint32_t>(now - recordStartedAt) >= CLAP_RECORD_TIMEOUT_MS) {
    recordStatus = RecordStatus::Timeout;
  }
}

// ---------------------------------------------------------------------------
// Audio HTTP handlers
// ---------------------------------------------------------------------------

const char *recordStatusName(RecordStatus status) {
  switch (status) {
    case RecordStatus::Recording: return "recording";
    case RecordStatus::Recorded: return "recorded";
    case RecordStatus::Timeout: return "timeout";
    case RecordStatus::Idle:
    default: return "idle";
  }
}

void appendDecibelArray(String &body, const int8_t *values) {
  body += '[';
  for (uint16_t bin = 0; bin < FFT_BINS; bin++) {
    if (bin > 0) body += ',';
    body += String(static_cast<int>(values[bin]));
  }
  body += ']';
}

void handleAudioAnalysis() {
  String body;
  body.reserve(2800);
  body += "{\"sampleRate\":";
  body += String(AUDIO_SAMPLE_RATE_HZ);
  body += ",\"fftSize\":";
  body += String(FFT_SIZE);
  body += ",\"filter\":{\"type\":\"";
  body += filterTypeName(audioSettings.filterType);
  body += "\",\"frequency\":";
  body += String(audioSettings.filterFrequencyHz);
  body += ",\"upper\":";
  body += String(audioSettings.filterUpperHz);
  body += "},\"minimumSimilarity\":";
  body += String(audioSettings.minimumSimilarity);
  body += ",\"maxClapMs\":";
  body += String(CLAP_MAX_DURATION_MS);
  body += ",\"recordStatus\":\"";
  body += recordStatusName(recordStatus);
  body += "\",\"templateValid\":";
  body += clapTemplateValid ? "true" : "false";
  body += ",\"templateFilterMatches\":";
  body += templateMatchesCurrentFilter() ? "true" : "false";
  body += ",\"overruns\":";
  body += String(audioOverruns.load(std::memory_order_relaxed));
  body += ",\"filterResponse\":";
  appendDecibelArray(body, filterResponseDb);
  body += ",\"template\":";
  if (clapTemplateValid) {
    appendDecibelArray(body, clapTemplate.spectrumDb);
  } else {
    body += "null";
  }
  body += ",\"event\":";
  if (lastEventAvailable && lastEventId > 0) {
    body += "{\"id\":";
    body += String(lastEventId);
    body += ",\"verdict\":\"";
    body += lastEventVerdict;
    body += "\",\"similarity\":";
    body += String(lastEventSimilarity);
    body += ",\"durationMs\":";
    body += String(lastEventDurationMs);
    body += ",\"turnedOff\":";
    body += lastEventTurnedOff ? "true" : "false";
    body += ",\"spectrum\":";
    appendDecibelArray(body, lastEventSpectrumDb);
    body += '}';
  } else {
    body += "null";
  }
  body += '}';
  server.send(200, "application/json", body);
}

void handleAudioSettings() {
  AudioSettings candidate = audioSettings;
  int value = 0;
  if (server.hasArg("filterType") && !parseFilterType(server.arg("filterType"), candidate.filterType)) {
    server.send(400, "text/plain", "Invalid filter type");
    return;
  }
  if (!parseIntegerArgument("filterFrequency", FILTER_MIN_HZ, FILTER_MAX_HZ, value)) {
    server.send(400, "text/plain", "Invalid filter frequency");
    return;
  }
  if (server.hasArg("filterFrequency")) candidate.filterFrequencyHz = static_cast<uint16_t>(value);
  if (!parseIntegerArgument("filterUpper", FILTER_MIN_HZ, FILTER_MAX_HZ, value)) {
    server.send(400, "text/plain", "Invalid upper filter frequency");
    return;
  }
  if (server.hasArg("filterUpper")) candidate.filterUpperHz = static_cast<uint16_t>(value);
  if (!parseIntegerArgument("minimumSimilarity", 0, 100, value)) {
    server.send(400, "text/plain", "Invalid minimum similarity");
    return;
  }
  if (server.hasArg("minimumSimilarity")) candidate.minimumSimilarity = static_cast<uint8_t>(value);
  if (!audioSettingsValid(candidate)) {
    server.send(400, "text/plain", "The upper frequency must be at least 50 Hz above the lower frequency");
    return;
  }

  bool filterChanged = candidate.filterType != audioSettings.filterType
                       || candidate.filterFrequencyHz != audioSettings.filterFrequencyHz
                       || candidate.filterUpperHz != audioSettings.filterUpperHz;
  audioSettings = candidate;
  if (filterChanged) {
    designFirFilter();
  }
  if (!saveAudioSettings()) {
    server.send(500, "text/plain", "Settings applied but could not be saved");
    return;
  }
  server.send(200, "text/plain", "OK");
}

void handleRecordClap() {
  recordStatus = RecordStatus::Recording;
  recordStartedAt = millis();
  clapStage = ClapStage::Idle;
  server.send(202, "text/plain", "Clap recording started");
}

void handleDeleteClapTemplate() {
  if (recordStatus == RecordStatus::Recording) {
    recordStatus = RecordStatus::Idle;
  }
  clapTemplateValid = false;
  if (!removeClapTemplate()) {
    server.send(500, "text/plain", "Could not delete the saved clap");
    return;
  }
  server.send(200, "text/plain", "Clap deleted");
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
  server.on("/audioAnalysis", HTTP_GET, handleAudioAnalysis);
  server.on("/audioSettings", HTTP_POST, handleAudioSettings);
  server.on("/recordClap", HTTP_POST, handleRecordClap);
  server.on("/clapTemplate", HTTP_DELETE, handleDeleteClapTemplate);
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
      if (gainedLevel <= lamp.microphoneSensitivity) return 0;
      float range = 1023.0f - lamp.microphoneSensitivity;
      float level = (gainedLevel - lamp.microphoneSensitivity) / range;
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

void updateEffects(uint32_t now) {
  RgbColor color = lamp.color;
  uint8_t level = effectBrightness(now, color);
  writeLampOutput(color, level);
}

void setup() {
  Serial.begin(115200);
  initializeLampState();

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

  initializeAudioProcessing();
  loadAudioSettings();
  designFirFilter();

  configureRoutes();
  connectNetwork();
  server.begin();
  startMicrophoneSampling();  // After the blocking Wi-Fi connect, so the ring buffer does not overflow.
}

void loop() {
  if (setupAccessPoint) {
    dnsServer.processNextRequest();
  }
  server.handleClient();
  uint32_t now = millis();
  processAudioSamples();
  updateAudioTimers(now);
  if (static_cast<uint32_t>(now - lastEffectRenderAt) >= EFFECT_RENDER_INTERVAL_MS) {
    lastEffectRenderAt = now;
    updateEffects(now);
  }

  if (restartPending && static_cast<int32_t>(now - restartAt) >= 0) {
    ESP.restart();
  }
}
