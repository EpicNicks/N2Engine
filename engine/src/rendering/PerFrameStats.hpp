#pragma once

#include <cstdint>
#include <memory>

#include <renderer/common/Renderer.hpp>

namespace N2Engine::Rendering
{
    /**
     * What the engine counted while drawing a frame (`Stats`, a struct of zeros to start with), kept for the frame in progress
     * and the one before it. A new frame is seen by the renderer's finished-frame count (IRenderer::GetLastFrameCounters)
     * moving on; on a renderer that does not count its frames every pass is a frame of its own.
     */
    template <typename Stats>
    class PerFrameStats
    {
    public:
        /// A pass begins on `renderer`: true when it is the first of a new frame, whose counts then start from zero
        bool Begin(const Renderer::Common::IRenderer &renderer)
        {
            const std::uint64_t tag =
                renderer.SupportsRenderCounters() ? renderer.GetLastFrameCounters().frames : ~(++_untaggedPasses);
            if (_current.Is(&renderer) && _current.tag == tag)
            {
                return false;
            }
            _previous = _current;
            _current = Frame{&renderer, renderer.GetLifetimeToken(), tag, {}};
            return true;
        }

        /// The counts of the frame in progress
        [[nodiscard]] Stats &Current() { return _current.stats; }

        /// The counts of the latest frame drawn on `renderer`: the one in progress or, once it has ended, that one. Zeros for
        /// another renderer or before any
        [[nodiscard]] Stats Get(const Renderer::Common::IRenderer *renderer) const
        {
            return _current.Is(renderer) ? _current.stats : _previous.Is(renderer) ? _previous.stats : Stats{};
        }

    private:
        struct Frame
        {
            const Renderer::Common::IRenderer *renderer = nullptr;
            /// Which renderer, not just which address: a renderer made where an earlier one stood has the same address and, being
            /// new, the same frame count, and must not be mistaken for it (its token is another one, and the weak pointer keeps
            /// the old token's control block, so its address is never reused while the counts are held)
            std::weak_ptr<const void> life;
            std::uint64_t tag = 0;
            Stats stats{};

            [[nodiscard]] bool Is(const Renderer::Common::IRenderer *other) const
            {
                if (renderer != other || other == nullptr)
                {
                    return false;
                }
                const std::weak_ptr<const void> now = other->GetLifetimeToken();
                return !life.owner_before(now) && !now.owner_before(life);
            }
        };

        Frame _current;
        Frame _previous;
        std::uint64_t _untaggedPasses = 0;
    };
}
