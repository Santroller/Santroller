#include <gtest/gtest.h>
#include <string.h>
#include <vector>
#include "usb/ps4_auth_arbiter.hpp"

namespace
{
uint32_t crc32(const uint8_t *data, size_t len)
{
    uint32_t crc = 0xFFFFFFFF;
    for (size_t i = 0; i < len; i++)
    {
        crc ^= data[i];
        for (int bit = 0; bit < 8; bit++)
        {
            crc = (crc >> 1) ^ (0xEDB88320 & -(crc & 1));
        }
    }
    return crc ^ 0xFFFFFFFF;
}

// Stands in for a DualShock 4: remembers the challenge it was last given, and answers response reads
// with pages counting up from 0 again after each new challenge. Requests finish when the test says so,
// unless it's set to finish them straight away.
class FakeSigner : public AuthSource
{
public:
    bool immediate = true;
    // Whether status replies end with a CRC32, as a DualShock 4's do
    bool status_crc = false;
    std::vector<AuthRequest> started;
    // The sequence byte of the challenge the last response pages are for
    uint8_t challenge_seq = 0;
    uint8_t next_response_page = 0;
    AuthRequest *pending = nullptr;

    void finish()
    {
        ASSERT_NE(pending, nullptr);
        answer(*pending);
        pending = nullptr;
    }

protected:
    void start(AuthRequest &request) override
    {
        started.push_back(request);
        if (immediate)
        {
            answer(request);
        }
        else
        {
            pending = &request;
        }
    }
    void abort(AuthRequest &request) override
    {
        if (pending == &request)
        {
            pending = nullptr;
        }
    }

private:
    void answer(AuthRequest &request)
    {
        if (request.op == AuthRequest::Op::Set && request.data[0] == 0xF0)
        {
            if (request.data[2] == 0)
            {
                challenge_seq = request.data[1];
                next_response_page = 0;
            }
        }
        else if (request.op == AuthRequest::Op::Get && request.report_id == 0xF1)
        {
            memset(request.data, 0, sizeof(request.data));
            request.data[0] = 0xF1;
            request.data[1] = challenge_seq;
            request.data[2] = next_response_page++;
            request.len = 64;
        }
        else if (request.op == AuthRequest::Op::Get && request.report_id == 0xF2)
        {
            memset(request.data, 0, 16);
            request.data[0] = 0xF2;
            request.data[1] = challenge_seq;
            request.data[2] = 0x00; // ready
            if (status_crc)
            {
                uint32_t const crc = crc32(request.data, 12);
                memcpy(request.data + 12, &crc, 4);
            }
            request.len = 16;
        }
        request.state = AuthRequest::State::Done;
    }
};

std::vector<uint8_t> challenge_page(uint8_t seq, uint8_t page)
{
    std::vector<uint8_t> data(64, 0);
    data[0] = 0xF0;
    data[1] = seq;
    data[2] = page;
    data[4] = 0xA0 + page;
    return data;
}

void send_challenge(Ps4AuthArbiter &arbiter, const void *owner, uint8_t seq, uint32_t now)
{
    for (uint8_t page = 0; page < 5; page++)
    {
        auto data = challenge_page(seq, page);
        arbiter.set_report(owner, data.data(), data.size(), now);
    }
}

// Reads every response page, returning the sequence byte each came with
std::vector<uint8_t> read_response(Ps4AuthArbiter &arbiter, const void *owner, uint32_t now)
{
    std::vector<uint8_t> seqs;
    for (uint8_t page = 0; page <= Ps4AuthArbiter::LAST_RESPONSE_PAGE; page++)
    {
        auto request = arbiter.get_report(owner, 0xF1, 64, now);
        arbiter.task(now);
        EXPECT_EQ(request->state, AuthRequest::State::Done);
        EXPECT_EQ(request->data[2], page);
        seqs.push_back(request->data[1]);
    }
    return seqs;
}

// Two emulated devices, only ever compared by address
char owners[2];
const void *const A = &owners[0];
const void *const B = &owners[1];
} // namespace

TEST(Ps4AuthArbiter, NoSourceMeansNothingToAsk)
{
    Ps4AuthArbiter arbiter;
    EXPECT_EQ(arbiter.get_report(A, 0xF2, 16, 0), nullptr);
}

