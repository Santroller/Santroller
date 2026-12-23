#include "config/config_storage.hpp"

#include "CRC32.h"
#include "config/FlashPROM.h"
#include "config.pb.h"
#include "tusb.h"
#include <algorithm>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <pb_decode.h>

namespace
{
struct __attribute__((packed)) ConfigFooter
{
    uint32_t dataSize;
    uint32_t dataCrc;
    uint32_t mainSize;
    uint32_t auxSize;
    uint32_t magic;
    uint32_t currentProfile;
};

constexpr uint32_t FOOTER_MAGIC = 0xd2f1e365;
// The most data that fits in front of the footer
constexpr uint32_t MAX_DATA_SIZE = EEPROM_SIZE_BYTES - sizeof(ConfigFooter);

// Sizes come from the config tool or from flash, so they're added in 64 bits where they can't wrap
bool sizes_fit(uint32_t data_size, uint32_t main_size, uint32_t aux_size)
{
    return data_size <= MAX_DATA_SIZE && uint64_t(main_size) + aux_size <= data_size;
}

const ConfigFooter *footer_at(const uint8_t *end)
{
    return reinterpret_cast<const ConfigFooter *>(end - sizeof(ConfigFooter));
}

bool read_image(const uint8_t *end, ConfigImage &image)
{
    const ConfigFooter *footer = footer_at(end);
    if (footer->magic != FOOTER_MAGIC ||
        !sizes_fit(footer->dataSize, footer->mainSize, footer->auxSize) ||
        CRC32::calculate(end - sizeof(ConfigFooter) - footer->dataSize, footer->dataSize) != footer->dataCrc)
    {
        return false;
    }

    image.data = end - sizeof(ConfigFooter) - footer->dataSize;
    image.data_size = footer->dataSize;
    image.main_size = footer->mainSize;
    image.aux_size = footer->auxSize;
    image.current_profile = footer->currentProfile;
    return true;
}
}

bool ConfigStorage::read_flash(ConfigImage &image, bool cached) const
{
    const uint8_t *start = cached
                               ? reinterpret_cast<const uint8_t *>(EEPROM.writeCache)
                               : reinterpret_cast<const uint8_t *>(EEPROM_ADDRESS_START);
    return read_image(start + EEPROM_SIZE_BYTES, image);
}

// The tool checks the CRC of the whole stream itself, so only the footer is checked here. Running
// the CRC over the whole config for every 63 byte chunk took ~5ms a chunk on a 14KB config
uint32_t ConfigStorage::read_chunk(uint8_t *buffer, uint32_t start, uint32_t max_size, bool cached) const
{
    const uint8_t *area = cached
                              ? reinterpret_cast<const uint8_t *>(EEPROM.writeCache)
                              : reinterpret_cast<const uint8_t *>(EEPROM_ADDRESS_START);
    const uint8_t *end = area + EEPROM_SIZE_BYTES;
    const ConfigFooter *footer = footer_at(end);
    if (footer->magic != FOOTER_MAGIC || !sizes_fit(footer->dataSize, footer->mainSize, footer->auxSize))
    {
        return 0;
    }
    if (start >= footer->dataSize)
    {
        return 0;
    }
    const uint32_t remaining = footer->dataSize - start;
    const uint32_t size = remaining > max_size ? max_size : remaining;
    memcpy(buffer, end - sizeof(ConfigFooter) - footer->dataSize + start, size);
    return size;
}

bool ConfigStorage::adopt_from(const uint8_t *old_area)
{
    const uint8_t *area = reinterpret_cast<const uint8_t *>(EEPROM_ADDRESS_START);
    // On a chip only as big as this layout, the old area wraps around onto this one
    if (old_area == area)
    {
        return false;
    }
    // Anything with a footer here was written for this layout, even a config that fails its CRC
    if (footer_at(area + EEPROM_SIZE_BYTES)->magic == FOOTER_MAGIC)
    {
        return false;
    }
    ConfigImage image;
    if (!read_image(old_area + EEPROM_SIZE_BYTES, image))
    {
        return false;
    }
    memcpy(EEPROM.writeCache, old_area, EEPROM_SIZE_BYTES);
    EEPROM.commit_now();
    return true;
}

