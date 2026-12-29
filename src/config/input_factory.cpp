#include "config/input_factory.hpp"
#include "profiles/profile.hpp"
#include "input/wii.hpp"
#include "input/matrix.hpp"
#include "input/vtechexpander.hpp"
#include "input/crkd.hpp"
#include "input/crkd_drum.hpp"
#include "input/gpio.hpp"
#include "input/ads1115.hpp"
#include "input/multiplexer.hpp"
#include "input/accelerometer.hpp"
#include "input/gh5.hpp"
#include "input/crazy_guitar_neck.hpp"
#include "input/djh_platter.hpp"
#include "input/fixed.hpp"
#include "input/ps2.hpp"
#include "input/snes.hpp"
#include "input/joybus.hpp"
#include "input/mpr121.hpp"
#include "input/midi.hpp"
#include "input/protar_neck.hpp"
#include "input/usb.hpp"
#include "input/bt.hpp"
#include "input/encoder.hpp"
#include "input/switch_network.hpp"
#include "input/infinium_fader.hpp"
#include "input/secondary_pico.hpp"
#include "devices/encoder.hpp"
#include "devices/drum_kit.hpp"
#include "devices/single_input.hpp"
#include "devices/infinium_fader.hpp"
#include "devices/secondary_pico.hpp"

// What an input's device id leads to. Kept out of create_device_input, which is compiled once per type of input
struct InputDeviceSource
{
    // Only set if it's valid
    std::shared_ptr<Device> device;
    // The secondary pico the device runs on, if it does
    std::shared_ptr<SecondaryPicoDevice> peripheral;
    // The device isn't loaded, eg its gate is closed. Not every input copes without one that always
    // exists once it's configured, so an input on one of those reads as released instead
    bool released = false;
};

static InputDeviceSource find_device_source(const Profile &profile, DeviceSlotKind kind, uint32_t device_id)
{
    InputDeviceSource source;
    source.device = profile.find_input_device(kind, device_id);
    if (source.device)
    {
        if (!source.device->valid())
        {
            source.device = nullptr;
        }
        return source;
    }
    for (const auto &it : profile.devices)
    {
        if (it.second && it.second->owns_sub_device(device_id))
        {
            source.peripheral = std::static_pointer_cast<SecondaryPicoDevice>(it.second);
            return source;
        }
    }
    source.released = kind == DeviceSlotKind::None;
    return source;
}

// A device running on a secondary pico: it reads the input there and sends back its state
static std::unique_ptr<Input> forward_input(const proto_Input &proto_input, InputDeviceSource &source, std::unique_ptr<Input> input)
{
    if (!source.peripheral)
    {
        return input;
    }
    return std::make_unique<SecondaryPicoForwardedInput>(proto_input, std::move(source.peripheral), std::move(input));
}

template <typename InputType, typename DeviceType, typename ConfigType>
static std::unique_ptr<Input> create_device_input(const proto_Input &proto_input, const std::shared_ptr<Profile> &profile, uint32_t device_id, const ConfigType &config)
{
    auto source = find_device_source(*profile, DeviceType::SLOT_KIND, device_id);
    if (source.released)
    {
        return std::make_unique<FixedInput>(proto_FixedInput{0});
    }
    return forward_input(proto_input, source, std::make_unique<InputType>(config, std::static_pointer_cast<DeviceType>(std::move(source.device)), profile.get()));
}

template <typename InputType, typename ConfigType>
static std::unique_ptr<Input> create_simple_input(const ConfigType &config)
{
    return std::make_unique<InputType>(config);
}

// An input a device holds. Missing reads as never pressed, and so does one that is itself on a device holding
// an input, which could otherwise go round in circles.
static std::unique_ptr<Input> create_held_input(const proto_Input *held, std::shared_ptr<Profile> profile)
{
    std::unique_ptr<Input> input;
    if (held && held->which_input != proto_Input_drumKit_tag && held->which_input != proto_Input_singleInput_tag)
    {
        input = InputFactory::create_input(*held, profile);
    }
    return input ? std::move(input) : std::make_unique<FixedInput>(proto_FixedInput{0});
}