TEST(Ps4AuthArbiter, OneDevicePassesStraightThrough)
{
    Ps4AuthArbiter arbiter;
    auto signer = std::make_shared<FakeSigner>();
    arbiter.set_source(signer);

    send_challenge(arbiter, A, 7, 0);
    EXPECT_EQ(arbiter.holder(), A);
    ASSERT_EQ(signer->started.size(), 5u);
    auto status = arbiter.get_report(A, 0xF2, 16, 0);
    EXPECT_EQ(status->state, AuthRequest::State::Done);
    EXPECT_EQ(status->data[2], 0x00);
    auto seqs = read_response(arbiter, A, 0);
    EXPECT_EQ(seqs, std::vector<uint8_t>(19, 7));
    // Reading the last page gives the source up
    EXPECT_EQ(arbiter.holder(), nullptr);
}

TEST(Ps4AuthArbiter, SecondDeviceWaitsAndIsToldItsStillSigning)
{
    Ps4AuthArbiter arbiter;
    auto signer = std::make_shared<FakeSigner>();
    arbiter.set_source(signer);

    send_challenge(arbiter, A, 1, 0);
    send_challenge(arbiter, B, 2, 0);
    // Only A's challenge reached the source
    EXPECT_EQ(signer->started.size(), 5u);
    EXPECT_EQ(arbiter.holder(), A);

    auto status = arbiter.get_report(B, 0xF2, 16, 0);
    ASSERT_EQ(status->state, AuthRequest::State::Done);
    EXPECT_EQ(status->len, 16);
    EXPECT_EQ(status->data[0], 0xF2);
    EXPECT_EQ(status->data[1], 2);
    EXPECT_EQ(status->data[2], Ps4AuthArbiter::STATUS_SIGNING);
    // Answered here, not by the source
    EXPECT_EQ(signer->started.size(), 5u);
    // And B can't read a response that isn't there
    EXPECT_EQ(arbiter.get_report(B, 0xF1, 64, 0)->state, AuthRequest::State::Failed);

    EXPECT_EQ(read_response(arbiter, A, 0), std::vector<uint8_t>(19, 1));

    // B's turn: its kept challenge went to the source in order
    EXPECT_EQ(arbiter.holder(), B);
    ASSERT_EQ(signer->started.size(), 5u + 19 + 5);
    for (int page = 0; page < 5; page++)
    {
        const AuthRequest &sent = signer->started[24 + page];
        EXPECT_EQ(sent.op, AuthRequest::Op::Set);
        EXPECT_EQ(sent.data[1], 2);
        EXPECT_EQ(sent.data[2], page);
        EXPECT_EQ(sent.data[4], 0xA0 + page);
    }
    status = arbiter.get_report(B, 0xF2, 16, 0);
    EXPECT_EQ(status->data[2], 0x00);
    EXPECT_EQ(read_response(arbiter, B, 0), std::vector<uint8_t>(19, 2));
    EXPECT_EQ(arbiter.holder(), nullptr);
}

TEST(Ps4AuthArbiter, PagesThatArriveAfterTheTurnStartsGoStraightThrough)
{
    Ps4AuthArbiter arbiter;
    auto signer = std::make_shared<FakeSigner>();
    arbiter.set_source(signer);

    send_challenge(arbiter, A, 1, 0);
    auto first = challenge_page(2, 0);
    arbiter.set_report(B, first.data(), first.size(), 0);
    read_response(arbiter, A, 0);
    EXPECT_EQ(arbiter.holder(), B);
    for (uint8_t page = 1; page < 5; page++)
    {
        auto data = challenge_page(2, page);
        arbiter.set_report(B, data.data(), data.size(), 0);
    }
    EXPECT_EQ(read_response(arbiter, B, 0), std::vector<uint8_t>(19, 2));
}

TEST(Ps4AuthArbiter, ADeviceThatStopsGivesTheSourceUpAfterAWhile)
{
    Ps4AuthArbiter arbiter;
    auto signer = std::make_shared<FakeSigner>();
    arbiter.set_source(signer);

    send_challenge(arbiter, A, 1, 1000);
    send_challenge(arbiter, B, 2, 1000);
    arbiter.task(1000 + Ps4AuthArbiter::IDLE_RELEASE_MS);
    EXPECT_EQ(arbiter.holder(), A);
    arbiter.task(1000 + Ps4AuthArbiter::IDLE_RELEASE_MS + 1);
    EXPECT_EQ(arbiter.holder(), B);
}

