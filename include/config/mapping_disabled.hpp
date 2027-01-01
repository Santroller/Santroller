#pragma once

#include "input.pb.h"
#include <pb_decode.h>

// Whether a mapping is turned off (Mapping.disabled). Read ahead of decoding the mapping itself, as its
// input comes first and would already have been built by the time the flag is reached. Takes a copy of the
// stream, so the mapping can still be decoded from the original.
inline bool mapping_disabled(pb_istream_t stream)
{
    pb_wire_type_t wire_type;
    uint32_t tag;
    bool eof;
    bool disabled = false;
    while (pb_decode_tag(&stream, &wire_type, &tag, &eof))
    {
        if (tag == proto_Mapping_disabled_tag && wire_type == PB_WT_VARINT)
        {
            if (!pb_decode_bool(&stream, &disabled))
            {
                return false;
            }
        }
        else if (!pb_skip_field(&stream, wire_type))
        {
            return false;
        }
    }
    return disabled;
}
