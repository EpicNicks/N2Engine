#pragma once

#include <span>

#include "engine/plugins/ProjectPlugins.hpp"

namespace N2Engine::Plugins
{
    /**
     * The plugins linked into this program: the ones its project listed (build.plugins) when the build tree was
     * configured, for PluginSources::linked. The engine does not define it: cmake/N2EnginePlugins.cmake's
     * n2_link_project_plugins writes it into the program it names (the web and iOS players; a private target's player
     * that calls the function).
     */
    [[nodiscard]] std::span<const LinkedPlugin> LinkedProjectPlugins();
}
