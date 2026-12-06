#pragma once
// Fake managers/profile_manager.hpp: the emulated devices only register their endpoints
#include <stdint.h>
#include "profiles/profile.hpp"
#include "instance.hpp"
#include "emulation/usb/device.hpp"

class ProfileManager
{
public:
    static ProfileManager &instance()
    {
        static ProfileManager manager;
        return manager;
    }
    void map_usb_instance_epin(uint8_t epin, uint8_t interface_id) { (void)epin, (void)interface_id; }
    void map_usb_instance_epout(uint8_t epout, uint8_t interface_id) { (void)epout, (void)interface_id; }
    void commit_xbox_one_auth_holder() {}
    // What every Xbox One controller ranks as for signing, AuthBroker::SIGNER_IDLE unless a test says
    // (Any pointer, as the fake host classes here aren't Devices)
    template <typename T>
    uint8_t xbox_one_signer_priority(const T *) const { return signer_priority; }
    uint8_t signer_priority = 1;
};
