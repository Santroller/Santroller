#pragma once
#include <stdint.h>

// What a console did while authenticating, kept in the aux block so it can be read in the config tool
// after the device moves from the console (which has no log) to a PC. Counts since boot.
struct AuthTrace
{
    enum Source : uint8_t
    {
        SourceNone = 0,
        SourceUsb = 1,       // on this pico's USB host
        SourceSecondary = 2, // on a secondary pico
    };

    uint8_t mode = 0;      // ConsoleMode when auth started
    uint32_t start_ms = 0; // uptime at the first auth packet
    // The PS4 source signing when the last challenge started
    uint8_t source = SourceNone;
    uint16_t source_vid = 0;
    uint16_t source_pid = 0;
    uint16_t source_changes = 0;
    // PS4: challenges started (page 0) and pages sent, and auth reports with nothing to sign them
    uint16_t challenges = 0;
    uint16_t challenge_pages = 0;
    uint16_t no_source = 0;
    // The source's status replies
    uint16_t status_signing = 0;
    uint16_t status_ready = 0;
    uint16_t status_other = 0;
    // Response pages read, the last one's number, and responses read to the end
    uint16_t response_pages = 0;
    uint8_t last_response_page = 0;
    uint16_t signed_count = 0;
    uint32_t sign_ms = 0; // from the last signed challenge's page 0 to its last response page
    uint32_t ready_ms = 0; // from the last challenge's page 0 to the first ready status the console saw
    uint8_t last_other_status = 0; // the last status byte that was neither signing nor ready
    // Requests the source failed, and the first: its report id (0x100 set for a set report) and when
    uint16_t failures = 0;
    uint16_t first_fail_report = 0;
    uint32_t first_fail_ms = 0; // since its challenge started
    // Made up statuses for a device waiting its turn
    uint16_t waiting_statuses = 0;
    // Xbox One: console packets passed to the signer or with no signer, the signer's replies
    uint16_t xbox_to_signer = 0;
    uint16_t xbox_no_signer = 0;
    uint16_t xbox_responses = 0;
    uint16_t xbox_signer_changes = 0;
    bool console_authenticated = false;

    // Not saved
    bool active = false;
    uint32_t last_ms = 0;
    uint32_t challenge_ms = 0;
    bool ready_seen = false; // for this challenge

    void touch(uint32_t now)
    {
        if (!active)
        {
            active = true;
            start_ms = now;
        }
        last_ms = now;
    }
};

// Stores trace as the aux block's latest and saves it (src/config/config.cpp)
void update_aux_auth_trace(const AuthTrace &trace);
