/*
  Candle flicker LED for Arduino Uno
  LED connected to pin 8 through a resistor
*/

const byte ledPin = 2;

uint8_t Rand(void) {
  static uint32_t Z = 0;

  // 32-bit LFSR, using inverted values so it works from zero as well
  if (Z & 1u) {
    Z = (Z >> 1);
  } else {
    Z = (Z >> 1) ^ 0x7FFFF159u;
  }

  return (uint8_t)Z;
}

// Global state
uint8_t PWM_CTR = 0;     // 4-bit counter
uint8_t FRAME_CTR = 0;   // 5-bit counter
uint8_t PWM_VAL = 0;     // 4-bit brightness
uint8_t NEXTBRIGHT = 0; // 4-bit target brightness
uint8_t RAND = 0;       // 5-bit random value
uint8_t randflag = 0;   // update flag

void setup() {
  pinMode(ledPin, OUTPUT);
  digitalWrite(ledPin, LOW);
}

void loop() {
  delayMicroseconds(1000000 / 440 / 16);  // ~142 us

  // PWM
  PWM_CTR++;
  PWM_CTR &= 0x0F;  // wrap to 4 bits

  if (PWM_CTR <= PWM_VAL) {
    digitalWrite(ledPin, HIGH);
  } else {
    digitalWrite(ledPin, LOW);
  }

  // Frame update
  if (PWM_CTR == 0) {
    FRAME_CTR++;
    FRAME_CTR &= 0x1F;  // wrap to 5 bits

    // Generate a new random number every 8 cycles
    if ((FRAME_CTR & 0x07) == 0) {
      RAND = Rand() & 0x1F;

      if ((RAND & 0x0C) != 0) {
        randflag = 1;
      } else {
        randflag = 0;
      }
    }

    // New frame: reload PWM value
    if (FRAME_CTR == 0) {
      PWM_VAL = NEXTBRIGHT;
      randflag = 1;
    }

    if (randflag) {
      NEXTBRIGHT = (RAND > 15) ? 15 : RAND;
    }
  }
}