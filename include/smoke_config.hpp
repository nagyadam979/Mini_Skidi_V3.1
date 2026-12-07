#pragma once

#include <Arduino.h>

#if __has_include("secrets.hpp")
#include "secrets.hpp"
#endif
#ifndef MINI_SKIDI_WIFI_SSID
#define MINI_SKIDI_WIFI_SSID "your-wifi-ssid"
#endif
#ifndef MINI_SKIDI_WIFI_PASSWORD
#define MINI_SKIDI_WIFI_PASSWORD "your-wifi-password"
#endif
#ifndef MINI_SKIDI_OTA_PASSWORD
#define MINI_SKIDI_OTA_PASSWORD "change-me-ota"
#endif

namespace smoke {

// GPIO2 and GPIO9 are intentionally unused ESP32-C3 strapping pins.
constexpr uint8_t PIN_ARM_FAULT = 20;  // Moved from GPIO1 on 2026-12-07 (GPIO1 now drives the bucket servo).
constexpr uint8_t PIN_ARM_IN1 = 4;
constexpr uint8_t PIN_ARM_IN2 = 3;
constexpr uint8_t PIN_LEFT_IN1 = 5;
constexpr uint8_t PIN_LEFT_IN2 = 6;
constexpr uint8_t PIN_RIGHT_IN1 = 7;
constexpr uint8_t PIN_RIGHT_IN2 = 10;

constexpr uint8_t PIN_STATUS_LED = 8;
constexpr uint8_t PIN_BUCKET_SERVO = 1;  // Off the UART0 pins: GPIO20/21 glitched the servos at boot.
constexpr uint8_t PIN_FORK_SERVO = 0;

constexpr bool LEFT_DIRECTION_INVERTED = false;
constexpr bool RIGHT_DIRECTION_INVERTED = false;
constexpr bool ARM_DIRECTION_INVERTED = false;

constexpr uint32_t SERIAL_BAUD = 115200;
// Wi-Fi and OTA credentials live in the git-ignored include/secrets.hpp
// (copy include/secrets.example.hpp). Without it, placeholders keep the host
// tests and a clean build working, but the robot will not join any network.
constexpr char WIFI_STA_SSID[] = MINI_SKIDI_WIFI_SSID;
constexpr char WIFI_STA_PASSWORD[] = MINI_SKIDI_WIFI_PASSWORD;
constexpr char OTA_HOSTNAME[] = "mini-skidi-v31";
constexpr char OTA_PASSWORD[] = MINI_SKIDI_OTA_PASSWORD;
constexpr uint16_t TELNET_PORT = 23;
constexpr uint16_t DIAGNOSTIC_PORT = 3233;
constexpr uint32_t DIAGNOSTIC_LEASE_MS = 30000;
constexpr uint32_t WIFI_RETRY_INTERVAL_MS = 30000;
// RF calibration: 34 quarter-dBm = 8.5 dBm, connection validated on this board.
// Retune only when measured disconnects or range requirements justify it.
constexpr int8_t WIFI_TX_POWER_QUARTER_DBM = 34;
constexpr uint32_t PWM_FREQUENCY_HZ = 20000;
constexpr uint8_t PWM_RESOLUTION_BITS = 8;
constexpr uint8_t PWM_MAX_DUTY = 255;

// All installed DC motors are 6 V (user confirmed), powered by the existing 5 V rail.
constexpr uint8_t DRIVE_DEFAULT_DUTY_PERCENT = 100;
constexpr uint8_t DRIVE_MAX_DUTY_PERCENT = 100;
constexpr uint16_t DRIVE_DEFAULT_DURATION_MS = 500;
constexpr uint16_t DRIVE_MAX_DURATION_MS = 1000;

constexpr uint8_t ARM_DEFAULT_DUTY_PERCENT = 100;
constexpr uint8_t ARM_MAX_DUTY_PERCENT = 100;
// The N20-06-30 arm motor turns ~25 rpm on the 5 V rail: a 200 ms pulse moved the
// output shaft under 0.1 revolution, which is not visible motion on the arm rack.
// The documented design limit is 3-4 s of continuous lift; 3 s is the cap here.
constexpr uint16_t ARM_DEFAULT_DURATION_MS = 1000;
constexpr uint16_t ARM_MAX_DURATION_MS = 3000;

// Static-level hardware probe: plain digitalWrite on the active input, long
// enough for a hand multimeter to settle on the driver input and output.
constexpr uint16_t LEVEL_DEFAULT_DURATION_MS = 3000;
constexpr uint16_t LEVEL_MAX_DURATION_MS = 5000;

constexpr uint16_t DIRECTION_DEADTIME_US = 250;
// Calibrate each motor separately; these reach the requested duty in 50 ms.
constexpr uint16_t LEFT_RAMP_MS = 50;
constexpr uint16_t RIGHT_RAMP_MS = 50;
constexpr uint16_t ARM_RAMP_MS = 50;
constexpr uint16_t MOTOR_REST_MS = 1000;

constexpr uint32_t SERVO_FREQUENCY_HZ = 50;
constexpr uint8_t SERVO_RESOLUTION_BITS = 14;
constexpr uint16_t SERVO_SIGNAL_DURATION_MS = 1000;
constexpr uint16_t SERVO_REST_MS = 1000;
constexpr uint16_t SERVO_RAMP_MS = 500;
// Per-servo calibration: software 0..180 degrees maps to the existing pulse endpoints.
// The *_MIN_ANGLE/*_MAX_ANGLE pairs are the absolute ceilings and also the defaults;
// `servocal <bucket|fork> min|max` narrows them at run time (stored in flash) and
// `servocal <bucket|fork> reset` restores these defaults.
constexpr uint8_t BUCKET_MIN_ANGLE = 0;
constexpr uint8_t BUCKET_MAX_ANGLE = 180;
constexpr uint16_t BUCKET_MIN_PULSE_US = 1000;
constexpr uint16_t BUCKET_MAX_PULSE_US = 2000;
// The fork mechanism is calibrated for 0..90 degrees only; this also limits `servo fork <angle>`.
// The pulse mapping stays 1000..2000 us over 0..180 degrees for both servos.
constexpr uint8_t FORK_MIN_ANGLE = 0;
constexpr uint8_t FORK_MAX_ANGLE = 90;
constexpr uint16_t FORK_MIN_PULSE_US = 1000;
constexpr uint16_t FORK_MAX_PULSE_US = 2000;

// Joystick-like `servojog <bucket> <fork>` (percent -100..100 of the maximum rate).
// SERVO_JOG_MAX_DPS is the hard cap at 100%. There is no position feedback: the
// firmware integrates an estimated angle.
// * The real rate follows the commanded rate with SERVO_JOG_ACCEL_DPS2 (speeding up,
//   slowing down and reversing); 0..60 deg/s takes 60/240 = 0.25 s.
// * If no servojog refreshes a servo for SERVO_JOG_HOLD_MS, its target rate becomes 0
//   (eased stop); this never keeps a stale rate running.
// * The pulse then keeps holding the position until SERVO_JOG_IDLE_RELEASE_MS after the
//   last accepted servojog (0% counts), and only then the signal is released (duty 0,
//   detach). stop all, servo off, BLE link loss, monitor transitions, faults and OTA
//   release at once.
// * While moving, the duty is rewritten only after it moved SERVO_JOG_MIN_STEP_COUNTS LEDC
//   counts (servo deadband); at rate 0 or an end stop the exact value is written.
// Start estimates are used only while the physical position is unknown (first jog
// after power-up); that first jog may swing the real servo once, at its own speed.
constexpr uint16_t SERVO_JOG_MAX_DPS = 60;
constexpr uint16_t SERVO_JOG_HOLD_MS = 500;
constexpr uint16_t SERVO_JOG_ACCEL_DPS2 = 240;
constexpr uint8_t SERVO_JOG_MIN_STEP_COUNTS = 2;  // ~0.4 deg: 16 (3.5 deg) made slow motion jump and pause.
// 550 ms = up to 250 ms eased stop after the app's `servojog 0 0` + 300 ms holding the position
// (a held servo hums). If the link stalls mid-move, the release comes before the deadman stop;
// with no pulse the servo simply stops where it is.
constexpr uint16_t SERVO_JOG_IDLE_RELEASE_MS = 550;
constexpr uint8_t BUCKET_JOG_START_ANGLE = 90;
constexpr uint8_t FORK_JOG_START_ANGLE = 45;

// `servocal <servo> min|max` stores the current estimated angle pulled inward by this margin
// (the mechanism stops before the estimate can show it), and refuses a calibrated range
// narrower than the minimum span.
constexpr uint8_t SERVO_CAL_MARGIN_DEG = 2;
constexpr uint8_t SERVO_CAL_MIN_SPAN_DEG = 10;

// Event log (see SMOKE_TEST.md, `log`): a RAM ring of 10-byte records, readable with `log` over USB.
// The newest SERVO_LOG_PERSIST_EVENTS are copied to flash (NVS namespace "skidilog") only while every
// output is released and no event was logged for SERVO_LOG_SAVE_QUIET_MS; never while a servo/motor
// is active. Loop gaps are logged only while an output is engaged.
constexpr uint16_t SERVO_LOG_RING_EVENTS = 256;
constexpr uint8_t SERVO_LOG_PERSIST_EVENTS = 192;  // Old + new blob (about 1.9 KB each) fit one 4 KB NVS page; 256 would need a free page per save.
constexpr uint16_t SERVO_LOG_SAVE_QUIET_MS = 2000;
constexpr uint16_t SERVO_LOG_SAVE_MIN_INTERVAL_MS = 10000;
constexpr uint16_t SERVO_LOG_LOOP_GAP_MS = 25;
constexpr uint16_t SERVO_LOG_LINE_INTERVAL_MS = 3;      // `log` output pacing: one line, USB/TCP
constexpr uint16_t SERVO_LOG_BLE_LINE_INTERVAL_MS = 8;  // ... and when requested over BLE (slow TX drain)

static_assert(SERVO_LOG_RING_EVENTS >= 200 && SERVO_LOG_RING_EVENTS <= 1024);
static_assert(SERVO_LOG_PERSIST_EVENTS >= 16 && SERVO_LOG_PERSIST_EVENTS <= SERVO_LOG_RING_EVENTS);

static_assert(BUCKET_MIN_ANGLE < BUCKET_MAX_ANGLE && BUCKET_MAX_ANGLE <= 180);
static_assert(FORK_MIN_ANGLE < FORK_MAX_ANGLE && FORK_MAX_ANGLE <= 180);
static_assert(BUCKET_MIN_PULSE_US > 0 && BUCKET_MIN_PULSE_US < BUCKET_MAX_PULSE_US && BUCKET_MAX_PULSE_US < 1000000U / SERVO_FREQUENCY_HZ);
static_assert(FORK_MIN_PULSE_US > 0 && FORK_MIN_PULSE_US < FORK_MAX_PULSE_US && FORK_MAX_PULSE_US < 1000000U / SERVO_FREQUENCY_HZ);
static_assert(SERVO_JOG_MAX_DPS > 0 && SERVO_JOG_MAX_DPS <= 1000, "jog rate cap; also keeps rate*dt within int32");
static_assert(SERVO_JOG_HOLD_MS > 100 && SERVO_JOG_HOLD_MS <= 500, "must not exceed ble_console::MotionLimitMs");
static_assert(SERVO_JOG_ACCEL_DPS2 > 0 && SERVO_JOG_ACCEL_DPS2 <= 10000, "jog acceleration, mdeg/s per ms");
static_assert(SERVO_JOG_MIN_STEP_COUNTS >= 1 && SERVO_JOG_MIN_STEP_COUNTS <= 20, "jog duty step, LEDC counts");
static_assert(SERVO_JOG_IDLE_RELEASE_MS >= 1000U * SERVO_JOG_MAX_DPS / SERVO_JOG_ACCEL_DPS2 + 300U &&
              SERVO_JOG_IDLE_RELEASE_MS <= 60000U,
              "after a 0% command the eased stop must finish and hold 300 ms before the release");
static_assert(BUCKET_JOG_START_ANGLE >= BUCKET_MIN_ANGLE && BUCKET_JOG_START_ANGLE <= BUCKET_MAX_ANGLE);
static_assert(FORK_JOG_START_ANGLE >= FORK_MIN_ANGLE && FORK_JOG_START_ANGLE <= FORK_MAX_ANGLE);
static_assert(SERVO_CAL_MARGIN_DEG > 0 && SERVO_CAL_MIN_SPAN_DEG > 2 * SERVO_CAL_MARGIN_DEG);
static_assert(BUCKET_MAX_ANGLE - BUCKET_MIN_ANGLE >= SERVO_CAL_MIN_SPAN_DEG &&
              FORK_MAX_ANGLE - FORK_MIN_ANGLE >= SERVO_CAL_MIN_SPAN_DEG);
static_assert(SERVO_RAMP_MS > 0 && SERVO_RAMP_MS < SERVO_SIGNAL_DURATION_MS && SERVO_SIGNAL_DURATION_MS <= 1000);

static_assert(LEVEL_DEFAULT_DURATION_MS > 0 &&
              LEVEL_DEFAULT_DURATION_MS <= LEVEL_MAX_DURATION_MS &&
              LEVEL_MAX_DURATION_MS <= 5000,
              "The static-level probe is a measurement aid, not a drive mode");
static_assert(LEFT_RAMP_MS > 0 && RIGHT_RAMP_MS > 0 && ARM_RAMP_MS > 0);
static_assert(DRIVE_DEFAULT_DURATION_MS > 0 && DRIVE_MAX_DURATION_MS <= 1000);
static_assert(ARM_DEFAULT_DURATION_MS > 0);
static_assert(DRIVE_DEFAULT_DUTY_PERCENT >= 1 && DRIVE_MAX_DUTY_PERCENT <= 100);
static_assert(DRIVE_DEFAULT_DUTY_PERCENT <= DRIVE_MAX_DUTY_PERCENT);
static_assert(DRIVE_DEFAULT_DURATION_MS <= DRIVE_MAX_DURATION_MS);
static_assert(ARM_DEFAULT_DUTY_PERCENT <= ARM_MAX_DUTY_PERCENT);
static_assert(ARM_DEFAULT_DURATION_MS <= ARM_MAX_DURATION_MS);
static_assert(ARM_DEFAULT_DUTY_PERCENT >= 1 && ARM_MAX_DUTY_PERCENT <= 100);
static_assert(ARM_MAX_DURATION_MS <= 3000,
              "Arm timeout stays within the documented 3-4 s lift limit; "
              "there are no limit switches and stall current is unmeasured");
static_assert(sizeof(WIFI_STA_PASSWORD) - 1 >= 8,
              "WPA2 station password must contain at least 8 characters");

}  // namespace smoke
