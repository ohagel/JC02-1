#include <Arduino.h>

// ----------------- Pin mapping (your wiring) -----------------
static const int SENSOR_RX_PIN = D9; // ESP RX  <- sensor TX (yellow)
static const int SENSOR_TX_PIN = D8; // ESP TX  -> sensor RX (black)

// ----------------- JC02 commands -----------------
static const uint8_t CMD_SINGLE[]      = {0xAE,0xA7,0x04,0x00,0x05,0x09,0xBC,0xBE};
static const uint8_t CMD_CONT_START[]  = {0xAE,0xA7,0x04,0x00,0x0E,0x12,0xBC,0xBE};
static const uint8_t CMD_CONT_STOP[]   = {0xAE,0xA7,0x04,0x00,0x0F,0x13,0xBC,0xBE};
static const uint8_t CMD_SET_115200[]  = {0xAE,0xA7,0x05,0x00,0x0C,0x01,0x02,0xBC,0xBE};

// Response commands
static const uint8_t RESP_MEAS_OK_CMD   = 0x85;
static const uint8_t RESP_MEAS_FAIL_CMD = 0x0E;  // confirmed by your device output

// ----------------- Helpers -----------------
static uint8_t checksum_calc(uint8_t len, uint8_t addr, uint8_t cmd, const uint8_t *data, size_t dataLen) {
  uint16_t s = 0;
  s += len; s += addr; s += cmd;
  for (size_t i = 0; i < dataLen; i++) s += data[i];
  return (uint8_t)(s & 0xFF);
}

static int16_t i16_be(const uint8_t *p) {
  uint16_t u = ((uint16_t)p[0] << 8) | (uint16_t)p[1];
  return (int16_t)u;
}

static const char* unit_name(uint8_t unit_code) {
  if (unit_code == 0x01) return "m";
  if (unit_code == 0x02) return "yd";
  if (unit_code == 0x03) return "ft";
  return "unknown";
}

static float tenths_to_meters(int16_t tenths, uint8_t unit_code) {
  float v = tenths / 10.0f;
  if (unit_code == 0x01) return v;            // 0.1 m
  if (unit_code == 0x02) return v * 0.9144f;  // 0.1 yard -> meters
  if (unit_code == 0x03) return v * 0.3048f;  // 0.1 foot -> meters
  return v;
}

static void drainSensorRx() {
  while (Serial1.available()) (void)Serial1.read();
}

static void json_kv_str(const char* k, const char* v, bool comma=true) {
  Serial.print("\""); Serial.print(k); Serial.print("\":");
  Serial.print("\""); Serial.print(v); Serial.print("\"");
  if (comma) Serial.print(",");
}

static void json_kv_bool(const char* k, bool v, bool comma=true) {
  Serial.print("\""); Serial.print(k); Serial.print("\":");
  Serial.print(v ? "true" : "false");
  if (comma) Serial.print(",");
}

static void json_kv_int(const char* k, long v, bool comma=true) {
  Serial.print("\""); Serial.print(k); Serial.print("\":");
  Serial.print(v);
  if (comma) Serial.print(",");
}

static void json_kv_float(const char* k, float v, int decimals=1, bool comma=true) {
  Serial.print("\""); Serial.print(k); Serial.print("\":");
  Serial.print(v, decimals);
  if (comma) Serial.print(",");
}

// Read one framed response: AE A7 LEN ... CHECKSUM BC BE
static bool readFrame(uint8_t *out, size_t outCap, size_t &outN, uint32_t timeoutMs) {
  outN = 0;
  uint32_t t0 = millis();

  // Find header AE A7
  bool got = false;
  while (millis() - t0 < timeoutMs) {
    int b = Serial1.read();
    if (b < 0) { delay(1); continue; }
    if ((uint8_t)b == 0xAE) {
      // wait for A7
      while (millis() - t0 < timeoutMs) {
        int b2 = Serial1.read();
        if (b2 < 0) { delay(1); continue; }
        if ((uint8_t)b2 == 0xA7) { got = true; break; }
        else break; // restart
      }
      if (got) break;
    }
  }
  if (!got) return false;

  // LEN
  while (millis() - t0 < timeoutMs) {
    int lb = Serial1.read();
    if (lb < 0) { delay(1); continue; }

    uint8_t LEN = (uint8_t)lb;
    size_t total = 2 + (size_t)LEN + 2;
    if (total > outCap) return false;

    out[0] = 0xAE;
    out[1] = 0xA7;
    out[2] = LEN;

    // Remaining LEN-1 bytes (ADDR..CHECKSUM)
    for (size_t i = 0; i < (size_t)LEN - 1; i++) {
      while (millis() - t0 < timeoutMs) {
        int x = Serial1.read();
        if (x < 0) { delay(1); continue; }
        out[3 + i] = (uint8_t)x;
        break;
      }
      if (millis() - t0 >= timeoutMs) return false;
    }

    // Wrap
    for (int i = 0; i < 2; i++) {
      while (millis() - t0 < timeoutMs) {
        int x = Serial1.read();
        if (x < 0) { delay(1); continue; }
        out[2 + LEN + i] = (uint8_t)x;
        break;
      }
      if (millis() - t0 >= timeoutMs) return false;
    }

    if (out[2 + LEN] != 0xBC || out[2 + LEN + 1] != 0xBE) return false;

    outN = total;
    return true;
  }
  return false;
}

