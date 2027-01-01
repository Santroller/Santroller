// mapping_disabled: whether config.cpp's load_mapping skips a mapping
#include <gtest/gtest.h>
#include <pb_encode.h>
#include "config/mapping_disabled.hpp"

namespace
{
struct Encoded
{
    uint8_t bytes[128];
    size_t size = 0;
    pb_istream_t stream() const { return pb_istream_from_buffer(bytes, size); }
};

Encoded encode(bool has_disabled, bool disabled)
{
    proto_Mapping mapping = proto_Mapping_init_default;
    mapping.mapping.which_mapping = proto_Output_gamepadButton_tag;
    mapping.mapping.mapping.gamepadButton = Gamepad_A;
    mapping.input.which_input = proto_Input_gpio_tag;
    mapping.input.input.gpio.pin = 5;
    mapping.has_debounce100us = true;
    mapping.debounce100us = 10;
    mapping.has_disabled = has_disabled;
    mapping.disabled = disabled;
    Encoded out;
    pb_ostream_t stream = pb_ostream_from_buffer(out.bytes, sizeof(out.bytes));
    EXPECT_TRUE(pb_encode(&stream, proto_Mapping_fields, &mapping)) << PB_GET_ERROR(&stream);
    out.size = stream.bytes_written;
    return out;
}
}

TEST(MappingDisabledTest, MappingsAreOnUnlessTurnedOff)
{
    EXPECT_FALSE(mapping_disabled(encode(false, false).stream()));
    EXPECT_FALSE(mapping_disabled(encode(true, false).stream()));
    EXPECT_TRUE(mapping_disabled(encode(true, true).stream()));
}

TEST(MappingDisabledTest, LeavesTheStreamToDecode)
{
    const auto encoded = encode(true, false);
    auto stream = encoded.stream();
    mapping_disabled(stream);
    EXPECT_EQ(stream.bytes_left, encoded.size);
}

TEST(MappingDisabledTest, ACutOffMappingIsLeftForTheDecoderToReport)
{
    auto encoded = encode(true, true);
    encoded.size -= 1;
    EXPECT_FALSE(mapping_disabled(encoded.stream()));
}
