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

// Likewise, the PowerGig drums are Rock Band drums everywhere except their own PS3 report
class PowerGigDrumsButtonMapping : public RockBandDrumsButtonMapping
{
public:
    PowerGigDrumsButtonMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile);
    void update_ps3(uint8_t *report);
};

class PowerGigDrumsAxisMapping : public RockBandDrumsAxisMapping
{
public:
    PowerGigDrumsAxisMapping(const proto_Mapping &mapping, std::unique_ptr<Input> input, uint16_t id, std::shared_ptr<Profile> profile);
    void update_ps3(uint8_t *report);
};