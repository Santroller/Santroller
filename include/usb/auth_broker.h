#pragma once

#include <functional>
#include <map>
#include <memory>
#include <vector>
#include "config/config.hpp"
#include "usb/ps4_auth_arbiter.hpp"
#include "usb/auth_trace.hpp"

// Forward declarations
typedef struct XGIPProtocol XGIPProtocol;
class UsbHostInterface;

/**
 * Auth Broker - Decouples USB device emulation from USB host for auth passthrough
 *
 * USB Host devices register as auth providers for a specific console mode.
 * USB Device emulators call forward_auth when they receive auth packets from console.
 */
class AuthBroker
{
public:
    using AuthHandler = std::function<void(XGIPProtocol *)>;

    AuthBroker() { ps4_auth.trace = &trace; }

    // What the console did while authenticating. With Config.saveAuthTrace on, saved to the aux block once auth goes quiet for
    // TRACE_QUIET_MS (or has run TRACE_FIRST_SAVE_MS without), and after that only when how it went
    // changes, at most TRACE_MAX_SAVES times a boot
    AuthTrace trace;
    static constexpr uint32_t TRACE_QUIET_MS = 5000;
    static constexpr uint32_t TRACE_FIRST_SAVE_MS = 30000;
    static constexpr uint8_t TRACE_MAX_SAVES = 4;
    // For tests, as if just booted
    void reset_trace_saves()
    {
        trace_saves = 0;
        saved_outcome = 0xFF;
    }

    /**
     * Register an auth handler for a specific console mode
     * Called by USB Host when it's ready to handle auth
     */
    void register_handler(ConsoleMode mode, AuthHandler handler);

    /**
     * Unregister auth handler for a console mode
     * Called by USB Host on disconnect
     */
    void unregister_handler(ConsoleMode mode);

    /**
     * Forward auth packet from console to registered host
     * Called by USB Device when it receives auth from console
     * Returns true if handler was found and called
     */
    bool forward_auth(ConsoleMode mode, XGIPProtocol *packet);

    /**
     * Check if an auth handler is registered for a mode
     */
    bool has_handler(ConsoleMode mode) const;

    /**
     * Register the actual USB host device for HID-style auth (PS4/PS5)
     * This allows emulation devices to get direct access for feature reports
     */
    void register_auth_device(ConsoleMode mode, std::shared_ptr<UsbHostInterface> device);

    /**
     * Get the registered auth device for HID-style auth
     * Returns nullptr if no device is registered
     */
    std::shared_ptr<UsbHostInterface> get_auth_device(ConsoleMode mode) const;

    /**
     * Unregister auth device for a console mode
     */
    void unregister_auth_device(ConsoleMode mode);

    /**
     * Register a response handler for a specific console mode
     * Called by the emulated (console-facing) USB device to receive real
     * auth responses from the host device, so they can be relayed back to
     * the console instead of the host faking an auth-complete locally.
     */
    void register_response_handler(ConsoleMode mode, AuthHandler handler, const void *owner = nullptr);

    /**
     * Unregister the response handler for a console mode
     */
    void unregister_response_handler(ConsoleMode mode);

    /**
     * Unregister the response handler for a console mode, but only if owner registered it.
     * Called by the emulated USB device on teardown: on a config reload the replacement
     * device registers before the old one is destroyed, so this must not remove its handler.
     */
    void unregister_response_handler(ConsoleMode mode, const void *owner);

    /**
     * Forward a real auth response packet from the host device to the
     * registered emulated (console-facing) device.
     * Returns true if a handler was found and called.
     */
    bool forward_auth_response(ConsoleMode mode, XGIPProtocol *packet);

    /**
     * Check if a response handler is registered for a mode
     */
    bool has_response_handler(ConsoleMode mode) const;

    /**
     * Track whether the console/PC has declared auth complete for a mode, so
     * controllers connected afterwards can be completed locally.
     */
    void set_auth_completed(ConsoleMode mode, bool completed);
    bool is_auth_completed(ConsoleMode mode) const;

    /**
     * Whether the console itself finished authenticating, unlike auth_completed this isn't set when
     * the host never started auth (eg a PC). Cleared when the console asks again.
     */
    void set_console_authenticated(ConsoleMode mode, bool authenticated);
    bool is_console_authenticated(ConsoleMode mode) const;

