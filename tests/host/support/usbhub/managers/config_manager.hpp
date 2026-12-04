#pragma once
// Fake: only the configured names
class ConfigManager
{
public:
    static ConfigManager &instance()
    {
        static ConfigManager manager;
        return manager;
    }
    const char *get_device_name() const { return device_name; }
    const char *get_manufacturer_name() const { return manufacturer_name; }
    const char *device_name = nullptr;
    const char *manufacturer_name = nullptr;
};
