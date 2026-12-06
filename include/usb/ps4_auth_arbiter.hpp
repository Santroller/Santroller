#pragma once
#include <deque>
#include <memory>
#include <vector>
#include <stdint.h>
#include "usb/auth_source.hpp"
#include "usb/auth_trace.hpp"

// Shares one PS4 auth source (a DualShock 4 or an auth dongle) between several emulated PS4 devices,
// each of which the console authenticates separately and maybe at the same time.
//
// The console sends a challenge in pages (0xF0), polls the signing status (0xF2) until it's ready,
// then reads the response in pages (0xF1). The source signs one challenge at a time, so one device
// holds it from its first challenge page until it reads its last response page. A device that starts
// while another holds it has its challenge pages kept, and is told it's still signing until its turn
// comes, when its pages are sent on. With one device this just passes everything through.
class Ps4AuthArbiter
{
public:
    static constexpr uint8_t REPORT_SET_CHALLENGE = 0xF0;
    static constexpr uint8_t REPORT_GET_RESPONSE = 0xF1;
    static constexpr uint8_t REPORT_GET_STATUS = 0xF2;
    // 1064 bytes of response in 56 byte pages
    static constexpr uint8_t LAST_RESPONSE_PAGE = 0x12;
    // More than a challenge needs (256 bytes in 56 byte pages), so a console that sends extra can't grow it
    static constexpr uint8_t MAX_KEPT_PAGES = 8;
    // A device that stops partway (unplugged, or its console gave up) gives the source up after this long
    static constexpr uint32_t IDLE_RELEASE_MS = 3000;
    static constexpr uint8_t STATUS_SIGNING = 0x10;

    // null for none. A different source loses every session in progress
    void set_source(std::shared_ptr<AuthSource> source);
    const std::shared_ptr<AuthSource> &source() const { return m_source; }

    // A feature report the console set on owner
    void set_report(const void *owner, const uint8_t *data, uint16_t len, uint32_t now_ms);
    // A feature report the console asked owner for. The reply is the returned request's data once it
    // finishes, which it may have already. null if there's no source to ask
    std::shared_ptr<AuthRequest> get_report(const void *owner, uint8_t report_id, uint16_t len, uint32_t now_ms);
    // From the main loop
    void task(uint32_t now_ms);
    // owner is going away
    void forget(const void *owner);

    const void *holder() const { return m_holder; }

    // Where what the console does is counted, null for nowhere
    AuthTrace *trace = nullptr;

    // The status report a device that's waiting its turn gets. A DualShock 4 ends it with a CRC32 of
    // the rest, some other sources (CRKD's drum brain, for one) leave those bytes zero
    static void fill_signing_status(uint8_t *report, uint8_t seq, bool with_crc = true);

private:
    struct Waiting
    {
        const void *owner;
        std::vector<std::vector<uint8_t>> pages;
    };
    std::shared_ptr<AuthRequest> forward(AuthRequest::Op op, uint8_t report_id, const uint8_t *data, uint16_t len);
    Waiting *waiting(const void *owner);
    void release(uint32_t now_ms);
    void trace_finished(uint32_t now_ms);

    std::shared_ptr<AuthSource> m_source;
    const void *m_holder = nullptr;
    uint32_t m_last_activity = 0;
    // The holder's last response read, which tells when it read the last page
    std::shared_ptr<AuthRequest> m_last_response;
    // The holder's last status read, to make the ones made up for waiting devices look like the source's
    std::shared_ptr<AuthRequest> m_last_status;
    bool m_status_has_crc = true;
    std::deque<Waiting> m_waiting;
    // Requests sent to the source, counted in trace once they finish
    std::vector<std::shared_ptr<AuthRequest>> m_traced;
};