    /**
     * A source that signs PS4 auth challenges: a DualShock 4 or auth dongle on this pico's USB host
     * or on a secondary pico. The emulated PS4 devices share it through ps4_auth (see
     * Ps4AuthArbiter). Unregistering only removes the source if it's still the one registered.
     */
    void register_auth_source(ConsoleMode mode, std::shared_ptr<AuthSource> source);
    void unregister_auth_source(ConsoleMode mode, const AuthSource *source);
    bool has_auth_source(ConsoleMode mode) const;
    // Something can sign a PS4/5 console's challenges
    bool can_auth_ps4_or_ps5() const { return has_auth_source(ModePs4) || has_handler(ModePs5); }
    // A PS4/5 console probed a controller set to auto with nothing to sign with, so it fell back to PS3 mode.
    // If an auth device turns up soon after (it can enumerate after the console probes), switch over.
    void ps4_probed_without_auth();
    // Every mode with an auth source, as a bitmask of 1 << mode
    uint32_t auth_source_modes() const;
    Ps4AuthArbiter ps4_auth;

    // From the main loop
    void task();

    /**
     * Xbox One signers: every device that could answer the console's auth registers, and the best one
     * is the handler (see forward_auth). A dedicated signer beats a controller someone is playing on,
     * and when the handler goes away the next best takes over, so the order things are plugged in
     * doesn't matter. Higher priority wins, then whichever registered first. A better signer only
     * takes over while no auth exchange is running, swapping partway through would break it.
     */
    // Called with the signer's owner, so it can look at how that's being used now
    using SignerPriority = uint8_t (*)(const void *owner);
    static constexpr uint8_t SIGNER_PLAYING = 0;   // a controller a profile is playing on
    static constexpr uint8_t SIGNER_IDLE = 1;      // a controller nothing claimed, or one we can't tell
    static constexpr uint8_t SIGNER_HELD = 2;      // a controller an auth-only profile claimed
    static constexpr uint8_t SIGNER_DEDICATED = 3; // hardware that only signs (the I2C auth chip)
    // No auth packet for this long and an exchange in progress has been given up on
    static constexpr uint32_t SIGNER_SWAP_IDLE_MS = 5000;
    void add_signer(ConsoleMode mode, const void *owner, AuthHandler handler, SignerPriority priority);
    void remove_signer(ConsoleMode mode, const void *owner);
    // Whether owner is the signer the console's auth goes to
    bool is_active_signer(ConsoleMode mode, const void *owner) const;
    // Changes whenever the handler does, so the console's device can tell a new signer from the old one
    uint32_t handler_generation(ConsoleMode mode) const;

private:
    struct Signer
    {
        ConsoleMode mode;
        const void *owner;
        AuthHandler handler;
        SignerPriority priority;
    };
    static constexpr size_t MODES = _ConsoleMode_ARRAYSIZE;
    void select_signer(ConsoleMode mode, bool allow_replace);
    void save_trace(uint32_t now);
    uint8_t trace_saves = 0;
    uint8_t saved_outcome = 0xFF;
    void set_handler(ConsoleMode mode, AuthHandler handler);
    void clear_handler(ConsoleMode mode);
    // In the order they registered
    std::vector<Signer> signers;
    const void *active_signers[MODES] = {};
    uint32_t handler_generations[MODES] = {};
    uint32_t last_auth_ms[MODES] = {};
    // Whether last_auth_ms has been set, a console has sent auth since the handler list was cleared
    bool auth_seen[MODES] = {};
    uint32_t last_signer_check_ms = 0;
    uint32_t ps4_probe_without_auth_ms = 0;
    std::map<ConsoleMode, bool> auth_completed;
    std::map<ConsoleMode, bool> console_authenticated;
    std::map<ConsoleMode, AuthHandler> handlers;
    std::map<ConsoleMode, std::shared_ptr<UsbHostInterface>> auth_devices;
    std::map<ConsoleMode, AuthHandler> response_handlers;
    std::map<ConsoleMode, const void *> response_handler_owners;
};

// Global auth broker instance
extern AuthBroker auth_broker;
