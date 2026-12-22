// The PIO-USB hub output: the hub the console enumerates, the devices behind its ports, and the
// tinyusb calls those devices make going to their own port.
#include <gtest/gtest.h>
#include <memory>
#include <string.h>
#include "usbhub_test_support.hpp"
#include "usb/pio_hub/pio_usb_hub.hpp"
#include "usb/pio_hub/usb_port.hpp"
#include "emulation/usb/device.hpp"

namespace
{
constexpr uint8_t HUB_ADDR = 1;
constexpr uint16_t PORT_STAT_CONNECTION = 1 << 0;
constexpr uint16_t PORT_STAT_ENABLE = 1 << 1;
constexpr uint16_t PORT_STAT_RESET = 1 << 4;
constexpr uint16_t PORT_STAT_POWER = 1 << 8;
constexpr uint16_t C_PORT_CONNECTION = 1 << 0;
constexpr uint16_t C_PORT_RESET = 1 << 4;

const uint8_t report_descriptor[] = {0x05, 0x01, 0x09, 0x05, 0xA1, 0x01, 0x75, 0x08, 0x95, 0x08,
                                     0x81, 0x02, 0x91, 0x02, 0xC0};

// A HID device that talks to tinyusb the way the emulated devices do, with TUD_OPT_RHPORT
class TestDevice : public UsbDevice
{
public:
    explicit TestDevice(uint16_t pid, uint8_t report_len = 8) : m_pid(pid), m_report_len(report_len) {}

    size_t config_descriptor(uint8_t *desc, size_t remaining) override
    {
        const uint8_t d[] = {
            // Interface: HID, two endpoints
            9, TUSB_DESC_INTERFACE, interface_id, 0, 2, TUSB_CLASS_HID, 0, 0, 0,
            // HID descriptor
            9, HID_DESC_TYPE_HID, 0x11, 0x01, 0, 1, HID_DESC_TYPE_REPORT, sizeof(report_descriptor), 0,
            // Endpoints, OUT then IN
            7, TUSB_DESC_ENDPOINT, epout, TUSB_XFER_INTERRUPT, 64, 0, 1,
            7, TUSB_DESC_ENDPOINT, epin, TUSB_XFER_INTERRUPT, 64, 0, 1};
        if (remaining < sizeof(d))
        {
            return 0;
        }
        memcpy(desc, d, sizeof(d));
        return sizeof(d);
    }
    size_t device_name(uint8_t, char *) override { return 0; }
    void device_descriptor(tusb_desc_device_t *desc) override
    {
        desc->idVendor = 0x12ba;
        desc->idProduct = m_pid;
    }
    bool interrupt_xfer(uint8_t ep_addr, xfer_result_t, uint32_t len) override
    {
        if (ep_addr == epout)
        {
            received_out.assign(out_buf, out_buf + len);
            usbd_edpt_xfer(TUD_OPT_RHPORT, epout, out_buf, sizeof(out_buf), false);
        }
        else
        {
            in_completions++;
        }
        return true;
    }
    bool control_transfer(uint8_t stage, tusb_control_request_t const *request) override
    {
        if (request->bmRequestType_bit.type == TUSB_REQ_TYPE_STANDARD && request->bRequest == TUSB_REQ_GET_DESCRIPTOR &&
            (request->wValue >> 8) == HID_DESC_TYPE_REPORT)
        {
            return stage != CONTROL_STAGE_SETUP ||
                   tud_control_xfer(TUD_OPT_RHPORT, request, (void *)report_descriptor, sizeof(report_descriptor));
        }
        if (request->bmRequestType_bit.type != TUSB_REQ_TYPE_CLASS)
        {
            return false;
        }
        if (request->bRequest == HID_REQ_CONTROL_GET_REPORT)
        {
            if (stage == CONTROL_STAGE_SETUP)
            {
                for (int i = 0; i < 64; i++)
                {
                    ctrl_buf[i] = i;
                }
                return tud_control_xfer(TUD_OPT_RHPORT, request, ctrl_buf, feature_len);
            }
            return true;
        }
        if (request->bRequest == HID_REQ_CONTROL_SET_REPORT)
        {
            if (stage == CONTROL_STAGE_SETUP)
            {
                return tud_control_xfer(TUD_OPT_RHPORT, request, ctrl_buf, request->wLength);
            }
            if (stage == CONTROL_STAGE_DATA)
            {
                feature_set.assign(ctrl_buf, ctrl_buf + request->wLength);
            }
            return true;
        }
        return false;
    }
    uint16_t open(tusb_desc_interface_t const *itf_desc, uint16_t max_len) override
    {
        const uint8_t *p = tu_desc_next(tu_desc_next(itf_desc));
        if (!usbd_open_edpt_pair(TUD_OPT_RHPORT, p, 2, TUSB_XFER_INTERRUPT, &epout, &epin))
        {
            return 0;
        }
        opened++;
        usbd_edpt_xfer(TUD_OPT_RHPORT, epout, out_buf, sizeof(out_buf), false);
        return 9 + 9 + 7 + 7;
    }
    bool send(uint8_t value)
    {
        if (!tud_ready() || usbd_edpt_busy(TUD_OPT_RHPORT, epin))
        {
            return false;
        }
        memset(in_buf, value, m_report_len);
        return usbd_edpt_xfer(TUD_OPT_RHPORT, epin, in_buf, m_report_len, false);
    }

