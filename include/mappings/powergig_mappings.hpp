#pragma once

#include "mappings/base_mapping.hpp"
#include "mappings/rock_band_mappings.hpp"

// The PowerGig guitar is a Rock Band guitar everywhere except its own PS3 report, and even that has the
// buttons in the same places
class PowerGigGuitarButtonMapping : public RockBandGuitarButtonMapping
{
public:
    PowerGigGuitarButtonMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile);
};

class PowerGigGuitarAxisMapping : public RockBandGuitarAxisMapping
{
public:
    PowerGigGuitarAxisMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile);
    void update_ps3(uint8_t *report);
};

// The strings are mapped with the pro guitar fret and velocity outputs, but only the PowerGig PS3 report has somewhere to
// put them. Everything else is a Rock Band guitar report, which the pro guitar layout would corrupt.
class PowerGigGuitarStringMapping : public ProGuitarAxisMapping
{
public:
    PowerGigGuitarStringMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile);
    void update_ps3(uint8_t *report);
    void update_hid(uint8_t *) {}
    void update_xinput(uint8_t *) {}
    void update_ogxbox(uint8_t *) {}
    void update_xboxone(uint8_t *) {}
};

// Likewise, the PowerGig drums are Rock Band drums everywhere except their own PS3 report, where the kick pedals are
// still in the same places
class PowerGigDrumsButtonMapping : public RockBandDrumsButtonMapping
{
public:
    PowerGigDrumsButtonMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile);
};

class PowerGigDrumsAxisMapping : public RockBandDrumsAxisMapping
{
public:
    PowerGigDrumsAxisMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile);
    void update_ps3(uint8_t *report);
};