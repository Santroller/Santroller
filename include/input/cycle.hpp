#include "devices/cycle.hpp"
#include "input.hpp"
#include "input.pb.h"
#include <memory>
#include <vector>
#pragma once
class CycleInput : public Input
{
public:
    CycleInput();
    void load(proto_CycleInput config, std::shared_ptr<CycleDevice> device,
              std::unique_ptr<Input> input, std::unique_ptr<Input> input_reverse,
              std::vector<std::unique_ptr<Input>> direct = {});
    bool tick_digital_raw() override;
    uint16_t tick_analog();
    bool has_independent_analog_value() const override
    {
        return m_input ? m_input->has_independent_analog_value() : false;
    }
    void setup();
    uint64_t hardware_id() const override
    {
        if (m_input)
            return m_input->hardware_id();
        if (m_input_reverse)
            return m_input_reverse->hardware_id();
        for (const auto &direct : m_direct)
        {
            if (direct)
                return direct->hardware_id();
        }
        return 0;
    }
    // The value comes from the cycle device, which keeps its position even when
    // whatever steps it is missing
    bool valid() const override { return m_device != nullptr; }
    void link_device(bool claim_devices) override
    {
        if (m_input)
            m_input->link_device(claim_devices);
        if (m_input_reverse)
            m_input_reverse->link_device(claim_devices);
        for (auto &direct : m_direct)
        {
            if (direct)
                direct->link_device(claim_devices);
        }
    }
    uint32_t linked_device_serial() const override
    {
        uint32_t serial = mix_serial(mix_serial(0, m_input.get()), m_input_reverse.get());
        for (const auto &direct : m_direct)
        {
            serial = mix_serial(serial, direct.get());
        }
        return serial;
    }

private:
    std::unique_ptr<Input> m_input;
    std::unique_ptr<Input> m_input_reverse;
    uint32_t m_last_toggled = 0;
    bool m_last_state = false;
    bool m_last_state_reverse = false;
    // inputDirect, by position; null where a position has none
    std::vector<std::unique_ptr<Input>> m_direct;
    std::vector<bool> m_direct_last_state;
    std::shared_ptr<CycleDevice> m_device;
};