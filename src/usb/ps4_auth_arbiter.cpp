#include "usb/ps4_auth_arbiter.hpp"
#include <string.h>
#include <algorithm>
#include "CRC32.h"

void Ps4AuthArbiter::set_source(std::shared_ptr<AuthSource> source)
{
    if (source == m_source)
    {
        return;
    }
    if (m_source)
    {
        m_source->fail_all();
    }
    if (trace)
    {
        trace->source_changes++;
    }
    m_source = std::move(source);
    m_holder = nullptr;
    m_last_response.reset();
    m_last_status.reset();
    m_status_has_crc = true;
    m_waiting.clear();
}

static uint32_t status_crc(const uint8_t *report)
{
    CRC32 crc;
    crc.update(report, 12);
    return crc.finalize();
}

void Ps4AuthArbiter::fill_signing_status(uint8_t *report, uint8_t seq, bool with_crc)
{
    memset(report, 0, 16);
    report[0] = REPORT_GET_STATUS;
    report[1] = seq;
    report[2] = STATUS_SIGNING;
    if (!with_crc)
    {
        return;
    }
    uint32_t const value = status_crc(report);
    report[12] = value;
    report[13] = value >> 8;
    report[14] = value >> 16;
    report[15] = value >> 24;
}

std::shared_ptr<AuthRequest> Ps4AuthArbiter::forward(AuthRequest::Op op, uint8_t report_id, const uint8_t *data, uint16_t len)
{
    auto request = std::make_shared<AuthRequest>();
    request->op = op;
    request->report_id = report_id;
    request->len = std::min<uint16_t>(len, AuthRequest::MAX_LEN);
    if (data)
    {
        memcpy(request->data, data, request->len);
    }
    m_source->submit(request);
    // Every request finishes, but don't let a source that hangs grow this
    if (trace && m_traced.size() < 32)
    {
        m_traced.push_back(request);
    }
    return request;
}

Ps4AuthArbiter::Waiting *Ps4AuthArbiter::waiting(const void *owner)
{
    for (auto &w : m_waiting)
    {
        if (w.owner == owner)
        {
            return &w;
        }
    }
    return nullptr;
}

void Ps4AuthArbiter::set_report(const void *owner, const uint8_t *data, uint16_t len, uint32_t now_ms)
{
    if (!len)
    {
        return;
    }
    if (trace)
    {
        trace->touch(now_ms);
        if (data[0] == REPORT_SET_CHALLENGE && len >= 3)
        {
            trace->challenge_pages++;
            if (data[2] == 0)
            {
                trace->challenges++;
                trace->challenge_ms = now_ms;
                trace->ready_seen = false;
                trace->source = m_source ? m_source->trace_kind : 0;
                trace->source_vid = m_source ? m_source->vid : 0;
                trace->source_pid = m_source ? m_source->pid : 0;
            }
        }
        if (!m_source)
        {
            trace->no_source++;
        }
    }
    if (!m_source)
    {
        return;
    }
    if (data[0] != REPORT_SET_CHALLENGE || len < 3)
    {
        forward(AuthRequest::Op::Set, data[0], data, len);
        return;
    }
    uint8_t const page = data[2];
    if (m_holder == owner || (!m_holder && page == 0))
    {
        m_holder = owner;
        m_last_activity = now_ms;
        forward(AuthRequest::Op::Set, data[0], data, len);
        return;
    }
    // Someone else is being signed for. Kept for when it's this one's turn
    Waiting *w = waiting(owner);
    if (!w)
    {
        if (page != 0)
        {
            // The start of this challenge never arrived, the console will start over
            return;
        }
        m_waiting.push_back({owner, {}});
        w = &m_waiting.back();
    }
    if (page == 0)
    {
        w->pages.clear();
    }
    if (w->pages.size() < MAX_KEPT_PAGES)
    {
        w->pages.emplace_back(data, data + std::min<uint16_t>(len, AuthRequest::MAX_LEN));
    }
}