bool ConfigStorage::initialize_empty()
{
    ConfigFooter *footer = reinterpret_cast<ConfigFooter *>(
        EEPROM.writeCache + EEPROM_SIZE_BYTES - sizeof(ConfigFooter));
    footer->dataSize = 0;
    footer->mainSize = 0;
    footer->auxSize = 0;
    footer->dataCrc = CRC32::calculate(EEPROM.writeCache, 0);
    footer->magic = FOOTER_MAGIC;
    footer->currentProfile = 0;
    // Don't commit: a config that failed to load may still be perfectly good data (eg one written by
    // newer firmware), and committing this would replace it with nothing on the first boot
    m_preserve_flash = true;
    return true;
}

ConfigMetadata ConfigStorage::read_metadata(bool cached) const
{
    const uint8_t *start = cached
                               ? reinterpret_cast<const uint8_t *>(EEPROM.writeCache)
                               : reinterpret_cast<const uint8_t *>(EEPROM_ADDRESS_START);
    const ConfigFooter *footer = footer_at(start + EEPROM_SIZE_BYTES);
    // Flash that never had a config (or lost it) has no footer, so don't hand the tool garbage sizes to
    // read. (Only the footer itself is checked: mid upload the footer is in place before its data)
    if (footer->magic != FOOTER_MAGIC || !sizes_fit(footer->dataSize, footer->mainSize, footer->auxSize))
    {
        return {0, CRC32::calculate(start, 0), 0, 0, footer->magic, 0};
    }
    return {
        footer->dataSize,
        footer->dataCrc,
        footer->mainSize,
        footer->auxSize,
        footer->magic,
        footer->currentProfile};
}

bool ConfigStorage::write_info(const uint8_t *buffer, uint16_t bufsize)
{
    ConfigFooter *footer = reinterpret_cast<ConfigFooter *>(
        EEPROM.writeCache + EEPROM_SIZE_BYTES - sizeof(ConfigFooter));
    proto_ConfigInfo info proto_ConfigInfo_init_zero;
    pb_istream_t inputStream = pb_istream_from_buffer(buffer, bufsize);
    if (!pb_decode_delimited(&inputStream, proto_ConfigInfo_fields, &info))
    {
        return false;
    }
    // Leave the stored config alone unless the new one fits, adds up and is really a config
    if (info.dataSize < 0 || info.mainSize < 0 || info.auxSize < 0 ||
        uint32_t(info.magic) != FOOTER_MAGIC ||
        !sizes_fit(info.dataSize, info.mainSize, info.auxSize) ||
        uint64_t(info.mainSize) + uint64_t(info.auxSize) != uint64_t(info.dataSize))
    {
        return false;
    }
    // A commit still waiting would otherwise fire partway through the upload, writing the new footer over
    // the old data and leaving flash unreadable if the upload is never saved (eg bluetooth dropping out).
    // The cache is still a valid image until the footer below changes, so save it now
    if (!m_upload_active)
    {
        EEPROM.flush();
    }
    // Restarting an upload still replaces the config from before the first attempt
    if (!m_have_previous_footer)
    {
        static_assert(sizeof(m_previous_footer) == sizeof(ConfigFooter));
        memcpy(m_previous_footer, footer, sizeof(ConfigFooter));
        m_have_previous_footer = true;
    }
    footer->dataCrc = info.dataCrc;
    footer->dataSize = info.dataSize;
    footer->magic = info.magic;
    footer->mainSize = info.mainSize;
    footer->auxSize = info.auxSize;
    m_upload_active = info.dataSize != 0;
    if (!m_upload_active)
    {
        // An empty config is complete as soon as it's written, there's nothing to wait for
        m_have_previous_footer = false;
    }
    return true;
}

void ConfigStorage::commit_after_write()
{
    m_should_commit = true;
}

