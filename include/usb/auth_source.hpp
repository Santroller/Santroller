#pragma once
#include <deque>
#include <memory>
#include <stdint.h>

// One feature report exchange with a real controller (or auth dongle) that signs a console's auth
// challenges for us. The data includes the report id, as it goes over USB.
struct AuthRequest
{
    enum class Op : uint8_t
    {
        Get,
        Set,
    };
    enum class State : uint8_t
    {
        Queued,
        Running,
        Done,
        Failed,
    };
    static constexpr uint16_t MAX_LEN = 64;

    Op op = Op::Get;
    uint8_t report_id = 0;
    // Set: the length of data. Get: how much to ask for, then how much came back
    uint16_t len = 0;
    uint8_t data[MAX_LEN] = {};
    State state = State::Queued;

    bool finished() const { return state == State::Done || state == State::Failed; }
};

// Something that runs auth requests against a real controller, one at a time and in the order they
// were submitted, so a challenge page set before a status read reaches the controller first.
// Requests can finish later: the console's request waits (NAKed) until then.
class AuthSource
{
public:
    virtual ~AuthSource() {}
    void submit(std::shared_ptr<AuthRequest> request);
    // From the main loop: starts the next request once the running one finishes
    void task();
    // Fails everything queued, for a source that went away
    void fail_all();

    // What this is, for the auth trace (see AuthTrace::Source)
    uint8_t trace_kind = 0;
    uint16_t vid = 0;
    uint16_t pid = 0;

protected:
    // Starts the request. It finishes when its state is set to Done or Failed, which can happen
    // before this returns
    virtual void start(AuthRequest &request) = 0;
    // The started request is being dropped before it finished (see fail_all), so forget about it
    virtual void abort(AuthRequest &request) {}

private:
    std::deque<std::shared_ptr<AuthRequest>> m_queue;
    std::shared_ptr<AuthRequest> m_running;
};

class HidHost;

// A controller plugged into this pico's USB host. Each request is a blocking control transfer, run
// from the main loop rather than inside the console's control request.
class LocalHidAuthSource : public AuthSource
{
public:
    explicit LocalHidAuthSource(HidHost *host) : m_host(host) {}
    // Runs the request now, for a secondary pico running one for its main pico
    void run_now(AuthRequest &request) { start(request); }

protected:
    void start(AuthRequest &request) override;

private:
    HidHost *m_host;
};
