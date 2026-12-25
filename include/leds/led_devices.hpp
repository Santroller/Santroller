#pragma once
#include "leds/base_led.hpp"
#include "config.pb.h"
#include "devices/base.hpp"
#include "devices/dmx.hpp"
#include "devices/stp16cpc.hpp"
#include "devices/vtechexpander.hpp"
#include "devices/mpr121.hpp"
#include "devices/display.hpp"
#include "devices/gpio_led_group.hpp"
#include "devices/xbox360_rf.hpp"
#include "devices/secondary_pico.hpp"
#include "leds/display_element_data.hpp"
#include "input/input.hpp"
#include <memory>
#include <vector>

class RgbLedDevice : public LedMappingDevice
{
public:
    RgbLedDevice(proto_RGBLedDevice device, std::shared_ptr<LedDevice> led_device) : LedMappingDevice(), m_device(device), m_led_device(std::move(led_device))
    {
        setup();
    }
    void off();
    void test_on() override;
    void write_val(uint16_t val);
    void write_val_raw(uint8_t index, uint8_t r, uint8_t g, uint8_t b, uint8_t brightness);
    void write_val_at(uint8_t index, uint16_t val) override;
    void setup();
    bool supports_brightness();
    uint8_t led_count();
    LedId led_id(uint8_t i);

protected:
    // false when the colour for val is black and there's no start colour, which leaves the LED to whatever
    // else drives it
    bool colour(uint16_t val, uint8_t &r, uint8_t &g, uint8_t &b, uint8_t &w) override;
    bool is_rgb() override { return true; }
    proto_RGBLedDevice m_device;
    std::shared_ptr<LedDevice> m_led_device;
    float scaleR = 0;
    float scaleG = 0;
    float scaleB = 0;
    float scaleBrightness = 0;
    uint16_t startR;
    uint16_t startG;
    uint16_t startB;
    uint16_t endR;
    uint16_t endG;
    uint16_t endB;
    uint32_t m_pos = 0;
};

class GpioLedDevice : public LedMappingDevice
{
public:
    GpioLedDevice(proto_GpioLedDevice device) : LedMappingDevice(), m_device(device)
    {
        setup();
    }
    // Nothing else turns the pin off once its profile is no longer active
    ~GpioLedDevice();
    void off();
    void write_val(uint16_t val);
    void write_val_raw(uint8_t index, uint8_t r, uint8_t g, uint8_t b, uint8_t brightness);
    void setup();
    bool supports_brightness();
    uint8_t led_count();
    LedId led_id(uint8_t i);

    // Driving one pin, shared with the LEDs of a GPIO LED group. val is a PWM level for analog LEDs,
    // otherwise any non zero val lights it.
    static void setup_pin(const proto_GpioLedDevice &led);
    static void write_pin(const proto_GpioLedDevice &led, uint16_t val);
    static void write_pin_raw(const proto_GpioLedDevice &led, uint8_t r, uint8_t g, uint8_t b);
    // Every GPIO LED, grouped or not, shares the Pico's pins
    static LedId pin_id(int32_t pin);

protected:
    proto_GpioLedDevice m_device;
};

// Some of the LEDs of a GpioLedGroupDevice, so player LED styles and patterns can run across them
class GpioGroupLedDevice : public LedMappingDevice
{
public:
    // peripheral is the secondary Pico the group's pins are on, null for this one's
    GpioGroupLedDevice(proto_GpioGroupLedDevice device, std::shared_ptr<GpioLedGroupDevice> group,
                       std::shared_ptr<SecondaryPicoDevice> peripheral);
    ~GpioGroupLedDevice();
    void off();
    void write_val(uint16_t val);
    void write_val_raw(uint8_t index, uint8_t r, uint8_t g, uint8_t b, uint8_t brightness);
    void write_val_at(uint8_t index, uint16_t val) override;
    void setup();
    bool supports_brightness();
    uint8_t led_count();
    LedId led_id(uint8_t i);

protected:
    // The pins of the LEDs this drives, in the order listed (any past the end of the group are left out)
    std::vector<proto_GpioLedDevice> m_pins;
    std::shared_ptr<GpioLedGroupDevice> m_group;
    std::shared_ptr<SecondaryPicoDevice> m_peripheral;
    // Its pins on the secondary Pico are held, which is only done once
    bool m_used = false;
    void write_pin(const proto_GpioLedDevice &led, uint16_t val);
};

class VTechGuitarIoExpanderLedDevice : public LedMappingDevice
{
public:
    VTechGuitarIoExpanderLedDevice(proto_VTechGuitarIOExpanderLedDevice device, std::shared_ptr<VTechGuitarIOExpanderDevice> led_device) : LedMappingDevice(), m_device(device), m_led_device(std::move(led_device))
    {
        setup();
    }
    void off();
    void write_val(uint16_t val);
    void write_val_raw(uint8_t index, uint8_t r, uint8_t g, uint8_t b, uint8_t brightness);
    void write_val_at(uint8_t index, uint16_t val) override;
    void setup();
    bool supports_brightness();
    uint8_t led_count();
    LedId led_id(uint8_t i);

protected:
    proto_VTechGuitarIOExpanderLedDevice m_device;
    std::shared_ptr<VTechGuitarIOExpanderDevice> m_led_device;
    uint8_t m_led_count = 0;
};

class STP16CPCLedDevice : public LedMappingDevice
{
public:
    STP16CPCLedDevice(proto_STP16CPCLedDevice device, std::shared_ptr<STP16CPCDevice> led_device) : LedMappingDevice(), m_device(device), m_led_device(std::move(led_device))
    {
        setup();
    }
    void off();
    void write_val(uint16_t val);
    void write_val_raw(uint8_t index, uint8_t r, uint8_t g, uint8_t b, uint8_t brightness);
    void write_val_at(uint8_t index, uint16_t val) override;
    void setup();
    bool supports_brightness();
    uint8_t led_count();
    LedId led_id(uint8_t i);

protected:
    proto_STP16CPCLedDevice m_device;
    std::shared_ptr<STP16CPCDevice> m_led_device;
};