std::unique_ptr<Input> InputFactory::create_input(
    const proto_Input &proto_input,
    std::shared_ptr<Profile> profile)
{
    switch (proto_input.which_input)
    {
    case proto_Input_wiiAxis_tag:
        return create_device_input<WiiAxisInput, WiiDevice>(proto_input, profile, proto_input.input.wiiAxis.deviceid, proto_input.input.wiiAxis);

    case proto_Input_matrix_tag:
        return create_device_input<MatrixInput, MatrixDevice>(proto_input, profile, proto_input.input.matrix.deviceid, proto_input.input.matrix);

    case proto_Input_switchNetwork_tag:
        return create_device_input<SwitchNetworkInput, SwitchNetworkDevice>(proto_input, profile, proto_input.input.switchNetwork.deviceid, proto_input.input.switchNetwork);

    case proto_Input_wiiButton_tag:
        return create_device_input<WiiButtonInput, WiiDevice>(proto_input, profile, proto_input.input.wiiButton.deviceid, proto_input.input.wiiButton);

    case proto_Input_vtechExpander_tag:
        return create_device_input<VTechExpanderInput, VTechGuitarIOExpanderDevice>(proto_input, profile, proto_input.input.vtechExpander.deviceid, proto_input.input.vtechExpander);

    case proto_Input_crkd_tag:
        return create_device_input<CrkdButtonInput, CrkdDevice>(proto_input, profile, proto_input.input.crkd.deviceid, proto_input.input.crkd);

    case proto_Input_crkdDrum_tag:
        return create_device_input<CrkdDrumInput, CrkdDrumDevice>(proto_input, profile, proto_input.input.crkdDrum.deviceid, proto_input.input.crkdDrum);

    case proto_Input_infiniumFader_tag:
        return create_device_input<InfiniumFaderInput, InfiniumFaderDevice>(proto_input, profile, proto_input.input.infiniumFader.deviceid, proto_input.input.infiniumFader);

    case proto_Input_peripheral_tag:
        return create_device_input<PeripheralInput, SecondaryPicoDevice>(proto_input, profile, proto_input.input.peripheral.deviceid, proto_input.input.peripheral);

    case proto_Input_gpio_tag:
        return create_simple_input<GPIOInput>(proto_input.input.gpio);

    case proto_Input_ads1115_tag:
        return create_device_input<ADS1115Input, ADS1115Device>(proto_input, profile, proto_input.input.ads1115.deviceid, proto_input.input.ads1115);

    case proto_Input_multiplexer_tag:
        return create_device_input<MultiplexerInput, MultiplexerDevice>(proto_input, profile, proto_input.input.multiplexer.deviceid, proto_input.input.multiplexer);

    case proto_Input_accelerometer_tag:
        return create_device_input<AccelerometerInput, AccelerometerDevice>(proto_input, profile, proto_input.input.accelerometer.deviceid, proto_input.input.accelerometer);

    case proto_Input_gh5Neck_tag:
        return create_device_input<Gh5ButtonInput, GH5NeckDevice>(proto_input, profile, proto_input.input.gh5Neck.deviceid, proto_input.input.gh5Neck);

    case proto_Input_djhPlatter_tag:
        return create_device_input<DJHeroPlatterInput, DjHeroTurntableDevice>(proto_input, profile, proto_input.input.djhPlatter.deviceid, proto_input.input.djhPlatter);
    case proto_Input_crazyGuitarNeck_tag:
        return create_device_input<CrazyGuitarNeckButtonInput, CrazyGuitarNeckDevice>(proto_input, profile, proto_input.input.crazyGuitarNeck.deviceid, proto_input.input.crazyGuitarNeck);

    case proto_Input_fixed_tag:
        return create_simple_input<FixedInput>(proto_input.input.fixed);

    case proto_Input_ps2Axis_tag:
        return create_device_input<PS2AxisInput, PS2Device>(proto_input, profile, proto_input.input.ps2Axis.deviceid, proto_input.input.ps2Axis);

    case proto_Input_ps2Button_tag:
        return create_device_input<PS2ButtonInput, PS2Device>(proto_input, profile, proto_input.input.ps2Button.deviceid, proto_input.input.ps2Button);

    case proto_Input_snesAxis_tag:
        return create_device_input<SNESAxisInput, SNESDevice>(proto_input, profile, proto_input.input.snesAxis.deviceid, proto_input.input.snesAxis);

    case proto_Input_snesButton_tag:
        return create_device_input<SNESButtonInput, SNESDevice>(proto_input, profile, proto_input.input.snesButton.deviceid, proto_input.input.snesButton);

    case proto_Input_joybusAxis_tag:
        return create_device_input<JoybusAxisInput, JoybusDevice>(proto_input, profile, proto_input.input.joybusAxis.deviceid, proto_input.input.joybusAxis);

    case proto_Input_joybusButton_tag:
        return create_device_input<JoybusButtonInput, JoybusDevice>(proto_input, profile, proto_input.input.joybusButton.deviceid, proto_input.input.joybusButton);

    case proto_Input_mpr121_tag:
        return create_device_input<MPR121Input, MPR121Device>(proto_input, profile, proto_input.input.mpr121.deviceid, proto_input.input.mpr121);

    case proto_Input_midi_tag: {
        auto source_kind = midi_input_slot_kind(proto_input.input.midi);

        switch (proto_input.input.midi.which_input)
        {
        case proto_MidiInput_midiNote_tag:
            return create_midi_input<MidiNoteInput, MidiDevice>(profile, source_kind, proto_input.input.midi);
        case proto_MidiInput_midiControlChange_tag:
            return create_midi_input<MidiControlChangeInput, MidiDevice>(profile, source_kind, proto_input.input.midi);
        case proto_MidiInput_midiPitchBend_tag:
            return create_midi_input<MidiPitchBendInput, MidiDevice>(profile, source_kind, proto_input.input.midi);
        case proto_MidiInput_midiProGuitarButton_tag:
            return create_midi_input<MidiProGuitarButtonInput, MidiDevice>(profile, source_kind, proto_input.input.midi);
        case proto_MidiInput_midiProGuitarAxis_tag:
            return create_midi_input<MidiProGuitarAxisInput, MidiDevice>(profile, source_kind, proto_input.input.midi);
        case proto_MidiInput_midiPassthrough_tag:
            return create_midi_input<MidiPassthroughInput, MidiDevice>(profile, source_kind, proto_input.input.midi);
        }
        return nullptr;
    }

    case proto_Input_protarNeckButton_tag:
        return create_device_input<ProtarNeckButtonInput, ProtarNeckDevice>(proto_input, profile, proto_input.input.protarNeckButton.deviceid, proto_input.input.protarNeckButton);

    case proto_Input_protarNeckAxis_tag:
        return create_device_input<ProtarNeckAxisInput, ProtarNeckDevice>(proto_input, profile, proto_input.input.protarNeckAxis.deviceid, proto_input.input.protarNeckAxis);

    case proto_Input_mouseAxis_tag:
        return create_device_input<MouseAxisInput, UsbHostInterface>(proto_input, profile, proto_input.input.mouseAxis.deviceid, proto_input.input.mouseAxis);

    case proto_Input_mouseButton_tag:
        return create_device_input<MouseButtonInput, UsbHostInterface>(proto_input, profile, proto_input.input.mouseButton.deviceid, proto_input.input.mouseButton);

    case proto_Input_key_tag:
        return create_device_input<KeyboardKeyInput, UsbHostInterface>(proto_input, profile, proto_input.input.key.deviceid, proto_input.input.key);

    case proto_Input_usbButton_tag:
        return create_device_input<USBButtonInput, UsbHostInterface>(proto_input, profile, proto_input.input.usbButton.deviceid, proto_input.input.usbButton);

    case proto_Input_usbAxis_tag:
        return create_device_input<USBAxisInput, UsbHostInterface>(proto_input, profile, proto_input.input.usbAxis.deviceid, proto_input.input.usbAxis);

    case proto_Input_btButton_tag:
        return create_device_input<BTButtonInput, BluetoothHostInterface>(proto_input, profile, proto_input.input.btButton.deviceid, proto_input.input.btButton);

    case proto_Input_btAxis_tag:
        return create_device_input<BTAxisInput, BluetoothHostInterface>(proto_input, profile, proto_input.input.btAxis.deviceid, proto_input.input.btAxis);

    case proto_Input_encoder_tag:
        return create_device_input<EncoderInput, EncoderDevice>(proto_input, profile, proto_input.input.encoder.deviceid, proto_input.input.encoder);

    // Devices holding an input (a drum kit's pads, a single input) read whatever it is
    case proto_Input_drumKit_tag:
    {
        auto kit = get_device<DrumKitDevice>(profile, proto_input.input.drumKit.deviceid);
        return create_held_input(kit ? kit->pad(proto_input.input.drumKit.pad) : nullptr, profile);
    }

    case proto_Input_singleInput_tag:
    {
        auto device = get_device<SingleInputDevice>(profile, proto_input.input.singleInput.deviceid);
        return create_held_input(device ? device->input() : nullptr, profile);
    }

    // Special inputs (held, cycle, toggle, shortcut, shifted) are handled by callbacks
    case proto_Input_held_tag:
    case proto_Input_cycle_tag:
    case proto_Input_toggle_tag:
    case proto_Input_shortcut_tag:
    case proto_Input_shifted_tag:
    case 0:
        // These are handled specially in config.cpp with callbacks
        return nullptr;

    default:
        return nullptr;
    }
}