// JSON output for measurement frames
static void handleFrameAsJson(const uint8_t *f, size_t n) {
  // Basic sanity
  if (n < 8 || f[0] != 0xAE || f[1] != 0xA7 || f[n-2] != 0xBC || f[n-1] != 0xBE) {
    Serial.println("{\"type\":\"err\",\"reason\":\"bad_frame\"}");
    return;
  }

  uint8_t LEN  = f[2];
  uint8_t ADDR = f[3];
  uint8_t CMD  = f[4];

  size_t expected = 2 + (size_t)LEN + 2;
  bool len_ok = (expected == n);

  if (LEN < 4) {
    Serial.println("{\"type\":\"err\",\"reason\":\"len_too_small\"}");
    return;
  }

  // checksum byte is last byte before wrap
  uint8_t checksum = f[n - 3];

  // data length = LEN - 4, data starts at index 5
  size_t dataLen = (size_t)(LEN - 4);
  const uint8_t *data = &f[5];

  uint8_t calc = checksum_calc(LEN, ADDR, CMD, data, dataLen);
  bool chk_ok = (calc == checksum);

  // Handle fail/ok measurement
  if (CMD == RESP_MEAS_FAIL_CMD) {
    Serial.print("{");
    json_kv_str("type","meas");
    json_kv_bool("ok",false);
    json_kv_str("reason","measurement_failed");
    json_kv_int("cmd", CMD);
    json_kv_bool("checksum_ok", chk_ok);
    json_kv_bool("len_ok", len_ok, false);
    Serial.println("}");
    return;
  }

  if (CMD == RESP_MEAS_OK_CMD) {
    // Expect MMSG = 19 bytes
    if (dataLen != 19) {
      Serial.print("{");
      json_kv_str("type","err");
      json_kv_str("reason","bad_mmsg_len");
      json_kv_int("got", (long)dataLen);
      json_kv_bool("checksum_ok", chk_ok);
      json_kv_bool("len_ok", len_ok, false);
      Serial.println("}");
      return;
    }

    if (!chk_ok) {
      Serial.print("{");
      json_kv_str("type","err");
      json_kv_str("reason","checksum");
      json_kv_int("calc", calc);
      json_kv_int("frame", checksum, false);
      Serial.println("}");
      return;
    }

    int16_t crow_tenths = i16_be(&data[2]);
    uint8_t unit_code = data[18];
    float meters = tenths_to_meters(crow_tenths, unit_code);

    Serial.print("{");
    json_kv_str("type","meas");
    json_kv_bool("ok",true);
    json_kv_float("m", meters, 1);
    json_kv_int("raw_tenths", crow_tenths);
    json_kv_int("unit_code", unit_code);
    json_kv_str("unit", unit_name(unit_code));
    json_kv_bool("checksum_ok", true);
    json_kv_bool("len_ok", len_ok, false);
    Serial.println("}");
    return;
  }

  // Other frame types
  Serial.print("{");
  json_kv_str("type","err");
  json_kv_str("reason","unexpected_cmd");
  json_kv_int("cmd", CMD);
  json_kv_bool("checksum_ok", chk_ok);
  json_kv_bool("len_ok", len_ok, false);
  Serial.println("}");
}

// ----------------- Sensor UART baud control -----------------
static uint32_t sensorBaud = 9600;

static void setSensorUartBaud(uint32_t baud) {
  sensorBaud = baud;
  Serial1.end();
  delay(20);
  Serial1.begin(sensorBaud, SERIAL_8N1, SENSOR_RX_PIN, SENSOR_TX_PIN);
  delay(20);
}

