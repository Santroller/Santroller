#include "usb/auth_broker.h"
#include <memory>
#include "pico/time.h"

class UsbHostInterface;

// Global instance
AuthBroker auth_broker;

void AuthBroker::register_handler(ConsoleMode mode, AuthHandler handler)
{
    unregister_handler(mode);
    handlers[mode] = std::move(handler);
}

void AuthBroker::unregister_handler(ConsoleMode mode)
{
    auto it = handlers.find(mode);
    if (it != handlers.end())
    {
        auto handler = std::move(it->second);
        handlers.erase(it);
    }
}

bool AuthBroker::forward_auth(ConsoleMode mode, XGIPProtocol *packet)
{
    auto it = handlers.find(mode);
    if (it != handlers.end() && it->second)
    {
        it->second(packet);
        return true;
    }
    return false;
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

void AuthBroker::task()
{
    ps4_auth.task(to_ms_since_boot(get_absolute_time()));
}
