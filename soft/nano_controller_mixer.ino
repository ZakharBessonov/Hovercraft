// Transmitter for classic Arduino Nano or Uno.
// VRX -> A2, VRY -> A3, potentiometer -> A4.
// Boat outputs: LEFT rear D2, RIGHT rear D3, lift D4.
// Protocol version 4.

#include <SPI.h>
#include <RH_NRF905.h>

// true: moving UP decreases A3.
const bool UP_IS_LOW = true;
const bool REVERSE_STEERING = false;

// Set false if the external potentiometer is absent.
const bool USE_POT_MOTOR = true;

const int DEAD_ZONE = 30;
const uint8_t PROTOCOL_VERSION = 4;

uint16_t centerX = 512;
uint16_t centerY = 512;

bool inputOK = false;
unsigned long lastPrint = 0;

// nRF905: CE = D8, TX_EN = D9, CSN = D10.
// MOSI = D11, MISO = D12, SCK = D13.
// VCC and PWR_UP = 3.3 V.
RH_NRF905 radio(8, 9, 10);

const uint16_t CHANNEL = 108;
uint8_t networkAddress[] = {0x42, 0x4F, 0x41, 0x54};

void stopWithError(const __FlashStringHelper *message) {
  Serial.println(message);

  while (true) {
    delay(1000);
  }
}

void setupRadio() {
  Serial.begin(115200);
  delay(1000);

  if (!radio.init()) {
    stopWithError(F("ERROR: radio.init"));
  }

  radio.setModeIdle();

  uint8_t saved = radio.spiReadRegister(0);

  radio.spiWriteRegister(0, 0x5A);
  bool spiOK = (radio.spiReadRegister(0) == 0x5A);

  radio.spiWriteRegister(0, 0xA5);
  spiOK = (radio.spiReadRegister(0) == 0xA5) && spiOK;

  radio.spiWriteRegister(0, saved);

  if (!spiOK) {
    stopWithError(
      F("ERROR: SPI write/read; check VCC, GND, CSN, MOSI, MISO, SCK")
    );
  }

  radio.setChannel(CHANNEL, false);
  radio.setNetworkAddress(networkAddress, sizeof(networkAddress));
  radio.setRF(RH_NRF905::TransmitPowerm10dBm);

  bool configOK = (radio.spiReadRegister(0) == 0x6C);

  for (uint8_t i = 0; i < sizeof(networkAddress); ++i) {
    configOK =
      (radio.spiReadRegister(5 + i) == networkAddress[i]) && configOK;
  }

  if (!configOK) {
    stopWithError(F("ERROR: radio configuration readback"));
  }

  Serial.println(
    F("SPI OK, REG0=0x6C, channel=108, band=433 MHz")
  );
}

uint16_t readInput(uint8_t pin) {
  analogRead(pin);

  uint16_t sum = 0;

  for (uint8_t i = 0; i < 8; ++i) {
    sum += analogRead(pin);
  }

  return sum / 8;
}

void measureCenter() {
  uint32_t sx = 0;
  uint32_t sy = 0;

  for (uint8_t i = 0; i < 32; ++i) {
    sx += readInput(A2);
    sy += readInput(A3);
    delay(2);
  }

  centerX = sx / 32;
  centerY = sy / 32;

  inputOK =
    centerX >= 200 && centerX <= 823 &&
    centerY >= 200 && centerY <= 823;

  Serial.print(F("CENTER A2="));
  Serial.print(centerX);
  Serial.print(F(" A3="));
  Serial.println(centerY);

  if (!inputOK) {
    Serial.println(
      F("BAD_CENTER: release stick/check wiring, then restart transmitter")
    );
  }
}

uint8_t steeringFromX(uint16_t x) {
  int command = 90;

  const int leftEdge = centerX - DEAD_ZONE;
  const int rightEdge = centerX + DEAD_ZONE;

  if (x < leftEdge) {
    command -= map(leftEdge - x, 0, leftEdge, 0, 45);
  } else if (x > rightEdge) {
    command += map(x - rightEdge, 0, 1023 - rightEdge, 0, 45);
  }

  if (REVERSE_STEERING) {
    command = 180 - command;
  }

  return static_cast<uint8_t>(command);
}

uint16_t throttleFromY(uint16_t y) {
  const int GAS_DEAD_ZONE = 100;

  if (UP_IS_LOW) {
    if (y >= centerY - GAS_DEAD_ZONE) {
      return 0;
    }

    return static_cast<uint16_t>(
      map(y, centerY - GAS_DEAD_ZONE, 0, 0, 1023)
    );
  }

  if (y <= centerY + GAS_DEAD_ZONE) {
    return 0;
  }

  return static_cast<uint16_t>(
    map(y, centerY + GAS_DEAD_ZONE, 1023, 0, 1023)
  );
}

void setup() {
  setupRadio();

  pinMode(A2, INPUT);
  pinMode(A3, INPUT);
  pinMode(A4, INPUT);

  Serial.println(
    F("Release joystick now. FIXED A2=STEERING, A3=THROTTLE")
  );

  delay(1000);
  measureCenter();

  Serial.println(
    F("READY: center/down=stop; up=throttle. Monitor 115200 baud")
  );
}

void loop() {
  uint16_t rawX = readInput(A2);
  uint16_t rawY = readInput(A3);

  uint16_t pot = USE_POT_MOTOR ? readInput(A4) : 0;
  uint16_t throttle = inputOK ? throttleFromY(rawY) : 0;
  uint8_t steering = inputOK ? steeringFromX(rawX) : 90;
  uint16_t sentPot = inputOK ? pot : 0;

  uint8_t packet[8] = {
    0xC7,
    PROTOCOL_VERSION,
    static_cast<uint8_t>(inputOK ? 1 : 0),
    static_cast<uint8_t>(sentPot),
    static_cast<uint8_t>(sentPot >> 8),
    steering,
    static_cast<uint8_t>(throttle),
    static_cast<uint8_t>(throttle >> 8)
  };

  radio.setModeIdle();
  bool sent = radio.send(packet, sizeof(packet));

  if (sent) {
    unsigned long started = millis();

    while (radio.isSending() && millis() - started < 100UL) {
      delay(1);
    }

    sent = !radio.isSending();
  }

  radio.setModeIdle();

  if (!sent) {
    Serial.println(F("TX_ERROR"));
  }

  if (millis() - lastPrint >= 250UL) {
    lastPrint = millis();

    Serial.print(F("A2="));
    Serial.print(rawX);

    Serial.print(F(" A3="));
    Serial.print(rawY);

    Serial.print(F(" STEER="));
    Serial.print(static_cast<int>(steering) - 90);

    Serial.print(F(" THR="));
    Serial.print(throttle);

    Serial.print(F(" POT="));
    Serial.print(pot);

    Serial.print(F(" INPUT_OK="));
    Serial.println(inputOK ? 1 : 0);
  }

  delay(40);
}