    uint8_t epin = 0x81;
    uint8_t epout = 0x01;
    uint16_t feature_len = 64;
    int opened = 0;
    int in_completions = 0;
    std::vector<uint8_t> received_out;
    std::vector<uint8_t> feature_set;

private:
    uint16_t m_pid;
    uint8_t m_report_len;
    uint8_t out_buf[64];
    uint8_t in_buf[64];
    uint8_t ctrl_buf[128];
};

class PioUsbHubTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        hub().stop();
        fake_mdev::reset();
        fake_clock::set(1000);
        fake_native::control_xfer_calls = 0;
        fake_native::edpt_xfer_calls = 0;
        pio_usb_configuration_t config = {};
        ASSERT_TRUE(hub().start(config, -1));
    }
    void TearDown() override { hub().stop(); }

    static PioUsbHub &hub() { return PioUsbHub::instance(); }

    // Loads "profiles", each device claiming a port with its key as InstanceFactory does
    std::vector<uint8_t> load_keyed(std::initializer_list<std::pair<uint64_t, std::shared_ptr<TestDevice>>> devices)
    {
        std::vector<uint8_t> ports;
        hub().begin_rebuild();
        for (const auto &[key, device] : devices)
        {
            uint8_t port = hub().claim_port(key);
            hub().bind(port, device);
            ports.push_back(port);
        }
        hub().end_rebuild();
        return ports;
    }
    // Keyed by position, so the same list loaded again keeps its ports
    std::vector<uint8_t> load(std::initializer_list<std::shared_ptr<TestDevice>> devices)
    {
        std::vector<uint8_t> ports;
        hub().begin_rebuild();
        uint64_t key = 0;
        for (const auto &device : devices)
        {
            uint8_t port = hub().claim_port(key++);
            hub().bind(port, device);
            ports.push_back(port);
        }
        hub().end_rebuild();
        return ports;
    }

    // What ProfileManager does for an instance every loop
    static bool send_from(uint8_t port, TestDevice &device, uint8_t value)
    {
        UsbPortScope scope(port);
        return device.send(value);
    }

    Console console;
};
} // namespace

TEST_F(PioUsbHubTest, EnumeratesAsAFourPortHub)
{
    fake_mdev::push_bus_reset();
    console.run();
    auto device = console.get_descriptor(0, TUSB_DESC_DEVICE, 0, 64);
    ASSERT_TRUE(device.ok);
    ASSERT_EQ(device.data.size(), 18u);
    EXPECT_EQ(device.data[4], TUSB_CLASS_HUB);

    ASSERT_TRUE(console.set_address(0, HUB_ADDR));
    EXPECT_EQ(fake_mdev::slot_for_address(HUB_ADDR), 0);
    EXPECT_EQ(fake_mdev::slot_for_address(0), -1);

    ASSERT_TRUE(console.set_configuration(HUB_ADDR, 1));
    EXPECT_TRUE(fake_mdev::endpoint_open(0, 0x81));

    auto hub_desc = console.control(HUB_ADDR, 0xA0, 6, 0x2900, 0, 71);
    ASSERT_TRUE(hub_desc.ok);
    ASSERT_EQ(hub_desc.data.size(), 9u);
    EXPECT_EQ(hub_desc.data[1], 0x29);
    EXPECT_EQ(hub_desc.data[2], 4);
}

