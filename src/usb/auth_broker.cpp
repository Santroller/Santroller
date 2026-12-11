#include "usb/auth_broker.h"
#include <memory>
#include <stdio.h>
#include <algorithm>
#include "pico/time.h"
#include "managers/config_manager.hpp"

class UsbHostInterface;

// Global instance
AuthBroker auth_broker;

static uint32_t now_ms()
{
    return to_ms_since_boot(get_absolute_time());
}

void AuthBroker::set_handler(ConsoleMode mode, AuthHandler handler)
{
    clear_handler(mode);
    handlers[mode] = std::move(handler);
    handler_generations[mode]++;
    if (mode == ModeXboxOne)
    {
        trace.xbox_signer_changes++;
    }
}

void AuthBroker::clear_handler(ConsoleMode mode)
{
    auto it = handlers.find(mode);
    if (it != handlers.end())
    {
        // Moved out first, the handler may be what's running this
        auto handler = std::move(it->second);
        handlers.erase(it);
        handler_generations[mode]++;
    }
}

void AuthBroker::register_handler(ConsoleMode mode, AuthHandler handler)
{
    set_handler(mode, std::move(handler));
}

void AuthBroker::unregister_handler(ConsoleMode mode)
{
    signers.erase(std::remove_if(signers.begin(), signers.end(), [mode](const Signer &signer) { return signer.mode == mode; }),
                  signers.end());
    active_signers[mode] = nullptr;
    auth_seen[mode] = false;
    clear_handler(mode);
}

bool AuthBroker::forward_auth(ConsoleMode mode, XGIPProtocol *packet)
{
    auto it = handlers.find(mode);
    bool const has = it != handlers.end() && it->second;
    if (mode == ModeXboxOne)
    {
        trace.touch(now_ms());
        (has ? trace.xbox_to_signer : trace.xbox_no_signer)++;
    }
    if (has)
    {
        last_auth_ms[mode] = now_ms();
        auth_seen[mode] = true;
        it->second(packet);
        return true;
    }
    return false;
}

void AuthBroker::add_signer(ConsoleMode mode, const void *owner, AuthHandler handler, SignerPriority priority)
{
    for (auto &signer : signers)
    {
        if (signer.mode == mode && signer.owner == owner)
        {
            signer.handler = std::move(handler);
            signer.priority = priority;
            if (active_signers[mode] == owner)
            {
                // Same signer, so not a new generation: the console's device has nothing to redo
                handlers[mode] = signer.handler;
            }
            return;
        }
    }
    signers.push_back({mode, owner, std::move(handler), priority});
    select_signer(mode, false);
}

void AuthBroker::remove_signer(ConsoleMode mode, const void *owner)
{
    signers.erase(std::remove_if(signers.begin(), signers.end(),
                                 [mode, owner](const Signer &signer) { return signer.mode == mode && signer.owner == owner; }),
                  signers.end());
    if (owner && active_signers[mode] == owner)
    {
        active_signers[mode] = nullptr;
        clear_handler(mode);
        select_signer(mode, false);
    }
}

bool AuthBroker::is_active_signer(ConsoleMode mode, const void *owner) const
{
    return owner && active_signers[mode] == owner;
}

uint32_t AuthBroker::handler_generation(ConsoleMode mode) const
{
    return handler_generations[mode];
}

void AuthBroker::select_signer(ConsoleMode mode, bool allow_replace)
{
    const void *active = active_signers[mode];
    const Signer *best = nullptr;
    uint8_t best_priority = 0;
    uint8_t active_priority = 0;
    for (const auto &signer : signers)
    {
        if (signer.mode != mode)
        {
            continue;
        }
        uint8_t const priority = signer.priority ? signer.priority(signer.owner) : SIGNER_IDLE;
        if (signer.owner == active)
        {
            active_priority = priority;
        }
        // Strictly better, so the earliest of equals wins
        if (!best || priority > best_priority)
        {
            best = &signer;
            best_priority = priority;
        }
    }
    if (!best || best->owner == active || (active && (!allow_replace || best_priority <= active_priority)))
    {
        return;
    }
    if (active)
    {
        printf("auth mode=%d better signer prio %u>%u\r\n", mode, best_priority, active_priority);
    }
    active_signers[mode] = best->owner;
    set_handler(mode, best->handler);
}

bool AuthBroker::has_handler(ConsoleMode mode) const
{
    return handlers.find(mode) != handlers.end();
}

void AuthBroker::register_auth_device(ConsoleMode mode, std::shared_ptr<UsbHostInterface> device)
{
    unregister_auth_device(mode);
    auth_devices[mode] = std::move(device);
}

std::shared_ptr<UsbHostInterface> AuthBroker::get_auth_device(ConsoleMode mode) const
{
    auto it = auth_devices.find(mode);
    return (it != auth_devices.end()) ? it->second : nullptr;
}

void AuthBroker::unregister_auth_device(ConsoleMode mode)
{
    auto it = auth_devices.find(mode);
    if (it != auth_devices.end())
    {
        auto device = std::move(it->second);
        auth_devices.erase(it);
    }
}

