# Smart RGB Lamp (ESP32)

`ArduinoLamp.ino` is the single firmware sketch for the ESP32 Dev Module. It serves the browser UI from LittleFS and drives the lamp directly; the former ESP8266 web-server sketch and Arduino Uno sketch are no longer part of the runtime.

## Wiring

| Function | ESP32 pin |
| --- | --- |
| Red MOSFET gate | GPIO 25 |
| Green MOSFET gate | GPIO 26 |
| Blue MOSFET gate | GPIO 27 |
| Analog microphone output | GPIO 34 |

Connect the common-anode RGB strip to its 5 V supply. Connect each color return to the drain of its own logic-level N-channel MOSFET, connect each MOSFET source to ground, and connect its gate to the corresponding GPIO. Join the ESP32 and strip-supply grounds. The microphone is powered from 3.3 V; connect its analog output to GPIO 34 and share ground. Keep the ADC signal within 0–3.3 V.

Brightness is a PWM multiplier applied to each color channel: `channel × brightness / 255`. There is no separate brightness output pin.

## Arduino IDE setup

1. Install the Espressif ESP32 board package and select **ESP32 Dev Module**.
2. Open `ArduinoLamp.ino`.
3. Upload the contents of `ArduinoLamp/data` to the ESP32 LittleFS filesystem using an ESP32 LittleFS upload tool. Select a partition scheme with enough filesystem space; the sketch reports a filesystem error rather than formatting the filesystem if it cannot mount.
4. Upload the sketch.
5. On first boot, open the Serial Monitor at 115200 baud. Connect to the `SmartRGBLamp-Setup` access point using the temporary password printed there. The captive portal should open automatically; if it does not, visit `http://192.168.4.1/`. Save the home Wi-Fi credentials. On successful connection, open `http://smart-rgb-lamp.local/` or the ESP32's IP address. Use **Restablecer Wi-Fi de la lampara** on the control page to erase the saved credentials and restart into setup mode.

The firmware uses the ESP32 Arduino core's Wi-Fi, `WebServer`, `DNSServer`, `Preferences`, mDNS, and LittleFS APIs; no external Arduino libraries are required. The UI assets must be uploaded separately to LittleFS.

## Effects

All effects, including microphone sampling, are updated from `loop()` using elapsed-time checks. The firmware does not use audio interrupts or blocking `delay()` calls. Available modes are static RGB, rainbow, color sequence, breathing, audio-reactive brightness with optional clap shutoff and ambient calibration, soft/hard pulse, and candle flicker with optional color temperature. In the Audio panel, **Analizar espectro del aplauso** records one clap using a 128-sample FFT and stores its spectral profile. The **Apagar con Aplauso** switch is enabled after training and turns the lamp off only when a loud sound also matches that profile; it works independently of the Audio lighting effect. Train again if the microphone position or room changes.

The sketches in `effectstoinclude` are retained as reference prototypes; Arduino IDE does not compile files in that subdirectory as part of this sketch.