TEST_F(PioUsbHubTest, ADeviceShowsUpOnceItsPortIsPowered)
{
    auto device = std::make_shared<TestDevice>(0x0200);
    auto ports = load({device});
    ASSERT_EQ(ports[0], 1);

    fake_mdev::push_bus_reset();
    console.run();
    console.set_address(0, HUB_ADDR);
    console.set_configuration(HUB_ADDR, 1);
    EXPECT_EQ(console.port_status(HUB_ADDR, 1).first & PORT_STAT_CONNECTION, 0);

    console.set_port_feature(HUB_ADDR, 1, 8);
    auto [status, change] = console.port_status(HUB_ADDR, 1);
    EXPECT_EQ(status, PORT_STAT_CONNECTION | PORT_STAT_POWER);
    EXPECT_EQ(change, C_PORT_CONNECTION);

    // The status change endpoint says which port changed
    auto report = console.interrupt_in(HUB_ADDR, 0x81);
    ASSERT_TRUE(report);
    EXPECT_EQ(*report, std::vector<uint8_t>{1 << 1});
    // And nothing more until something else changes
    EXPECT_FALSE(console.interrupt_in(HUB_ADDR, 0x81));
}

TEST_F(PioUsbHubTest, EnumeratesTheDeviceBehindAPort)
{
    auto device = std::make_shared<TestDevice>(0x0200);
    load({device});
    console.enumerate_hub(HUB_ADDR);

    console.clear_port_feature(HUB_ADDR, 1, 16);
    console.set_port_feature(HUB_ADDR, 1, 4);
    EXPECT_TRUE(console.port_status(HUB_ADDR, 1).first & PORT_STAT_RESET);
    // Nothing answers on address 0 until the reset is over
    EXPECT_EQ(fake_mdev::slot_for_address(0), -1);
    fake_clock::advance(20);
    console.run();
    auto [status, change] = console.port_status(HUB_ADDR, 1);
    EXPECT_TRUE(status & PORT_STAT_ENABLE);
    EXPECT_TRUE(change & C_PORT_RESET);
    EXPECT_EQ(fake_mdev::slot_for_address(0), 1);

    auto desc = console.get_descriptor(0, TUSB_DESC_DEVICE, 0, 64);
    ASSERT_TRUE(desc.ok);
    tusb_desc_device_t device_desc;
    memcpy(&device_desc, desc.data.data(), sizeof(device_desc));
    EXPECT_EQ(device_desc.idVendor, 0x12ba);
    EXPECT_EQ(device_desc.idProduct, 0x0200);

    ASSERT_TRUE(console.set_address(0, 5));
    EXPECT_EQ(fake_mdev::slot_for_address(5), 1);

    auto config = console.get_descriptor(5, TUSB_DESC_CONFIGURATION, 0, 255);
    ASSERT_TRUE(config.ok);
    ASSERT_EQ(config.data.size(), 9u + 32u);
    EXPECT_EQ(config.data[4], 1); // bNumInterfaces

    ASSERT_TRUE(console.set_configuration(5, 1));
    EXPECT_EQ(device->opened, 1);
    EXPECT_TRUE(fake_mdev::endpoint_open(1, 0x81));
    // It armed its OUT endpoint on its own port, not the native one
    EXPECT_TRUE(fake_mdev::has_transfer(1, 0x01));
    EXPECT_EQ(fake_native::edpt_xfer_calls, 0);

    auto report_desc = console.control(5, 0x81, TUSB_REQ_GET_DESCRIPTOR, HID_DESC_TYPE_REPORT << 8, 0, 255);
    ASSERT_TRUE(report_desc.ok);
    EXPECT_EQ(report_desc.data, std::vector<uint8_t>(report_descriptor, report_descriptor + sizeof(report_descriptor)));

    ASSERT_TRUE(send_from(1, *device, 0x42));
    auto input = console.interrupt_in(5, 0x81);
    ASSERT_TRUE(input);
    EXPECT_EQ(*input, std::vector<uint8_t>(8, 0x42));
    EXPECT_EQ(device->in_completions, 1);

    ASSERT_TRUE(console.interrupt_out(5, 0x01, {1, 2, 3}));
    EXPECT_EQ(device->received_out, (std::vector<uint8_t>{1, 2, 3}));
}

