// ELLIC: ЗАМЕР. Временно заменяет src/main.cpp (старый переименовать в main.cpp.bak).
// Моторы постоянно переводятся в IDLE (свободны). Set_Input_Pos не отправляется.
// Serial: K,ms,raw,cont,posL,posR,stateL,stateR  (pos - обороты мотора)
#include <Arduino.h>
#include <Wire.h>
#include <string.h>
#include "driver/twai.h"
#include "Config.h"
#include "Encoder.h"
#include "BleTelemetry.h"

Encoder encoder;
BleTelemetry bleTelemetry;
char pkt[800]; size_t plen = 0; uint32_t flushMs = 0;   // пакет для BLE

struct Wheel { uint8_t node; float pos; uint8_t state; bool fresh; uint32_t lastMs;
               uint8_t b09[8]; uint8_t b0A[8]; bool h09; bool h0A; };
Wheel L = {LEFT_ODRIVE_NODE_ID, 0, 0, false, 0, {0}, {0}, false, false};
Wheel R = {RIGHT_ODRIVE_NODE_ID, 0, 0, false, 0, {0}, {0}, false, false};

void hex8(const uint8_t* b, bool have, char* o) {
    if (!have) { strcpy(o, "-"); return; }
    for (int i = 0; i < 8; i++) sprintf(o + i * 2, "%02X", b[i]);
}

void sendIdle(uint8_t node) {
    twai_message_t m = {};
    m.identifier = ((uint32_t)node << 5) | 0x07;   // Set Axis State
    m.data_length_code = 4;
    uint32_t idle = 1;
    memcpy(m.data, &idle, 4);
    twai_transmit(&m, 0);
}

void setup() {
    Serial.begin(SERIAL_BAUD);
    Serial.println("# ELLIC MEASURE: motors IDLE");
    Wire.begin(AS5600_SDA_PIN, AS5600_SCL_PIN);
    Wire.setClock(AS5600_I2C_CLOCK_HZ);
    encoder.begin(nullptr);
    bleTelemetry.begin("ELLIC Telemetry");

    twai_general_config_t g = TWAI_GENERAL_CONFIG_DEFAULT(
        (gpio_num_t)CAN_TX_PIN, (gpio_num_t)CAN_RX_PIN, TWAI_MODE_NORMAL);
    g.rx_queue_len = TWAI_RX_QUEUE_LEN;
    twai_timing_config_t t = TWAI_TIMING_CONFIG_250KBITS();
    twai_filter_config_t f = TWAI_FILTER_CONFIG_ACCEPT_ALL();
    if (twai_driver_install(&g, &t, &f) != ESP_OK || twai_start() != ESP_OK) {
        Serial.println("# CAN не запустился");
    }
}

void loop() {
    twai_message_t m;
    while (twai_receive(&m, 0) == ESP_OK) {
        if (m.rtr || m.data_length_code < 8) continue;
        uint8_t node = (m.identifier >> 5) & 0x3F, cmd = m.identifier & 0x1F;
        Wheel* w = node == L.node ? &L : node == R.node ? &R : nullptr;
        if (!w) continue;
        if (cmd == 0x01) w->state = m.data[4];
        if (cmd == 0x09) { memcpy(w->b09, m.data, 8); w->h09 = true; }
        if (cmd == 0x0A) {
            memcpy(w->b0A, m.data, 8); w->h0A = true;   // Get Encoder Count: int32 shadow_count (накопительный счёт Hall)
            int32_t cnt; memcpy(&cnt, m.data, 4);
            w->pos = cnt / 42.0f;            // обороты мотора (cpr = 42)
            w->fresh = true; w->lastMs = millis();
        }
    }

    static uint32_t idleMs = 0, warnMs = 0;
    uint32_t now = millis();
    if (now - idleMs >= 200) { idleMs = now; sendIdle(L.node); sendIdle(R.node); }

    if (L.fresh && R.fresh) {          // строка на каждую новую пару позиций
        L.fresh = R.fresh = false;
        EncoderSnapshot e = encoder.getSnapshot();
        char ln[96];
        int n = snprintf(ln, sizeof(ln), "K,%lu,%.2f,%.2f,%.4f,%.4f,%d,%d\n", (unsigned long)now,
                         e.rawAngle, e.continuousAngle, L.pos, R.pos, L.state, R.state);
        Serial.print(ln);
        if (n > 0 && plen + n < sizeof(pkt) - 1) { memcpy(pkt + plen, ln, n); plen += n; pkt[plen] = 0; }
    }
    bleTelemetry.update();
    if (plen && (now - flushMs >= 200 || plen > 650)) { bleTelemetry.send(pkt); plen = 0; flushMs = now; }
    if (now - warnMs >= 1000) {
        warnMs = now;
        char a[20], b[20], c[20], d[20];
        hex8(L.b09, L.h09, a); hex8(L.b0A, L.h0A, b); hex8(R.b09, R.h09, c); hex8(R.b0A, R.h0A, d);
        Serial.printf("# L: 09=%s 0A=%s (%lu мс назад) | R: 09=%s 0A=%s (%lu мс назад)\n",
                      a, b, (unsigned long)(now - L.lastMs), c, d, (unsigned long)(now - R.lastMs));
    }
}
