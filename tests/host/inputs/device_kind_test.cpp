// What kind of device something is, and finding the device an input's id refers to
#include "inputs_test_support.hpp"

namespace
{
class KindDevice : public TestDevice
{
public:
    KindDevice(uint16_t id, DeviceSlotKind kind) : TestDevice(id), m_kind(kind) {}
    DeviceSlotKind slot_kind() const override { return m_kind; }

private:
    DeviceSlotKind m_kind;
};

class DeviceKindTest : public InputsTest
{
protected:
    std::shared_ptr<Profile> profile = make_profile();

    std::shared_ptr<Device> configure(uint16_t id, DeviceSlotKind kind)
    {
        return profile->devices[id] = std::make_shared<KindDevice>(id, kind);
    }
    std::shared_ptr<Device> claim(DeviceSlotKind slot, uint16_t slot_id, DeviceSlotKind kind)
    {
        return profile->claimed_devices[{slot, slot_id}] = std::make_shared<KindDevice>(100, kind);
    }
};
} // namespace

TEST_F(DeviceKindTest, UsbBluetoothAndWiiDevicesAreMidiDevicesToo)
{
    for (auto kind : {DeviceSlotKind::MIDI, DeviceSlotKind::USB, DeviceSlotKind::Bluetooth, DeviceSlotKind::WiiExtension})
    {
        KindDevice device(1, kind);
        EXPECT_TRUE(device.is_midi_device()) << (int)kind;
        EXPECT_TRUE(device.is_kind(DeviceSlotKind::MIDI)) << (int)kind;
    }
    for (auto kind : {DeviceSlotKind::PS2, DeviceSlotKind::SNES, DeviceSlotKind::Joybus, DeviceSlotKind::None})
    {
        KindDevice device(1, kind);
        EXPECT_FALSE(device.is_midi_device()) << (int)kind;
        EXPECT_FALSE(device.is_kind(DeviceSlotKind::MIDI)) << (int)kind;
    }
}

TEST_F(DeviceKindTest, OtherKindsOnlyMatchThemselves)
{
    const DeviceSlotKind kinds[] = {DeviceSlotKind::WiiExtension, DeviceSlotKind::PS2, DeviceSlotKind::USB, DeviceSlotKind::Bluetooth, DeviceSlotKind::SNES, DeviceSlotKind::Joybus};
    for (auto kind : kinds)
    {
        KindDevice device(1, kind);
        EXPECT_TRUE(device.is_kind(DeviceSlotKind::None));
        for (auto other : kinds)
        {
            EXPECT_EQ(device.is_kind(other), kind == other);
        }
        EXPECT_EQ(device.is_usb_host_interface(), kind == DeviceSlotKind::USB);
        EXPECT_EQ(device.is_bluetooth_host_interface(), kind == DeviceSlotKind::Bluetooth);
    }
}

TEST_F(DeviceKindTest, InputFindsWhatItsSlotClaimed)
{
    profile->per_kind_slot_ids = true;
    auto usb = claim(DeviceSlotKind::USB, 0, DeviceSlotKind::USB);
    auto ps2 = claim(DeviceSlotKind::PS2, 0, DeviceSlotKind::PS2);
    EXPECT_EQ(profile->find_input_device(DeviceSlotKind::USB, 0), usb);
    EXPECT_EQ(profile->find_input_device(DeviceSlotKind::PS2, 0), ps2);
    EXPECT_EQ(profile->find_input_device(DeviceSlotKind::USB, 1), nullptr);
}

TEST_F(DeviceKindTest, OnlyLegacyProfilesFallBackToAnySlotOfThatKind)
{
    claim(DeviceSlotKind::PS2, 0, DeviceSlotKind::PS2);
    auto usb = claim(DeviceSlotKind::USB, 0, DeviceSlotKind::USB);
    profile->per_kind_slot_ids = false;
    EXPECT_EQ(profile->find_input_device(DeviceSlotKind::USB, 7), usb);
    profile->per_kind_slot_ids = true;
    EXPECT_EQ(profile->find_input_device(DeviceSlotKind::USB, 7), nullptr);
}

TEST_F(DeviceKindTest, FallsBackToTheConfiguredDevice)
{
    auto wii = configure(3, DeviceSlotKind::WiiExtension);
    auto plain = configure(4, DeviceSlotKind::None);
    EXPECT_EQ(profile->find_input_device(DeviceSlotKind::WiiExtension, 3), wii);
    // Not of the kind asked for
    EXPECT_EQ(profile->find_input_device(DeviceSlotKind::PS2, 3), nullptr);
    EXPECT_EQ(profile->find_input_device(DeviceSlotKind::None, 4), plain);
    EXPECT_EQ(profile->find_input_device(DeviceSlotKind::None, 5), nullptr);
}

// Games only understand their own portal, so another one plugged into the same profile is left alone
TEST_F(DeviceKindTest, ProfilesOnlyPassOnTheirOwnPortal)
{
    class PortalDevice : public KindDevice
    {
    public:
        PortalDevice(uint16_t id, SubType type) : KindDevice(id, DeviceSlotKind::USB), m_link(type) { still_connected = true; }
        ToyPortalLink *toy_portal() override { return &m_link; }

    private:
        ToyPortalLink m_link;
    };
    profile->claimed_devices[{DeviceSlotKind::USB, 1}] = std::make_shared<PortalDevice>(100, DisneyInfinity);
    auto dimensions = std::make_shared<PortalDevice>(101, LegoDimensions);
    profile->claimed_devices[{DeviceSlotKind::USB, 2}] = dimensions;
    profile->subtype = LegoDimensions;
    EXPECT_EQ(profile->toy_portal(), dimensions->toy_portal());
    profile->subtype = Skylanders;
    EXPECT_EQ(profile->toy_portal(), nullptr);
}