// Quadrant LEDs on an Xbox 360 RF module's ring, which are only on or off
class Xbox360RfLedDevice : public LedMappingDevice
{
public:
    Xbox360RfLedDevice(proto_Xbox360RfLedDevice device, std::shared_ptr<Xbox360RfDevice> led_device) : LedMappingDevice(), m_device(device), m_led_device(std::move(led_device))
    {
        setup();
    }
    // The module is kept when the config reloads, so it'd keep showing them
    ~Xbox360RfLedDevice();
    void off();
    void write_val(uint16_t val);
    void write_val_raw(uint8_t index, uint8_t r, uint8_t g, uint8_t b, uint8_t brightness);
    void write_val_at(uint8_t index, uint16_t val) override;
    void setup();
    bool supports_brightness();
    uint8_t led_count();
    LedId led_id(uint8_t i);

protected:
    proto_Xbox360RfLedDevice m_device;
    std::shared_ptr<Xbox360RfDevice> m_led_device;
};

class DMXLedDevice : public LedMappingDevice
{
public:
    DMXLedDevice(proto_DMXLedDevice device, std::shared_ptr<DMXDevice> led_device) : LedMappingDevice(), m_device(device), m_led_device(std::move(led_device))
    {
        setup();
    }
    void off();
    void write_val(uint16_t val);
    void write_val_raw(uint8_t index, uint8_t r, uint8_t g, uint8_t b, uint8_t brightness);
    void setup();
    bool supports_brightness();
    uint8_t led_count();
    LedId led_id(uint8_t i);

protected:
    proto_DMXLedDevice m_device;
    std::shared_ptr<DMXDevice> m_led_device;
};

class MPR121LedDevice : public LedMappingDevice
{
public:
    MPR121LedDevice(proto_MPR121LedDevice device, std::shared_ptr<MPR121Device> led_device) : LedMappingDevice(), m_device(device), m_led_device(std::move(led_device))
    {
        setup();
    }
    void off();
    void write_val(uint16_t val);
    void write_val_raw(uint8_t index, uint8_t r, uint8_t g, uint8_t b, uint8_t brightness);
    void setup();
    bool supports_brightness();
    uint8_t led_count();
    LedId led_id(uint8_t i);

protected:
    proto_MPR121LedDevice m_device;
    std::shared_ptr<MPR121Device> m_led_device;
};

// A pin on a secondary pico, which it drives for us
class PeripheralLedDevice : public LedMappingDevice
{
public:
    PeripheralLedDevice(proto_PeripheralLedDevice device, std::shared_ptr<SecondaryPicoDevice> peripheral)
        : LedMappingDevice(), m_device(device), m_peripheral(std::move(peripheral))
    {
        setup();
    }
    ~PeripheralLedDevice();
    void off();
    void write_val(uint16_t val);
    void write_val_raw(uint8_t index, uint8_t r, uint8_t g, uint8_t b, uint8_t brightness);
    void setup();
    bool supports_brightness() { return false; }
    uint8_t led_count() { return 1; }
    LedId led_id(uint8_t i) { return {m_peripheral.get(), (uint32_t)m_device.pin}; }

protected:
    proto_PeripheralLedDevice m_device;
    std::shared_ptr<SecondaryPicoDevice> m_peripheral;
    bool m_used = false;
};

// One element on a display: text and images show while the value is non zero, bars are filled by it. Each
// one is its own LED, so they never cover each other up. With frames, it animates while it's shown.
class DisplayLedDevice : public LedMappingDevice, public DisplayElement
{
public:
    // stick_x and stick_y move a joystick's dot, they're null for the other elements
    DisplayLedDevice(proto_DisplayLedDevice device, DisplayElementData data, std::unique_ptr<Input> stick_x,
                     std::unique_ptr<Input> stick_y, std::shared_ptr<DisplayDevice> display)
        : LedMappingDevice(), m_device(device), m_image(std::move(data.image)), m_frames(std::move(data.frames)),
          m_stick_x(std::move(stick_x)),
          m_stick_y(std::move(stick_y)), m_display(std::move(display))
    {
        m_display->add_element(this);
    }
    ~DisplayLedDevice() { m_display->remove_element(this); }
    void off();
    void write_val(uint16_t val);
    void write_val_raw(uint8_t index, uint8_t r, uint8_t g, uint8_t b, uint8_t brightness);
    void setup();
    bool supports_brightness() { return false; }
    uint8_t led_count() { return 1; }
    LedId led_id(uint8_t i) { return {this, 0}; }
    void draw(MonoFramebuffer &frame);
    void tick();

protected:
    void set_state(bool visible, uint16_t value);
    proto_DisplayLedDevice m_device;
    std::vector<uint8_t> m_image;
    // The animation's frames after the first, which is the element itself
    std::vector<DisplayFrameData> m_frames;
    // Which frame is showing (0 being the element itself), and when it started
    size_t m_frame = 0;
    uint32_t m_frame_start = 0;
    std::unique_ptr<Input> m_stick_x;
    std::unique_ptr<Input> m_stick_y;
    std::shared_ptr<DisplayDevice> m_display;
    bool m_visible = false;
    uint16_t m_value = 0;
    // Where a joystick is, centred until its inputs say otherwise
    uint16_t m_stick_x_value = UINT16_MAX / 2;
    uint16_t m_stick_y_value = UINT16_MAX / 2;
};