TEST_F(PioUsbHubTest, EachDeviceHasItsOwnAddressAndSerial)
{
    auto first = std::make_shared<TestDevice>(0x0200);
    auto second = std::make_shared<TestDevice>(0x0210);
    load({first, second});
    console.enumerate_hub(HUB_ADDR);
    ASSERT_TRUE(console.enumerate_port(HUB_ADDR, 1, 2));
    ASSERT_TRUE(console.enumerate_port(HUB_ADDR, 2, 3));

    ASSERT_TRUE(send_from(1, *first, 1));
    ASSERT_TRUE(send_from(2, *second, 2));
    EXPECT_EQ(*console.interrupt_in(3, 0x81), std::vector<uint8_t>(8, 2));
    EXPECT_EQ(*console.interrupt_in(2, 0x81), std::vector<uint8_t>(8, 1));

    auto serial = [&](uint8_t addr) {
        auto result = console.get_descriptor(addr, TUSB_DESC_STRING, 3, 255, 0x0409);
        std::string text;
        for (size_t i = 2; i + 1 < result.data.size(); i += 2)
        {
            text += (char)result.data[i];
        }
        return text;
    };
    EXPECT_EQ(serial(2), "E66118604B1F4A2E-1");
    EXPECT_EQ(serial(3), "E66118604B1F4A2E-2");
}

TEST_F(PioUsbHubTest, OnlyTheResetPortAnswersAddressZero)
{
    auto first = std::make_shared<TestDevice>(0x0200);
    auto second = std::make_shared<TestDevice>(0x0210);
    load({first, second});
    console.enumerate_hub(HUB_ADDR);

    // Port 1 is reset but never given an address (eg its enumeration failed)
    console.set_port_feature(HUB_ADDR, 1, 4);
    fake_clock::advance(20);
    console.run();
    EXPECT_EQ(fake_mdev::slot_for_address(0), 1);

    console.set_port_feature(HUB_ADDR, 2, 4);
    fake_clock::advance(20);
    console.run();
    EXPECT_EQ(fake_mdev::slot_for_address(0), 2);
    auto desc = console.get_descriptor(0, TUSB_DESC_DEVICE, 0, 18);
    ASSERT_TRUE(desc.ok);
    EXPECT_EQ(desc.data[10] | (desc.data[11] << 8), 0x0210);
}

TEST_F(PioUsbHubTest, AShortReplyThatFillsItsPacketsEndsWithAZeroLengthPacket)
{
    auto device = std::make_shared<TestDevice>(0x0200);
    load({device});
    console.enumerate_hub(HUB_ADDR);
    ASSERT_TRUE(console.enumerate_port(HUB_ADDR, 1, 2));

    // 64 bytes for a 128 byte request: a full packet, then a zero length one to end it early
    auto report = console.control(2, 0xA1, HID_REQ_CONTROL_GET_REPORT, 0x0300, 0, 128);
    ASSERT_TRUE(report.ok);
    EXPECT_EQ(report.data.size(), 64u);
}

TEST_F(PioUsbHubTest, ControlOutDataReachesTheDevice)
{
    auto device = std::make_shared<TestDevice>(0x0200);
    load({device});
    console.enumerate_hub(HUB_ADDR);
    ASSERT_TRUE(console.enumerate_port(HUB_ADDR, 1, 2));

    std::vector<uint8_t> data(70);
    for (size_t i = 0; i < data.size(); i++)
    {
        data[i] = i * 3;
    }
    auto result = console.control(2, 0x21, HID_REQ_CONTROL_SET_REPORT, 0x0300, 0, data.size(), data);
    ASSERT_TRUE(result.ok);
    EXPECT_EQ(device->feature_set, data);
}

