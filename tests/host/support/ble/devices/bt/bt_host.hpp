#pragma once
// Fake base class: the parts of BluetoothHostInterface that the hosts under test use
#include <stdint.h>
#include <string.h>
#include "config.pb.h"
#include "enums.pb.h"
class ToyPortalLink;
class BluetoothHostInterface
{
public:
    BluetoothHostInterface(uint16_t) {}
    virtual ~BluetoothHostInterface() = default;
    virtual void handle_report(const uint8_t *data, uint16_t len) = 0;
    virtual void update(bool, bool) {}
    virtual bool tick_digital(proto_Output &type) = 0;
    virtual uint16_t tick_analog(proto_Output &type) = 0;
    virtual BtControllerType controller_type() const = 0;
    virtual ToyPortalLink *toy_portal() { return nullptr; }
    SubType m_subtype = SubType_Unknown;
};