ConfigStorage::WriteResult ConfigStorage::write_chunk(const uint8_t *buffer, uint16_t bufsize,
                                                      uint32_t start)
{
    const ConfigFooter &footer = *reinterpret_cast<const ConfigFooter *>(
        EEPROM.writeCache + EEPROM_SIZE_BYTES - sizeof(ConfigFooter));
    // Only chunks of an upload write_info accepted, and only inside the size it declared
    if (!m_upload_active || start >= footer.dataSize)
    {
        return WriteResult::Invalid;
    }
    const uint32_t length = std::min<uint32_t>(bufsize, footer.dataSize - start);
    memcpy(EEPROM.writeCache + start, buffer, length);
    if (start + length < footer.dataSize)
    {
        return WriteResult::InProgress;
    }
    m_upload_active = false;
    if (CRC32::calculate(EEPROM.writeCache, footer.dataSize) != footer.dataCrc)
    {
        return WriteResult::Invalid;
    }
    memmove(EEPROM.writeCache + EEPROM_SIZE_BYTES - sizeof(ConfigFooter) - footer.dataSize,
            EEPROM.writeCache, footer.dataSize);
    memset(EEPROM.writeCache, 0, EEPROM_SIZE_BYTES - sizeof(ConfigFooter) - footer.dataSize);
    m_have_previous_footer = false;
    // The tool has written a real config, flash can follow the cache again
    m_preserve_flash = false;
    return WriteResult::Done;
}

void ConfigStorage::abort_write()
{
    m_upload_active = false;
    if (!m_have_previous_footer)
    {
        return;
    }
    m_have_previous_footer = false;
    ConfigFooter *footer = reinterpret_cast<ConfigFooter *>(
        EEPROM.writeCache + EEPROM_SIZE_BYTES - sizeof(ConfigFooter));
    memcpy(footer, m_previous_footer, sizeof(ConfigFooter));
    // The upload is staged at the front of the cache and the old config sits against the footer, so the
    // old one is intact unless the upload reached it. If it did, fall back to what's in flash.
    ConfigImage image;
    if (!read_flash(image, true))
    {
        EEPROM.start();
        return;
    }
    memset(EEPROM.writeCache, 0, MAX_DATA_SIZE - image.data_size);
}

void ConfigStorage::save(AuxiliaryWriter writer, void *context)
{
    if (m_upload_active)
    {
        printf("cfg save fail: upload in progress\r\n");
        return;
    }
    m_preserve_flash = false;
    if (writer)
    {
        // If aux can't be encoded, still save the valid cached config the user asked to keep.
        if (!update_auxiliary(writer, context, false))
        {
            printf("pairings write fail, saving cached cfg\r\n");
        }
    }
    EEPROM.commit_now();
}

bool ConfigStorage::update_auxiliary(AuxiliaryWriter writer, void *context, bool commit) const
{
    // Only re-sign a config that is valid as it stands, never a half finished or failed upload
    ConfigImage image;
    if (m_upload_active || !writer || !read_flash(image, true))
    {
        return false;
    }
    ConfigFooter *footer = reinterpret_cast<ConfigFooter *>(
        EEPROM.writeCache + EEPROM_SIZE_BYTES - sizeof(ConfigFooter));
    const uint32_t free_size = MAX_DATA_SIZE - image.data_size;
    const uint32_t main_size = image.main_size;

    // Build the new aux block in the free space in front of the data, so the stored config is untouched
    // if the writer fails
    uint32_t aux_size = 0;
    if (!writer(EEPROM.writeCache, free_size, aux_size, context) || aux_size > free_size)
    {
        memset(EEPROM.writeCache, 0, free_size);
        return false;
    }

    // [aux][free][main][old aux] -> [aux][main] -> [main][aux], then back against the footer
    memmove(EEPROM.writeCache + aux_size, EEPROM.writeCache + free_size, main_size);
    std::rotate(EEPROM.writeCache, EEPROM.writeCache + aux_size, EEPROM.writeCache + aux_size + main_size);

    footer->auxSize = aux_size;
    footer->dataSize = main_size + aux_size;
    footer->dataCrc = CRC32::calculate(EEPROM.writeCache, footer->dataSize);
    memmove(EEPROM.writeCache + EEPROM_SIZE_BYTES - sizeof(ConfigFooter) - footer->dataSize,
            EEPROM.writeCache, footer->dataSize);
    memset(EEPROM.writeCache, 0, EEPROM_SIZE_BYTES - sizeof(ConfigFooter) - footer->dataSize);
    // Pairings changing on an empty fallback config mustn't write it over the config flash still has
    if (commit && !m_preserve_flash)
    {
        // Committing the cache would also save an upload nobody saved. Then only the aux block goes,
        // onto the config flash has
        ConfigImage saved;
        const bool cache_is_saved = read_flash(saved, false) && saved.main_size == main_size &&
                                    memcmp(saved.data, EEPROM.writeCache + EEPROM_SIZE_BYTES - sizeof(ConfigFooter) - footer->dataSize,
                                           main_size) == 0;
        if (cache_is_saved)
        {
            EEPROM.commit();
        }
        else
        {
            EEPROM.commit(&ConfigStorage::commit_auxiliary, const_cast<ConfigStorage *>(this));
        }
    }
    return true;
}

