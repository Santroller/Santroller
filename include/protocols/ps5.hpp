#pragma once
#include "protocols/motion.hpp"
#include "protocols/ps4.hpp"
#include <stddef.h>
#include <stdint.h>

#define PS5_INPUT_REPORT_ID 1
typedef struct
{
    uint8_t counter : 7;
    uint8_t unpressed : 1;

    // 12 bit X, followed by 12 bit Y
    uint8_t data[3];
} __attribute__((packed)) TouchpadXY;

typedef struct
{
    TouchpadXY p1;
    TouchpadXY p2;
} __attribute__((packed)) TouchpadData;

typedef struct
{
    uint8_t report_id; /* 0x2 */
    uint8_t vibration_flag : 1;
    uint8_t : 3;
    uint8_t headphone_flag : 1;
    uint8_t speaker_flag : 1;
    uint8_t microphone_flag : 1;
    uint8_t : 1;
    uint8_t : 2;
    uint8_t light_bar_flag : 1;
    uint8_t : 1;
    uint8_t player_indicator_flag : 1;
    uint8_t : 3;

    uint8_t motor_right;
    uint8_t motor_left;
    uint8_t headphone_volume;
    uint8_t speaker_volume;
    uint8_t microphone_volume;
    // audio flags, mute LED, power save, adaptive triggers, LED flags / setup / brightness
    uint8_t reserved[36];
    uint8_t player_indicator;
    uint8_t lightbar_red;
    uint8_t lightbar_green;
    uint8_t lightbar_blue;
} __attribute__((packed)) ps5_output_report;

typedef struct
{
    uint8_t report_id;
    uint8_t leftStickX;
    uint8_t leftStickY;
    uint8_t rightStickX;
    uint8_t rightStickY;
    uint8_t leftTrigger;
    uint8_t rightTrigger;

    uint8_t reserved;

    uint8_t dpad : 4;
    uint8_t x : 1; // square
    uint8_t a : 1; // cross
    uint8_t b : 1; // circle
    uint8_t y : 1; // triangle

    uint8_t leftShoulder : 1;  // l1
    uint8_t rightShoulder : 1; // r1
    uint8_t l2 : 1;            // l2
    uint8_t r2 : 1;            // r2

    uint8_t back : 1;            // share
    uint8_t start : 1;           // options
    uint8_t leftThumbClick : 1;  // l3
    uint8_t rightThumbClick : 1; // r3

    uint8_t guide : 1;
    uint8_t touchpad : 1;
    uint8_t : 6;

    uint8_t data_11;

    uint32_t auth_seq_number;

    PSImuSample imu;

    // in µs, as third party controllers send it
    uint16_t sensorTimestamp;

    uint16_t data_30_31_0x001a;
    uint8_t data_32;

    TouchpadData touchpad_data;

    uint8_t data_41_55[15];

    uint8_t hash[8];

} __attribute__((packed)) PS5Dpad_Data_t;
#define PS5_TOUCH_POINTS_OFFSET offsetof(PS5Dpad_Data_t, touchpad_data)
typedef struct
{
    uint8_t report_id;
    uint8_t leftStickX;
    uint8_t leftStickY;
    uint8_t rightStickX;
    uint8_t rightStickY;
    uint8_t leftTrigger : 8;
    uint8_t rightTrigger : 8;

    uint8_t reserved;

    uint8_t dpadUp : 1;
    uint8_t dpadDown : 1;
    uint8_t dpadLeft : 1;
    uint8_t dpadRight : 1;
    uint8_t x : 1; // square
    uint8_t a : 1; // cross
    uint8_t b : 1; // circle
    uint8_t y : 1; // triangle

    uint8_t leftShoulder : 1;  // l1
    uint8_t rightShoulder : 1; // r1
    uint8_t l2 : 1;            // l2
    uint8_t r2 : 1;            // r2

    uint8_t back : 1;            // share
    uint8_t start : 1;           // options
    uint8_t leftThumbClick : 1;  // l3
    uint8_t rightThumbClick : 1; // r3

    uint8_t guide : 1;
    uint8_t touchpad : 1;
    uint8_t mic : 1;
    uint8_t dummy : 5; // 7-9

} __attribute__((packed)) PS5Gamepad_Data_t;

typedef struct
{

    uint8_t report_id;
    uint8_t leftStickX;
    uint8_t leftStickY;
    uint8_t rightStickX;
    uint8_t rightStickY;
    uint8_t leftTrigger : 8;
    uint8_t rightTrigger : 8;

    uint8_t reserved;

    //     0
    //   7   1
    // 6   8   2
    //   5   3
    //     4
    uint8_t dpadUp : 1;
    uint8_t dpadDown : 1;
    uint8_t dpadLeft : 1;
    uint8_t dpadRight : 1;
    uint8_t x : 1; // blue
    uint8_t a : 1; // green
    uint8_t b : 1; // red
    uint8_t y : 1; // yellow

    uint8_t leftShoulder : 1; // orange
    uint8_t rightShoulder : 1;
    uint8_t l2 : 1;
    uint8_t r2 : 1;
    uint8_t back : 1;  // share
    uint8_t start : 1; // options
    uint8_t solo : 1;
    uint8_t p1 : 1;

    uint8_t guide : 1;
    uint8_t capture : 1;
    uint8_t : 6;

    uint8_t unused2;

    uint32_t packetCounter;

    uint8_t unused3[24];

    uint8_t pickup;
    uint8_t whammy;
    uint8_t tilt;

    bool green : 1;
    bool red : 1;
    bool yellow : 1;
    bool blue : 1;
    bool orange : 1;
    bool : 1;
    bool : 1;
    bool : 1;

    bool soloGreen : 1;
    bool soloRed : 1;
    bool soloYellow : 1;
    bool soloBlue : 1;
    bool soloOrange : 1;
    bool : 1;
    bool : 1;
    bool : 1;

    uint8_t unused4[11];
    uint64_t checksum;
} __attribute__((__packed__)) PS5RockBandGuitar_Data_t;