TEST(Ps4AuthArbiter, ForgettingTheHolderPassesItOn)
{
    Ps4AuthArbiter arbiter;
    auto signer = std::make_shared<FakeSigner>();
    arbiter.set_source(signer);

    send_challenge(arbiter, A, 1, 0);
    send_challenge(arbiter, B, 2, 0);
    arbiter.forget(A);
    EXPECT_EQ(arbiter.holder(), B);
    arbiter.forget(B);
    EXPECT_EQ(arbiter.holder(), nullptr);
}

TEST(Ps4AuthArbiter, ResponsesWaitForTheSource)
{
    Ps4AuthArbiter arbiter;
    auto signer = std::make_shared<FakeSigner>();
    signer->immediate = false;
    arbiter.set_source(signer);

    auto page = challenge_page(3, 0);
    arbiter.set_report(A, page.data(), page.size(), 0);
    auto status = arbiter.get_report(A, 0xF2, 16, 0);
    // The status read is queued behind the challenge page
    EXPECT_EQ(status->state, AuthRequest::State::Queued);
    signer->finish();
    arbiter.task(0);
    EXPECT_EQ(status->state, AuthRequest::State::Running);
    signer->finish();
    arbiter.task(0);
    EXPECT_EQ(status->state, AuthRequest::State::Done);
    EXPECT_EQ(status->data[1], 3);
}

TEST(Ps4AuthArbiter, ANewSourceFailsWhatWasWaiting)
{
    Ps4AuthArbiter arbiter;
    auto signer = std::make_shared<FakeSigner>();
    signer->immediate = false;
    arbiter.set_source(signer);

    auto page = challenge_page(3, 0);
    arbiter.set_report(A, page.data(), page.size(), 0);
    auto status = arbiter.get_report(A, 0xF2, 16, 0);
    arbiter.set_source(nullptr);
    EXPECT_EQ(status->state, AuthRequest::State::Failed);
    EXPECT_EQ(signer->pending, nullptr);
    EXPECT_EQ(arbiter.holder(), nullptr);
}

TEST(Ps4AuthArbiter, SigningStatusMatchesADualShock4s)
{
    uint8_t report[16];
    Ps4AuthArbiter::fill_signing_status(report, 0x42);
    EXPECT_EQ(report[0], 0xF2);
    EXPECT_EQ(report[1], 0x42);
    EXPECT_EQ(report[2], 0x10);
    for (int i = 3; i < 12; i++)
    {
        EXPECT_EQ(report[i], 0);
    }
    // Standard CRC32 of the first 12 bytes, little endian
    uint32_t const crc = crc32(report, 12);
    EXPECT_EQ(report[12] | report[13] << 8 | report[14] << 16 | (uint32_t)report[15] << 24, crc);
}

// The made up status matches the source's: CRKD's drum brain leaves the CRC bytes zero, a DS4 fills them
TEST(Ps4AuthArbiter, WaitingStatusFollowsTheSourcesCrc)
{
    for (bool with_crc : {false, true})
    {
        Ps4AuthArbiter arbiter;
        auto signer = std::make_shared<FakeSigner>();
        signer->status_crc = with_crc;
        arbiter.set_source(signer);

        send_challenge(arbiter, A, 1, 0);
        send_challenge(arbiter, B, 2, 0);
        arbiter.get_report(A, 0xF2, 16, 0);
        arbiter.task(0);
        auto status = arbiter.get_report(B, 0xF2, 16, 0);
        ASSERT_EQ(status->state, AuthRequest::State::Done);
        EXPECT_EQ(status->data[2], Ps4AuthArbiter::STATUS_SIGNING);
        uint32_t crc;
        memcpy(&crc, status->data + 12, 4);
        EXPECT_EQ(crc, with_crc ? crc32(status->data, 12) : 0u) << "with_crc " << with_crc;
    }
}