TEST_F(PioUsbHubTest, NativePortCallsBypassTheHub)
{
    tusb_control_request_t request = {};
    // No port current: tinyusb's own device stack
    EXPECT_TRUE(tud_control_xfer(TUD_OPT_RHPORT, &request, nullptr, 0));
    EXPECT_EQ(fake_native::control_xfer_calls, 1);
    // A hub port with nothing on it refuses, and never reaches the native port
    {
        UsbPortScope scope(3);
        EXPECT_FALSE(tud_control_xfer(TUD_OPT_RHPORT, &request, nullptr, 0));
        EXPECT_FALSE(tud_mounted());
    }
    EXPECT_EQ(fake_native::control_xfer_calls, 1);
    EXPECT_EQ(usb_port::current(), usb_port::NATIVE);
}

TEST_F(PioUsbHubTest, AnIdenticalDeviceTakesOverInPlace)
{
    auto old_device = std::make_shared<TestDevice>(0x0200);
    load({old_device});
    console.enumerate_hub(HUB_ADDR);
    ASSERT_TRUE(console.enumerate_port(HUB_ADDR, 1, 2));
    console.interrupt_in(HUB_ADDR, 0x81);
    console.clear_port_feature(HUB_ADDR, 1, 16);

    // A config reload makes a new instance that looks the same to the console
    auto new_device = std::make_shared<TestDevice>(0x0200);
    load({new_device});
    auto [status, change] = console.port_status(HUB_ADDR, 1);
    EXPECT_TRUE(status & PORT_STAT_ENABLE);
    EXPECT_EQ(change, 0);
    EXPECT_EQ(fake_mdev::slot_for_address(2), 1);
    // Still configured, with the new instance's endpoints open
    EXPECT_EQ(new_device->opened, 1);
    ASSERT_TRUE(send_from(1, *new_device, 7));
    EXPECT_EQ(*console.interrupt_in(2, 0x81), std::vector<uint8_t>(8, 7));
    EXPECT_EQ(new_device->in_completions, 1);
    EXPECT_EQ(old_device->in_completions, 0);
}

TEST_F(PioUsbHubTest, ADifferentDeviceIsUnpluggedAndPluggedBackIn)
{
    auto old_device = std::make_shared<TestDevice>(0x0200);
    load({old_device});
    console.enumerate_hub(HUB_ADDR);
    ASSERT_TRUE(console.enumerate_port(HUB_ADDR, 1, 2));
    console.interrupt_in(HUB_ADDR, 0x81);
    console.clear_port_feature(HUB_ADDR, 1, 16);

    auto new_device = std::make_shared<TestDevice>(0x0210);
    load({new_device});
    auto [status, change] = console.port_status(HUB_ADDR, 1);
    EXPECT_EQ(status & PORT_STAT_CONNECTION, 0);
    EXPECT_EQ(change, C_PORT_CONNECTION);
    EXPECT_EQ(fake_mdev::slot_for_address(2), -1);

    console.clear_port_feature(HUB_ADDR, 1, 16);
    fake_clock::advance(150);
    console.run();
    std::tie(status, change) = console.port_status(HUB_ADDR, 1);
    EXPECT_TRUE(status & PORT_STAT_CONNECTION);
    EXPECT_EQ(change, C_PORT_CONNECTION);
    ASSERT_TRUE(console.enumerate_port(HUB_ADDR, 1, 3));
    auto desc = console.get_descriptor(3, TUSB_DESC_DEVICE, 0, 18);
    EXPECT_EQ(desc.data[10] | (desc.data[11] << 8), 0x0210);
}

TEST_F(PioUsbHubTest, PortsNoProfileClaimsAreEmptied)
{
    auto first = std::make_shared<TestDevice>(0x0200);
    auto second = std::make_shared<TestDevice>(0x0210);
    load({first, second});
    console.enumerate_hub(HUB_ADDR);
    ASSERT_TRUE(console.enumerate_port(HUB_ADDR, 2, 3));
    console.clear_port_feature(HUB_ADDR, 2, 16);

    load({first});
    EXPECT_EQ(hub().port_of(second.get()), usb_port::NATIVE);
    EXPECT_EQ(hub().port_of(first.get()), 1);
    auto [status, change] = console.port_status(HUB_ADDR, 2);
    EXPECT_EQ(status & PORT_STAT_CONNECTION, 0);
    EXPECT_EQ(change, C_PORT_CONNECTION);
}

