#pragma once
#include <memory>
#include <stdint.h>
#include "input.pb.h"
#include "profiles/profile.hpp"

class Input;

class InputFactory
{
public:
    // Create an input from protobuf
    static std::unique_ptr<Input> create_input(
        const proto_Input &proto_input,
        std::shared_ptr<Profile> profile);

    template <typename T>
    static std::shared_ptr<T> get_device(std::shared_ptr<Profile> profile, uint32_t device_id)
    {
        return std::static_pointer_cast<T>(profile->find_input_device(T::SLOT_KIND, device_id));
    }

    template <typename InputType, typename DeviceType, typename ConfigType>
    static std::unique_ptr<Input> create_midi_input(
        std::shared_ptr<Profile> profile,
        DeviceSlotKind source_kind,
        const ConfigType &config)
    {
        auto device = profile->get_midi_source_device(
            static_cast<uint16_t>(config.deviceid),
            source_kind);
        return std::make_unique<InputType>(
            config,
            device_cast<DeviceType>(device),
            profile.get());
    }
};
