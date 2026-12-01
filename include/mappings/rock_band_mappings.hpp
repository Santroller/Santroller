#pragma once
#include "mappings/base_mapping.hpp"
#include "mappings/gamepad_mapping.hpp"

class RockBandGuitarButtonMapping : public ButtonMapping
{
public:
    ~RockBandGuitarButtonMapping() {}
    RockBandGuitarButtonMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile);
    void update_hid(uint8_t *report);
    void update_wii(uint8_t format, uint8_t *buf);
    void update_switch(uint8_t *report);
    void update_ps2(uint8_t *report);
    void update_ps3(uint8_t *report);
    void update_ps4(uint8_t *report);
    void update_ps5(uint8_t *report);
    void update_xinput(uint8_t *report);
    void update_ogxbox(uint8_t *report);
    void update_xboxone(uint8_t *report);
};

class RockBandGuitarAxisMapping : public AxisMapping
{
public:
    ~RockBandGuitarAxisMapping() {}
    RockBandGuitarAxisMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile);
    void update_hid(uint8_t *report);
    void update_wii(uint8_t format, uint8_t *buf);
    void update_switch(uint8_t *report);
    void update_ps2(uint8_t *report);
    void update_ps3(uint8_t *report);
    void update_ps4(uint8_t *report);
    void update_ps5(uint8_t *report);
    void update_xinput(uint8_t *report);
    void update_ogxbox(uint8_t *report);
    void update_xboxone(uint8_t *report);
    void update_motion(MotionState &motion);

private:
    TiltMotion m_tilt_motion;
    // 0-4, which pickup selector notch the input is in
    uint8_t pickup_notch() const;
    // the lowest notch is a real position, so the pickup is reported even when "centred"
    bool is_pickup() const { return m_mapping.mapping.mapping.rbAxis == RockBandGuitar_Pickup; }
    uint32_t m_pickup_thresholds[4] = {};
    bool m_has_pickup_thresholds = false;
};

class RockBandDrumsButtonMapping : public ButtonMapping
{
public:
    ~RockBandDrumsButtonMapping() {}
    RockBandDrumsButtonMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile);
    void update_hid(uint8_t *report);
    void update_wii(uint8_t format, uint8_t *buf);
    void update_switch(uint8_t *report);
    void update_ps2(uint8_t *report);
    void update_ps3(uint8_t *report);
    void update_ps4(uint8_t *report);
    void update_ps5(uint8_t *report);
    void update_xinput(uint8_t *report);
    void update_ogxbox(uint8_t *report);
    void update_xboxone(uint8_t *report);
};

class RockBandDrumsAxisMapping : public AxisMapping
{
public:
    ~RockBandDrumsAxisMapping() {}
    RockBandDrumsAxisMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile);
    void update_hid(uint8_t *report);
    void update_wii(uint8_t format, uint8_t *buf);
    void update_switch(uint8_t *report);
    void update_ps2(uint8_t *report);
    void update_ps3(uint8_t *report);
    void update_ps4(uint8_t *report);
    void update_ps5(uint8_t *report);
    void update_xinput(uint8_t *report);
    void update_ogxbox(uint8_t *report);
    void update_xboxone(uint8_t *report);

private:
    bool should_emit_cymbal_hit(RockBandDrumsAxisType axis);
};

class ProGuitarButtonMapping : public ButtonMapping
{
public:
    ~ProGuitarButtonMapping() {}
    ProGuitarButtonMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile);
    void update_hid(uint8_t *report);
    void update_wii(uint8_t format, uint8_t *buf);
    void update_switch(uint8_t *report);
    void update_ps2(uint8_t *report);
    void update_ps3(uint8_t *report);
    void update_ps4(uint8_t *report);
    void update_ps5(uint8_t *report);
    void update_xinput(uint8_t *report);
    void update_ogxbox(uint8_t *report);
    void update_xboxone(uint8_t *report);
};

class ProGuitarAxisMapping : public AxisMapping
{
public:
    ~ProGuitarAxisMapping() {}
    ProGuitarAxisMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile);
    void update_hid(uint8_t *report);
    void update_wii(uint8_t format, uint8_t *buf);
    void update_switch(uint8_t *report);
    void update_ps2(uint8_t *report);
    void update_ps3(uint8_t *report);
    void update_ps4(uint8_t *report);
    void update_ps5(uint8_t *report);
    void update_xinput(uint8_t *report);
    void update_ogxbox(uint8_t *report);
    void update_xboxone(uint8_t *report);
};

class ProKeysButtonMapping : public ButtonMapping
{
public:
    ~ProKeysButtonMapping() {}
    ProKeysButtonMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile);
    void update_hid(uint8_t *report);
    void update_wii(uint8_t format, uint8_t *buf);
    void update_switch(uint8_t *report);
    void update_ps2(uint8_t *report);
    void update_ps3(uint8_t *report);
    void update_ps4(uint8_t *report);
    void update_ps5(uint8_t *report);
    void update_xinput(uint8_t *report);
    void update_ogxbox(uint8_t *report);
    void update_xboxone(uint8_t *report);
};

class ProKeysAxisMapping : public AxisMapping
{
public:
    ~ProKeysAxisMapping() {}
    ProKeysAxisMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile);
    void update_hid(uint8_t *report);
    void update_wii(uint8_t format, uint8_t *buf);
    void update_switch(uint8_t *report);
    void update_ps2(uint8_t *report);
    void update_ps3(uint8_t *report);
    void update_ps4(uint8_t *report);
    void update_ps5(uint8_t *report);
    void update_xinput(uint8_t *report);
    void update_ogxbox(uint8_t *report);
    void update_xboxone(uint8_t *report);

private:
    // The touch strip, 0 untouched, otherwise 0x05 - 0x75 along it
    uint8_t touch_pad();
};

class ProKeysKeyMapping : public Mapping
{
public:
    ~ProKeysKeyMapping() {}
    ProKeysKeyMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile);
    void update(bool full_poll, bool send_events);
    void update_keyboardmania(uint8_t *report) override;
    void update_hid(uint8_t *report);
    void update_wii(uint8_t format, uint8_t *buf);
    void update_switch(uint8_t *report);
    void update_ps2(uint8_t *report);
    void update_ps3(uint8_t *report);
    void update_ps4(uint8_t *report);
    void update_ps5(uint8_t *report);
    void update_xinput(uint8_t *report);
    void update_ogxbox(uint8_t *report);
    void update_xboxone(uint8_t *report);

private:
    bool m_is_multiple = false;
    uint32_t m_active_keys = 0;
    uint8_t m_key_velocities[25] = {0};
    bool m_single_pressed = false;
    uint8_t m_single_velocity = 0;
    bool m_last_sent_pressed = false;
    uint64_t m_last_poll = 0;
};