// What the console did is counted in the trace, which is all a console user can send us
TEST(Ps4AuthArbiterTrace, ASignedChallengeIsCounted)
{
    Ps4AuthArbiter arbiter;
    AuthTrace trace;
    arbiter.trace = &trace;
    auto signer = std::make_shared<FakeSigner>();
    signer->trace_kind = AuthTrace::SourceUsb;
    signer->vid = 0x0e6f;
    signer->pid = 0x024a;
    arbiter.set_source(signer);

    send_challenge(arbiter, A, 7, 100);
    arbiter.get_report(A, 0xF2, 16, 150);
    arbiter.task(150);
    read_response(arbiter, A, 400);

    EXPECT_TRUE(trace.active);
    EXPECT_EQ(trace.start_ms, 100u);
    EXPECT_EQ(trace.challenges, 1);
    EXPECT_EQ(trace.challenge_pages, 5);
    EXPECT_EQ(trace.source, AuthTrace::SourceUsb);
    EXPECT_EQ(trace.source_vid, 0x0e6f);
    EXPECT_EQ(trace.source_pid, 0x024a);
    EXPECT_EQ(trace.status_ready, 1);
    EXPECT_EQ(trace.ready_ms, 50u);
    EXPECT_EQ(trace.response_pages, 19);
    EXPECT_EQ(trace.last_response_page, Ps4AuthArbiter::LAST_RESPONSE_PAGE);
    EXPECT_EQ(trace.signed_count, 1);
    EXPECT_EQ(trace.sign_ms, 300u);
    EXPECT_EQ(trace.failures, 0);
    EXPECT_EQ(trace.no_source, 0);
}

TEST(Ps4AuthArbiterTrace, AuthWithNothingToSignIsCounted)
{
    Ps4AuthArbiter arbiter;
    AuthTrace trace;
    arbiter.trace = &trace;
    send_challenge(arbiter, A, 1, 0);
    EXPECT_EQ(arbiter.get_report(A, 0xF2, 16, 0), nullptr);
    EXPECT_EQ(trace.challenges, 1);
    EXPECT_EQ(trace.source, AuthTrace::SourceNone);
    EXPECT_EQ(trace.no_source, 6);
}

namespace
{
// Fails every request, as a source whose control transfers stall
class FailingSigner : public AuthSource
{
protected:
    void start(AuthRequest &request) override { request.state = AuthRequest::State::Failed; }
};
} // namespace

TEST(Ps4AuthArbiterTrace, TheFirstFailureIsKept)
{
    Ps4AuthArbiter arbiter;
    AuthTrace trace;
    arbiter.trace = &trace;
    arbiter.set_source(std::make_shared<FailingSigner>());

    send_challenge(arbiter, A, 1, 1000);
    arbiter.task(1020);
    arbiter.get_report(A, 0xF2, 16, 1050);
    arbiter.task(1050);

    EXPECT_EQ(trace.failures, 6);
    // A set report, page 0 of the challenge
    EXPECT_EQ(trace.first_fail_report, 0x1F0);
    EXPECT_EQ(trace.first_fail_ms, 20u);
    EXPECT_EQ(trace.status_ready + trace.status_signing + trace.status_other, 0);
}

TEST(Ps4AuthArbiterTrace, StatusesForAWaitingDeviceAndSourceChangesAreCounted)
{
    Ps4AuthArbiter arbiter;
    AuthTrace trace;
    arbiter.trace = &trace;
    arbiter.set_source(std::make_shared<FakeSigner>());
    send_challenge(arbiter, A, 1, 0);
    send_challenge(arbiter, B, 2, 0);
    arbiter.get_report(B, 0xF2, 16, 0);
    EXPECT_EQ(trace.waiting_statuses, 1);
    EXPECT_EQ(trace.challenges, 2);
    arbiter.set_source(nullptr);
    EXPECT_EQ(trace.source_changes, 2);
}

namespace
{
// Answers status reads with a status byte the arbiter doesn't know
class OddStatusSigner : public AuthSource
{
protected:
    void start(AuthRequest &request) override
    {
        if (request.op == AuthRequest::Op::Get)
        {
            memset(request.data, 0, 16);
            request.data[0] = request.report_id;
            request.data[2] = 0x03;
            request.len = 16;
        }
        request.state = AuthRequest::State::Done;
    }
};
} // namespace

TEST(Ps4AuthArbiterTrace, AnUnknownStatusIsKept)
{
    Ps4AuthArbiter arbiter;
    AuthTrace trace;
    arbiter.trace = &trace;
    arbiter.set_source(std::make_shared<OddStatusSigner>());
    send_challenge(arbiter, A, 1, 0);
    arbiter.get_report(A, 0xF2, 16, 10);
    arbiter.task(10);
    EXPECT_EQ(trace.status_other, 1);
    EXPECT_EQ(trace.last_other_status, 0x03);
    EXPECT_EQ(trace.status_ready, 0);
    EXPECT_EQ(trace.ready_ms, 0u);
}
