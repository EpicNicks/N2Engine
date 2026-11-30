#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <vector>

#include "engine/platform/PlatformHost.hpp"

// The pictures a player gives its window as the game's icon (docs/build-targets.html#icon).
namespace N2Engine::Platform
{
    /// The largest icon file read, and the largest width or height decoded: tools/n2build's limits
    inline constexpr std::size_t MaxIconFileBytes = std::size_t{32} * 1024 * 1024;
    inline constexpr std::uint32_t MaxIconPixels = 4096;

    /// The picture at the sizes a window system asks for, smallest first: centred on a transparent square, at 32, 48 and
    /// 256 pixels where it is larger than that, and its own size where that is 256 or less. Empty for a picture with no
    /// pixels or whose bytes do not match its size
    [[nodiscard]] std::vector<IconImage> IconSizes(const IconImage &picture);

    /// IconSizes of an image file (a PNG, at most MaxIconPixels a side), or why it could not be read
    [[nodiscard]] std::expected<std::vector<IconImage>, std::string> MakeWindowIcons(std::span<const std::uint8_t> file);
}
