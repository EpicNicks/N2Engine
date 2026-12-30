#include "engine/input/Gamepads.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <initializer_list>
#include <string>

#include "engine/input/GamepadSource.hpp"
#include "engine/input/Rumble.hpp"

namespace N2Engine::Input
{
    namespace
    {
        constexpr std::uint16_t Microsoft = 0x045e;
        constexpr std::uint16_t Sony = 0x054c;
        constexpr std::uint16_t Nintendo = 0x057e;

        /// The value of `digits` hex digits at `at`, or nullopt when they are not all there
        std::optional<std::uint32_t> Hex(const std::string_view text, const std::size_t at, const std::size_t digits)
        {
            if (at > text.size() || text.size() - at < digits)
            {
                return std::nullopt;
            }
            std::uint32_t value = 0;
            for (const char c : text.substr(at, digits))
            {
                std::uint32_t digit = 0;
                if (c >= '0' && c <= '9') { digit = static_cast<std::uint32_t>(c - '0'); }
                else if (c >= 'a' && c <= 'f') { digit = static_cast<std::uint32_t>(c - 'a') + 10u; }
                else if (c >= 'A' && c <= 'F') { digit = static_cast<std::uint32_t>(c - 'A') + 10u; }
                else { return std::nullopt; }
                value = value * 16u + digit;
            }
            return value;
        }

        /// Two bytes of a GUID, low byte first
        std::optional<std::uint16_t> LittleEndian16(const std::string_view guid, const std::size_t at)
        {
            const auto bytes = Hex(guid, at, 4);
            if (!bytes)
            {
                return std::nullopt;
            }
            return static_cast<std::uint16_t>(((*bytes & 0xffu) << 8u) | (*bytes >> 8u));
        }