void AuthBroker::register_response_handler(ConsoleMode mode, AuthHandler handler, const void *owner)
{
    unregister_response_handler(mode);
    response_handlers[mode] = std::move(handler);
    response_handler_owners[mode] = owner;
}

void AuthBroker::unregister_response_handler(ConsoleMode mode)
{
    response_handler_owners.erase(mode);
    auto it = response_handlers.find(mode);
    if (it != response_handlers.end())
    {
        auto handler = std::move(it->second);
        response_handlers.erase(it);
    }
}

void AuthBroker::unregister_response_handler(ConsoleMode mode, const void *owner)
{
    auto it = response_handler_owners.find(mode);
    if (it != response_handler_owners.end() && it->second == owner)
    {
        unregister_response_handler(mode);
    }
}

bool AuthBroker::forward_auth_response(ConsoleMode mode, XGIPProtocol *packet)
{
    auto it = response_handlers.find(mode);
    if (it != response_handlers.end() && it->second)
    {
        if (mode == ModeXboxOne)
        {
            trace.xbox_responses++;
        }
        it->second(packet);
        return true;
    }
    return false;
}

void AuthBroker::set_auth_completed(ConsoleMode mode, bool completed)
{
    auth_completed[mode] = completed;
}

bool AuthBroker::is_auth_completed(ConsoleMode mode) const
{
    auto it = auth_completed.find(mode);
    return it != auth_completed.end() && it->second;
}

void AuthBroker::set_console_authenticated(ConsoleMode mode, bool authenticated)
{
    console_authenticated[mode] = authenticated;
    if (mode == ModeXboxOne && authenticated)
    {
        trace.console_authenticated = true;
    }
}

bool AuthBroker::is_console_authenticated(ConsoleMode mode) const
{
    auto it = console_authenticated.find(mode);
    return it != console_authenticated.end() && it->second;
}

bool AuthBroker::has_response_handler(ConsoleMode mode) const
{
    return response_handlers.find(mode) != response_handlers.end();
}

void AuthBroker::register_auth_source(ConsoleMode mode, std::shared_ptr<AuthSource> source)
{
    if (mode == ModePs4)
    {
        ps4_auth.set_source(std::move(source));
    }
}

void AuthBroker::unregister_auth_source(ConsoleMode mode, const AuthSource *source)
{
    if (mode == ModePs4 && ps4_auth.source().get() == source)
    {
        ps4_auth.set_source(nullptr);
    }
}

bool AuthBroker::has_auth_source(ConsoleMode mode) const
{
    return mode == ModePs4 && ps4_auth.source() != nullptr;
}

uint32_t AuthBroker::auth_source_modes() const
{
    // An Xbox One controller signs through its handler (see the secondary pico's Xbox One relay)
    return (has_auth_source(ModePs4) ? (1u << ModePs4) : 0) | (has_handler(ModeXboxOne) ? (1u << ModeXboxOne) : 0);
}

void AuthBroker::ps4_probed_without_auth()
{
    ps4_probe_without_auth_ms = now_ms() | 1;
}

void AuthBroker::task()
{
    uint32_t const now = now_ms();
    ps4_auth.task(now);
    if (now - last_signer_check_ms < 100)
    {
        return;
    }
    last_signer_check_ms = now;
    save_trace(now);
    if (ps4_probe_without_auth_ms)
    {
        if (now - ps4_probe_without_auth_ms > 5000)
        {
            ps4_probe_without_auth_ms = 0;
        }
        else if (can_auth_ps4_or_ps5())
        {
            ps4_probe_without_auth_ms = 0;
            ConfigManager::instance().host_detected(has_handler(ModePs5) ? ModePs5 : ModePs4);
        }
    }
    // Priorities follow which profiles claim what, so look again now and then
    if (signers.empty())
    {
        return;
    }
    for (size_t i = 0; i < MODES; i++)
    {
        ConsoleMode const mode = static_cast<ConsoleMode>(i);
        bool const idle = !auth_seen[mode] || now - last_auth_ms[mode] > SIGNER_SWAP_IDLE_MS;
        select_signer(mode, is_auth_completed(mode) || idle);
    }
}

void AuthBroker::save_trace(uint32_t now)
{
    // Still counted when off, just not written to flash
    if (!trace.active || !ConfigManager::instance().save_auth_trace())
    {
        return;
    }
    if (!trace.mode)
    {
        trace.mode = ConfigManager::instance().get_current_mode();
    }
    // How it went, saved again when this changes
    uint8_t const outcome = (trace.signed_count ? 1 : 0) | (trace.failures ? 2 : 0) | (trace.console_authenticated ? 4 : 0) |
                            (trace.xbox_responses ? 8 : 0) | (trace.no_source ? 16 : 0);
    if (trace_saves >= TRACE_MAX_SAVES || outcome == saved_outcome)
    {
        return;
    }
    bool const quiet = now - trace.last_ms > TRACE_QUIET_MS;
    // A console that keeps retrying is never quiet, so save what it did so far. The next quiet spell saves again
    bool const overdue = !trace_saves && now - trace.start_ms > TRACE_FIRST_SAVE_MS;
    if (!quiet && !overdue)
    {
        return;
    }
    trace_saves++;
    saved_outcome = quiet ? outcome : 0xFF;
    update_aux_auth_trace(trace);
}
