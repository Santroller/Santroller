#pragma once
// Fake: the ids and string indexes the hub and its devices share with the native port
#define USB_VID 0x1209
#define USB_PID 0x2883
enum
{
    STRID_LANGID = 0,
    STRID_MANUFACTURER,
    STRID_PRODUCT,
    STRID_SERIAL,
    STRID_MSFT,
    STRID_COUNT
};
