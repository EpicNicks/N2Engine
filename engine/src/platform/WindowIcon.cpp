#include "engine/platform/WindowIcon.hpp"

#include <algorithm>
#include <utility>

#include <assetimport/ImageDecoder.hpp>

namespace N2Engine::Platform
{
    namespace
    {
        constexpr int LargestSize = 256;

        IconImage Blank(const int side)
        {
            return {side, side, std::vector<std::uint8_t>(static_cast<std::size_t>(side) * side * 4, 0)};
        }

        IconImage Squared(const IconImage &picture)
        {
            const int side = std::max(picture.width, picture.height);
            if (picture.width == picture.height)
            {
                return picture;
            }
            IconImage out = Blank(side);
            const int left = (side - picture.width) / 2;
            const int top = (side - picture.height) / 2;
            const std::size_t row = static_cast<std::size_t>(picture.width) * 4;
            for (int y = 0; y < picture.height; ++y)
            {
                std::copy_n(picture.rgba.begin() + static_cast<std::ptrdiff_t>(y * row), row,
                            out.rgba.begin() + (static_cast<std::ptrdiff_t>(y + top) * side + left) * 4);
            }
            return out;
        }

        /// A square picture made smaller: each pixel the average of the source pixels under it, weighted by alpha, so
        /// see-through pixels lend no colour
        IconImage Shrunk(const IconImage &source, const int side)
        {
            IconImage out = Blank(side);
            for (int y = 0; y < side; ++y)
            {
                const int y0 = y * source.width / side;
                const int y1 = std::max(y0 + 1, (y + 1) * source.width / side);
                for (int x = 0; x < side; ++x)
                {
                    const int x0 = x * source.width / side;
                    const int x1 = std::max(x0 + 1, (x + 1) * source.width / side);
                    std::uint64_t colour[3] = {0, 0, 0};
                    std::uint64_t alpha = 0;
                    for (int sy = y0; sy < y1; ++sy)
                    {
                        for (int sx = x0; sx < x1; ++sx)
                        {
                            const std::size_t at = (static_cast<std::size_t>(sy) * source.width + sx) * 4;
                            const std::uint64_t a = source.rgba[at + 3];
                            for (int c = 0; c < 3; ++c)
                            {
                                colour[c] += source.rgba[at + c] * a;
                            }
                            alpha += a;
                        }
                    }
                    const std::size_t at = (static_cast<std::size_t>(y) * side + x) * 4;
                    const std::uint64_t count = static_cast<std::uint64_t>(y1 - y0) * static_cast<std::uint64_t>(x1 - x0);
                    if (alpha > 0)
                    {
                        for (int c = 0; c < 3; ++c)
                        {
                            out.rgba[at + c] = static_cast<std::uint8_t>((colour[c] + alpha / 2) / alpha);
                        }
                    }
                    out.rgba[at + 3] = static_cast<std::uint8_t>((alpha + count / 2) / count);
                }
            }
            return out;
        }
    }

    std::vector<IconImage> IconSizes(const IconImage &picture)
    {
        if (picture.width <= 0 || picture.height <= 0
            || picture.rgba.size() != static_cast<std::size_t>(picture.width) * picture.height * 4)
        {
            return {};
        }
        const IconImage square = Squared(picture);
        std::vector<IconImage> sizes;
        for (const int side : {32, 48, LargestSize})
        {
            if (side < square.width)
            {
                sizes.push_back(Shrunk(square, side));
            }
        }
        if (square.width <= LargestSize)
        {
            sizes.push_back(square);
        }
        return sizes;
    }

    std::expected<std::vector<IconImage>, std::string> MakeWindowIcons(const std::span<const std::uint8_t> file)
    {
        AssetImport::ImageDecodeOptions options;
        options.flipY = false; // an icon's rows run top to bottom
        options.maxDimension = MaxIconPixels;
        auto decoded = AssetImport::DecodeImage(file, options);
        if (!decoded)
        {
            return std::unexpected(decoded.error().message);
        }
        return IconSizes({static_cast<int>(decoded->width), static_cast<int>(decoded->height), std::move(decoded->pixels)});
    }
}