TEST_F(PioUsbHubTest, TheOthersStayPutWhenOneGoes)
{
    auto first = std::make_shared<TestDevice>(0x0200);
    auto second = std::make_shared<TestDevice>(0x0210);
    auto third = std::make_shared<TestDevice>(0x0220);
    EXPECT_EQ(load_keyed({{10, first}, {20, second}, {30, third}}), (std::vector<uint8_t>{1, 2, 3}));
    console.enumerate_hub(HUB_ADDR);
    ASSERT_TRUE(console.enumerate_port(HUB_ADDR, 2, 3));
    ASSERT_TRUE(console.enumerate_port(HUB_ADDR, 3, 4));
    console.clear_port_feature(HUB_ADDR, 2, 16);
    console.clear_port_feature(HUB_ADDR, 3, 16);

    // The first goes, and a reload rebuilds the others the same
    auto second_again = std::make_shared<TestDevice>(0x0210);
    auto third_again = std::make_shared<TestDevice>(0x0220);
    EXPECT_EQ(load_keyed({{20, second_again}, {30, third_again}}), (std::vector<uint8_t>{2, 3}));
    for (uint8_t port : {2, 3})
    {
        auto [status, change] = console.port_status(HUB_ADDR, port);
        EXPECT_TRUE(status & PORT_STAT_ENABLE);
        EXPECT_EQ(change, 0);
    }
    EXPECT_EQ(fake_mdev::slot_for_address(3), 2);
    EXPECT_EQ(fake_mdev::slot_for_address(4), 3);
    EXPECT_EQ(hub().port_of(first.get()), usb_port::NATIVE);

    // A new one takes an empty port rather than one in use
    auto fourth = std::make_shared<TestDevice>(0x0230);
    EXPECT_EQ(load_keyed({{40, fourth}, {20, second_again}, {30, third_again}}), (std::vector<uint8_t>{1, 2, 3}));
}

TEST_F(PioUsbHubTest, ABusResetStartsTheHubOver)
{
    auto device = std::make_shared<TestDevice>(0x0200);
    load({device});
    console.enumerate_hub(HUB_ADDR);
    ASSERT_TRUE(console.enumerate_port(HUB_ADDR, 1, 2));

    fake_mdev::push_bus_reset();
    console.run();
    EXPECT_EQ(fake_mdev::slot_for_address(0), 0);
    EXPECT_EQ(fake_mdev::slot_for_address(2), -1);
    {
        UsbPortScope scope(1);
        EXPECT_FALSE(tud_mounted());
    }
    // The device is still there, and shows up again once the new hub's ports are powered
    console.enumerate_hub(HUB_ADDR);
    EXPECT_EQ(console.port_status(HUB_ADDR, 1).first, PORT_STAT_CONNECTION | PORT_STAT_POWER);
    EXPECT_EQ(hub().port_of(device.get()), 1);
}

TEST_F(PioUsbHubTest, DevicesSuspendWhenTheFramesStop)
{
    auto device = std::make_shared<TestDevice>(0x0200);
    load({device});
    console.enumerate_hub(HUB_ADDR);
    ASSERT_TRUE(console.enumerate_port(HUB_ADDR, 1, 2));

    fake_mdev::add_frames(1);
    console.run();
    {
        UsbPortScope scope(1);
        EXPECT_FALSE(tud_suspended());
        EXPECT_TRUE(tud_ready());
    }
    fake_clock::advance_idle(10);
    console.run();
    EXPECT_TRUE(hub().port_suspended(1));
    {
        UsbPortScope scope(1);
        EXPECT_TRUE(tud_suspended());
        EXPECT_FALSE(device->send(1));
    }
    fake_mdev::add_frames(1);
    console.run();
    EXPECT_FALSE(hub().port_suspended(1));
}