        std::string Lower(const std::string_view text)
        {
            std::string lower(text);
            std::ranges::transform(lower, lower.begin(),
                                   [](const unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return lower;
        }

        bool ContainsAny(const std::string_view text, const std::initializer_list<std::string_view> words)
        {
            return std::ranges::any_of(words, [text](const std::string_view word)
            {
                return text.find(word) != std::string_view::npos;
            });
        }
    }

    std::string_view GamepadTypeName(const GamepadType type)
    {
        switch (type)
        {
        case GamepadType::Xbox: return "xbox";
        case GamepadType::PlayStation: return "playstation";
        case GamepadType::Switch: return "switch";
        case GamepadType::Unknown: break;
        }
        return "unknown";
    }

    GamepadIdentity GamepadIdentityFromGuid(const std::string_view guid)
    {
        GamepadIdentity identity;
        if (guid.size() != 32)
        {
            return identity;
        }
        // GLFW's GUID for an XInput controller is the word "xinput" and its subtype
        if (guid.starts_with("78696e707574"))
        {
            identity.xinput = true;
            return identity;
        }
        // bus, 0, vendor, 0, product, 0, version, 0 (16 bits each, low byte first). The zeroes tell it from a GUID that
        // holds the device's name instead (a Bluetooth device with no USB ids).
        const auto vendor = LittleEndian16(guid, 8);
        const auto product = LittleEndian16(guid, 16);
        if (vendor && product && guid.substr(12, 4) == "0000" && guid.substr(20, 4) == "0000")
        {
            identity.vendor = *vendor;
            identity.product = *product;
        }
        return identity;
    }

    GamepadIdentity GamepadIdentityFromName(const std::string_view name)
    {
        constexpr std::string_view VendorTag = "Vendor: ";
        constexpr std::string_view ProductTag = "Product: ";
        std::optional<std::uint32_t> vendor;
        std::optional<std::uint32_t> product;
        const auto vendorAt = name.find(VendorTag);
        const auto productAt = name.find(ProductTag);
        if (vendorAt != std::string_view::npos && productAt != std::string_view::npos)
        {
            vendor = Hex(name, vendorAt + VendorTag.size(), 4);
            product = Hex(name, productAt + ProductTag.size(), 4);
        }
        else if (name.size() >= 10 && name[4] == '-' && name[9] == '-')
        {
            vendor = Hex(name, 0, 4);
            product = Hex(name, 5, 4);
        }
        GamepadIdentity identity;
        if (vendor && product)
        {
            identity.vendor = static_cast<std::uint16_t>(*vendor);
            identity.product = static_cast<std::uint16_t>(*product);
        }
        return identity;
    }

    GamepadType GamepadTypeOf(const GamepadIdentity &identity, const std::string_view name)
    {
        if (identity.type != GamepadType::Unknown)
        {
            return identity.type;
        }
        if (identity.xinput || identity.vendor == Microsoft)
        {
            return GamepadType::Xbox;
        }
        if (identity.vendor == Sony)
        {
            return GamepadType::PlayStation;
        }
        if (identity.vendor == Nintendo)
        {
            return GamepadType::Switch;
        }
        // Another maker's: what it says it is for
        const std::string lower = Lower(name);
        if (ContainsAny(lower, {"xbox", "x-box", "xinput", "x360"}))
        {
            return GamepadType::Xbox;
        }
        if (ContainsAny(lower, {"playstation", "dualshock", "dualsense", "ps3", "ps4", "ps5"}))
        {
            return GamepadType::PlayStation;
        }
        if (ContainsAny(lower, {"nintendo", "switch", "joy-con"}))
        {
            return GamepadType::Switch;
        }
        return GamepadType::Unknown;
    }

    std::array<Gamepads::Slot, MaxGamepads> &Gamepads::Slots()
    {
        static std::array<Slot, MaxGamepads> slots{};
        return slots;
    }

    std::optional<int> &Gamepads::Last()
    {
        static std::optional<int> last;
        return last;
    }

    std::optional<int> Gamepads::LastUsed()
    {
        return Last();
    }

    void Gamepads::Reset()
    {
        Slots() = {};
        Last().reset();
    }

    void Gamepads::Update(const InputDevice *device)
    {
        bool changed = false;
        for (int id = 0; id < MaxGamepads; ++id)
        {
            Slot &slot = Slots()[static_cast<std::size_t>(id)];
            if (!IsJoystickPresent(device, id))
            {
                if (slot.present)
                {
                    changed = true;
                    slot = {};
                    Rumble::Stop(id); // not the next one's
                    if (Last() == id)
                    {
                        Last().reset();
                    }
                }
                continue;
            }

            GamepadState state;
            const bool mapped = ReadGamepadState(device, id, state);
            const GamepadIdentity identity = GamepadIdentityAt(device, id);
            if (!slot.present || slot.mapped != mapped || slot.identity != identity)
            {
                // A new gamepad: how it is now is how it rests
                changed = true;
                slot = {};
                slot.present = true;
                slot.mapped = mapped;
                slot.identity = identity;
                slot.held = state.buttons;
                slot.rest = state.axes;
                if (Last() == id)
                {
                    Last().reset();
                }
                continue;
            }
            if (!mapped)
            {
                continue;
            }

            bool used = false;
            for (std::size_t b = 0; b < GamepadButtonCount; ++b)
            {
                used = used || (state.buttons[b] && !slot.held[b]);
            }
            slot.held = state.buttons;
            for (std::size_t a = 0; a < GamepadAxisCount; ++a)
            {
                const bool moved = std::abs(state.axes[a] - slot.rest[a]) > UsedAt;
                used = used || (moved && !slot.moved[a]);
                slot.moved[a] = moved;
            }
            if (used)
            {
                Last() = id;
            }
        }
        if (changed)
        {
            Rumble::GamepadsChanged();
        }
    }

    void XInputSlots::Assign(const std::array<bool, MaxGamepads> &isXInput, const std::array<bool, Users> &connected)
    {
        std::array<bool, Users> taken{};
        for (std::size_t slot = 0; slot < _users.size(); ++slot)
        {
            int &user = _users[slot];
            if (user >= 0 && (!isXInput[slot] || !connected[static_cast<std::size_t>(user)]))
            {
                user = -1;
            }
            if (user >= 0)
            {
                taken[static_cast<std::size_t>(user)] = true;
            }
        }
        for (std::size_t slot = 0; slot < _users.size(); ++slot)
        {
            if (!isXInput[slot] || _users[slot] >= 0)
            {
                continue;
            }
            for (std::size_t user = 0; user < connected.size(); ++user)
            {
                if (connected[user] && !taken[user])
                {
                    taken[user] = true;
                    _users[slot] = static_cast<int>(user);
                    break;
                }
            }
        }
    }

    int XInputSlots::UserOf(const int slot) const
    {
        return slot >= 0 && slot < MaxGamepads ? _users[static_cast<std::size_t>(slot)] : -1;
    }
}