static void sendCmd(const uint8_t *cmd, size_t n) {
  drainSensorRx();
  Serial1.write(cmd, n);
  Serial1.flush();
}

// ----------------- USB command parser (JSON responses) -----------------
static bool readUsbLine(String &outLine) {
  static String buf;
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == '\r' || c == '\n') {
      if (buf.length() == 0) continue;
      outLine = buf;
      buf = "";
      return true;
    } else {
      if (buf.length() < 120) buf += c;
    }
  }
  return false;
}

static void json_ack(const char* cmd, const char* state = nullptr, long value = LONG_MIN) {
  Serial.print("{");
  json_kv_str("type","ack");
  json_kv_str("cmd",cmd, state || value != LONG_MIN);
  if (state) {
    json_kv_str("state", state, value != LONG_MIN);
  }
  if (value != LONG_MIN) {
    json_kv_int("value", value, false);
  } else if (state) {
    Serial.print("\"_end\":true"); // harmless sentinel to avoid trailing comma (won't happen often)
    Serial.print("\b\b\b\b\b\b\b\b\b\b\b"); // remove it visually? nope — keep simpler:
    // We'll avoid this trick. We'll just emit without it in practice.
  }
  // Simpler: end JSON properly (we already manage commas in callers below)
  Serial.println("}");
}

// Simpler ack writers without comma juggling
static void ack_simple(const char* cmd, const char* state) {
  Serial.print("{");
  json_kv_str("type","ack");
  json_kv_str("cmd",cmd);
  json_kv_str("state",state,false);
  Serial.println("}");
}
static void ack_baud(long baud) {
  Serial.print("{");
  json_kv_str("type","ack");
  json_kv_str("cmd","baud");
  json_kv_int("value",baud,false);
  Serial.println("}");
}
static void err_reason(const char* reason) {
  Serial.print("{");
  json_kv_str("type","err");
  json_kv_str("reason",reason,false);
  Serial.println("}");
}

void setup() {
  Serial.begin(115200);
  delay(300);

  Serial1.begin(sensorBaud, SERIAL_8N1, SENSOR_RX_PIN, SENSOR_TX_PIN);
  delay(100);

  // Single JSON “hello” line so the PC knows the device is alive
  Serial.print("{");
  json_kv_str("type","hello");
  json_kv_str("dev","JC02_bridge");
  json_kv_int("usb_baud",115200);
  json_kv_int("sensor_baud",(long)sensorBaud);
  json_kv_int("rx_pin",SENSOR_RX_PIN);
  json_kv_int("tx_pin",SENSOR_TX_PIN,false);
  Serial.println("}");
}

void loop() {
  // If frames arrive (continuous mode), parse and emit JSON
  if (Serial1.available()) {
    uint8_t frame[96];
    size_t n = 0;
    if (readFrame(frame, sizeof(frame), n, 250)) {
      handleFrameAsJson(frame, n);
    } else {
      // resync
      (void)Serial1.read();
    }
  }

  // Process USB commands
  String line;
  if (readUsbLine(line)) {
    line.trim();
    line.toLowerCase();

    if (line == "m") {
      sendCmd(CMD_SINGLE, sizeof(CMD_SINGLE));
      uint8_t frame[96];
      size_t n = 0;
      if (!readFrame(frame, sizeof(frame), n, 900)) {
        Serial.println("{\"type\":\"meas\",\"ok\":false,\"reason\":\"timeout\"}");
      } else {
        handleFrameAsJson(frame, n);
      }
      return;
    }

    if (line == "c on") {
      sendCmd(CMD_CONT_START, sizeof(CMD_CONT_START));
      ack_simple("cont","on");
      return;
    }

    if (line == "c off") {
      sendCmd(CMD_CONT_STOP, sizeof(CMD_CONT_STOP));
      ack_simple("cont","off");
      return;
    }

    if (line.startsWith("baud ")) {
      String arg = line.substring(5);
      arg.trim();
      long b = arg.toInt();

      if (b == 9600) {
        setSensorUartBaud(9600);
        ack_baud(9600);
        return;
      }

      if (b == 115200) {
        // Tell module to switch first, then switch ESP UART
        sendCmd(CMD_SET_115200, sizeof(CMD_SET_115200));
        delay(60);
        setSensorUartBaud(115200);
        ack_baud(115200);
        return;
      }

      err_reason("bad_baud");
      return;
    }

    err_reason("unknown_cmd");
  }

  delay(1);
}