void ConfigStorage::commit_auxiliary() const
{
    // Nothing is saved to put the aux block onto, it's saved along with the config when that is
    ConfigImage saved;
    ConfigImage cached;
    if (m_upload_active || !read_flash(saved, false) || !read_flash(cached, true))
    {
        return;
    }
    const uint32_t data_size = saved.main_size + cached.aux_size;
    if (data_size > MAX_DATA_SIZE)
    {
        return;
    }
    // Data sits against the footer, so only the sectors from wherever the old or new data starts to the
    // end change. The main config is read out of flash as it's rewritten, so they go one at a time in the
    // order that never erases a sector before the bytes moving out of it are read: the main config only
    // shifts by the change in aux size, towards the start when the data grows and away from it when it
    // shrinks, so the sectors go from the start when it grows and from the end when it shrinks
    const uint32_t used = std::max(saved.data_size, data_size) + sizeof(ConfigFooter);
    const uint32_t sectors = (used + FLASH_SECTOR_SIZE - 1) / FLASH_SECTOR_SIZE;
    const uint32_t old_main_at = EEPROM_SIZE_BYTES - sizeof(ConfigFooter) - saved.data_size;
    const uint32_t main_at = EEPROM_SIZE_BYTES - sizeof(ConfigFooter) - data_size;
    const uint32_t aux_at = main_at + saved.main_size;
    const uint32_t footer_at_offset = EEPROM_SIZE_BYTES - sizeof(ConfigFooter);
    const uint8_t *flash = reinterpret_cast<const uint8_t *>(EEPROM_ADDRESS_START);

    ConfigFooter footer = *footer_at(flash + EEPROM_SIZE_BYTES);
    footer.dataSize = data_size;
    footer.mainSize = saved.main_size;
    footer.auxSize = cached.aux_size;
    // The CRC covers main then aux, which are in two places until they're written
    CRC32 crc;
    crc.update(saved.data, saved.main_size);
    crc.update(cached.data + cached.main_size, cached.aux_size);
    footer.dataCrc = crc.finalize();

    // The cache's free space in front of its data is zeros nothing reads, so a sector is built there when it
    // fits rather than taking a sector of heap
    const uint32_t cache_free = MAX_DATA_SIZE - cached.data_size;
    uint8_t *sector = cache_free >= FLASH_SECTOR_SIZE ? EEPROM.writeCache
                                                      : static_cast<uint8_t *>(malloc(FLASH_SECTOR_SIZE));
    if (!sector)
    {
        printf("aux cfg save fail: no mem\r\n");
        return;
    }
    // Copies the part of [from, from + len) in the area that falls in the sector at sector_at
    auto place = [&](uint32_t sector_at, uint32_t from, const uint8_t *src, uint32_t len) {
        const uint32_t lo = std::max(from, sector_at);
        const uint32_t hi = std::min(from + len, sector_at + FLASH_SECTOR_SIZE);
        if (lo < hi)
        {
            memcpy(sector + (lo - sector_at), src + (lo - from), hi - lo);
        }
    };
    const bool grows = data_size > saved.data_size;
    for (uint32_t i = 0; i < sectors; i++)
    {
        const uint32_t n = grows ? sectors - 1 - i : i;
        const uint32_t sector_at = EEPROM_SIZE_BYTES - (n + 1) * FLASH_SECTOR_SIZE;
        memset(sector, 0, FLASH_SECTOR_SIZE);
        place(sector_at, main_at, flash + old_main_at, saved.main_size);
        place(sector_at, aux_at, cached.data + cached.main_size, cached.aux_size);
        place(sector_at, footer_at_offset, reinterpret_cast<const uint8_t *>(&footer), sizeof(footer));
        FlashPROM::write_range(sector_at, sector, FLASH_SECTOR_SIZE);
    }
    if (sector == EEPROM.writeCache)
    {
        memset(sector, 0, FLASH_SECTOR_SIZE);
    }
    else
    {
        free(sector);
    }
}
