#define bufferSize 4
const int micPin = A0;
const int baselineOffset = 512;  // midpoint for a 5 V supply and 10-bit ADC
int noise = 0;
void setup() {

  pinMode(micPin, INPUT);
  pinMode(LED_BUILTIN, OUTPUT);
  Serial.begin(74880);
  Serial.setTimeout(50);
}

void loop() {
  static int baseline = baselineOffset;
  int raw = analogRead(micPin);
  if (Serial.available() > 0) {
    String input = Serial.readStringUntil('\n');
    input.trim();
    if (input.length() > 0) {
      noise = input.toInt();
    }
  }
  // Track the DC offset slowly so the signal is centered around zero.
  //baseline += (raw - baseline) / smoothing;
  static int count = 0;
  // Amplitude relative to the baseline; positive/negative around zero.
  static int avg = 0;
  static int sum = 0;
  int amplitude = raw - baseline;
  amplitude = constrain(abs(amplitude), 0, 512);
  if (count < bufferSize) {
    sum += amplitude;
    count++;
  } else {
    avg = sum / bufferSize;
    sum = 0;
    count = 0;
  }
  avg = avg > noise ? avg :0 ;
  analogWrite(LED_BUILTIN, map(avg, 0, 512, 0, 255));
  Serial.print("top:");
  Serial.println(1023);
  Serial.print("baseline:");
  Serial.println(baseline);
  Serial.print("raw:");
  Serial.println(raw);
  Serial.print("avg:");
  Serial.println(avg);
  Serial.print("bottom:");
  Serial.println(0);
  Serial.print("amplitude:");
  Serial.println(amplitude);
  Serial.print("noise:");
  Serial.println(noise);
}