// A PS5 wheel, guessed from a PS4 one (a G29): the same wheel data where a PS5 guitar keeps its
// pickup, as a PS4 guitar's and wheel's data both start at byte 43
typedef struct
{
    uint8_t report_id;
    uint8_t leftStickX;
    uint8_t leftStickY;
    uint8_t rightStickX;
    uint8_t rightStickY;
    uint8_t leftTrigger;
    uint8_t rightTrigger;

    uint8_t reserved;

    uint8_t dpadUp : 1;
    uint8_t dpadDown : 1;
    uint8_t dpadLeft : 1;
    uint8_t dpadRight : 1;
    uint8_t x : 1; // square
    uint8_t a : 1; // cross
    uint8_t b : 1; // circle
    uint8_t y : 1; // triangle

    uint8_t leftShoulder : 1;
    uint8_t rightShoulder : 1;
    uint8_t l2 : 1;
    uint8_t r2 : 1;
    uint8_t back : 1;  // share
    uint8_t start : 1; // options
    uint8_t leftThumbClick : 1;
    uint8_t rightThumbClick : 1;

    uint8_t guide : 1;
    uint8_t capture : 1;
    uint8_t : 6;

    uint8_t unused2;

    uint32_t packetCounter;

    uint8_t unused3[24];

    PSWheel_Data_t wheel;

    uint8_t unused4[4];
    uint64_t checksum;
} __attribute__((__packed__)) PS5Wheel_Data_t;
static_assert(offsetof(PS5Wheel_Data_t, wheel) == offsetof(PS5RockBandGuitar_Data_t, pickup), "PS5 wheel data is where a guitar's is");
static_assert(sizeof(PS5Wheel_Data_t) == 64, "PS5 reports are 64 bytes");

typedef struct
{

    uint8_t report_id;
    uint8_t leftStickX;
    uint8_t leftStickY;
    uint8_t rightStickX;
    uint8_t rightStickY;
    uint8_t leftTrigger : 8;
    uint8_t rightTrigger : 8;

    // the vendor byte before the buttons (PS5Dpad_Data_t::reserved)
    uint8_t reserved;

    //     0
    //   7   1
    // 6   8   2
    //   5   3
    //     4
    uint8_t dpadUp : 1;
    uint8_t dpadDown : 1;
    uint8_t dpadLeft : 1;
    uint8_t dpadRight : 1;
    uint8_t x : 1; // blue
    uint8_t a : 1; // green
    uint8_t b : 1; // red
    uint8_t y : 1; // yellow

    uint8_t kick1 : 1; // orange
    uint8_t kick2 : 1; // orange
    uint8_t l2 : 1;
    uint8_t r2 : 1;
    uint8_t back : 1;  // share
    uint8_t start : 1; // options
    uint8_t : 2;

    uint8_t guide : 1;
    uint8_t capture : 1;
    uint8_t : 6;

    uint8_t unused2;

    uint32_t packetCounter;

    uint8_t unused3[24];

    uint8_t redVelocity;
    uint8_t blueVelocity;
    uint8_t yellowVelocity;
    uint8_t greenVelocity;

    uint8_t yellowCymbalVelocity;
    uint8_t blueCymbalVelocity;
    uint8_t greenCymbalVelocity;
    uint8_t unused4[9];
    uint64_t checksum;
} __attribute__((__packed__)) PS5RockBandDrums_Data_t;

typedef struct
{

    uint8_t report_id;

    uint8_t leftStickX;
    uint8_t strumBar;
    uint8_t whammy;
    uint8_t tilt;

    // the triggers and the vendor byte before the buttons (PS5Dpad_Data_t bytes 5 - 7)
    uint8_t unused1[3];

    //     0
    //   7   1
    // 6   8   2
    //   5   3
    //     4
    uint8_t dpadUp : 1;
    uint8_t dpadDown : 1;
    uint8_t dpadLeft : 1;
    uint8_t dpadRight : 1;
    uint8_t x : 1; // blue
    uint8_t a : 1; // green
    uint8_t b : 1; // red
    uint8_t y : 1; // yellow

    uint8_t leftShoulder : 1;  // orange
    uint8_t rightShoulder : 1; // orange
    uint8_t : 2;
    uint8_t back : 1;  // share
    uint8_t start : 1; // options
    uint8_t solo : 1;
    uint8_t p1 : 1;

    uint8_t guide : 1;
    uint8_t : 7;

    uint8_t unused2;

    uint32_t packetCounter;

    uint8_t unused3[40];
    uint64_t checksum;
} __attribute__((__packed__)) PS5GHLGuitar_Data_t;