std::shared_ptr<AuthRequest> Ps4AuthArbiter::get_report(const void *owner, uint8_t report_id, uint16_t len, uint32_t now_ms)
{
    if (trace)
    {
        trace->touch(now_ms);
        if (!m_source)
        {
            trace->no_source++;
        }
    }
    if (!m_source)
    {
        return nullptr;
    }
    if (report_id == REPORT_GET_STATUS && m_holder && m_holder != owner)
    {
        // Still waiting its turn, as far as its console is concerned it's still signing
        auto request = std::make_shared<AuthRequest>();
        request->op = AuthRequest::Op::Get;
        request->report_id = report_id;
        Waiting *w = waiting(owner);
        uint8_t const seq = w && !w->pages.empty() && w->pages[0].size() > 1 ? w->pages[0][1] : 0;
        fill_signing_status(request->data, seq, m_status_has_crc);
        if (trace)
        {
            trace->waiting_statuses++;
        }
        request->len = std::min<uint16_t>(len, 16);
        request->state = AuthRequest::State::Done;
        return request;
    }
    if (report_id == REPORT_GET_RESPONSE && m_holder && m_holder != owner)
    {
        // Its signature isn't there to read
        auto request = std::make_shared<AuthRequest>();
        request->op = AuthRequest::Op::Get;
        request->report_id = report_id;
        request->state = AuthRequest::State::Failed;
        return request;
    }
    if (m_holder == owner)
    {
        m_last_activity = now_ms;
    }
    auto request = forward(AuthRequest::Op::Get, report_id, nullptr, len);
    if (report_id == REPORT_GET_RESPONSE && m_holder == owner)
    {
        m_last_response = request;
    }
    if (report_id == REPORT_GET_STATUS)
    {
        m_last_status = request;
    }
    return request;
}

void Ps4AuthArbiter::release(uint32_t now_ms)
{
    m_holder = nullptr;
    m_last_response.reset();
    while (!m_waiting.empty())
    {
        Waiting next = std::move(m_waiting.front());
        m_waiting.pop_front();
        if (next.pages.empty())
        {
            continue;
        }
        // Its turn: what it already sent goes to the source now, the rest as it arrives
        m_holder = next.owner;
        m_last_activity = now_ms;
        for (const auto &page : next.pages)
        {
            forward(AuthRequest::Op::Set, page[0], page.data(), static_cast<uint16_t>(page.size()));
        }
        return;
    }
}

void Ps4AuthArbiter::trace_finished(uint32_t now_ms)
{
    for (size_t i = 0; i < m_traced.size();)
    {
        AuthRequest const &request = *m_traced[i];
        if (!request.finished())
        {
            i++;
            continue;
        }
        if (trace && request.state == AuthRequest::State::Failed)
        {
            if (!trace->failures++)
            {
                trace->first_fail_report = request.report_id | (request.op == AuthRequest::Op::Set ? 0x100 : 0);
                trace->first_fail_ms = now_ms - trace->challenge_ms;
            }
        }
        else if (trace && request.op == AuthRequest::Op::Get && request.len >= 3)
        {
            if (request.report_id == REPORT_GET_STATUS)
            {
                uint8_t const status = request.data[2];
                if (status == STATUS_SIGNING)
                {
                    trace->status_signing++;
                }
                else if (status == 0)
                {
                    trace->status_ready++;
                    if (!trace->ready_seen)
                    {
                        trace->ready_seen = true;
                        trace->ready_ms = now_ms - trace->challenge_ms;
                    }
                }
                else
                {
                    trace->status_other++;
                    trace->last_other_status = status;
                }
            }
            else if (request.report_id == REPORT_GET_RESPONSE)
            {
                trace->response_pages++;
                trace->last_response_page = request.data[2];
                if (request.data[2] >= LAST_RESPONSE_PAGE)
                {
                    trace->signed_count++;
                    trace->sign_ms = now_ms - trace->challenge_ms;
                }
            }
        }
        m_traced.erase(m_traced.begin() + i);
    }
}

void Ps4AuthArbiter::task(uint32_t now_ms)
{
    trace_finished(now_ms);
    if (!m_source)
    {
        return;
    }
    m_source->task();
    if (m_last_status && m_last_status->finished())
    {
        if (m_last_status->state == AuthRequest::State::Done && m_last_status->len >= 16)
        {
            uint32_t const crc = m_last_status->data[12] | m_last_status->data[13] << 8 |
                                 m_last_status->data[14] << 16 | (uint32_t)m_last_status->data[15] << 24;
            m_status_has_crc = crc == status_crc(m_last_status->data);
        }
        m_last_status.reset();
    }
    if (m_last_response && m_last_response->finished())
    {
        bool const last_page = m_last_response->state == AuthRequest::State::Done && m_last_response->len >= 3 &&
                               m_last_response->data[2] >= LAST_RESPONSE_PAGE;
        m_last_response.reset();
        if (last_page)
        {
            release(now_ms);
            return;
        }
    }
    if (m_holder && now_ms - m_last_activity > IDLE_RELEASE_MS)
    {
        release(now_ms);
    }
}

void Ps4AuthArbiter::forget(const void *owner)
{
    m_waiting.erase(std::remove_if(m_waiting.begin(), m_waiting.end(),
                                   [owner](const Waiting &w) { return w.owner == owner; }),
                    m_waiting.end());
    if (m_holder == owner)
    {
        release(m_last_activity);
    }
}
