#include "engine/navigation/Walkers.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <tuple>
#include <utility>
#include <vector>

#include "engine/GameObjectScene.hpp"
#include "engine/Positionable.hpp"
#include "engine/ecs/Entities.hpp"
#include "engine/navigation/NavAgent.hpp"
#include "engine/sceneManagement/Scene.hpp"
#if N2ENGINE_NETWORK_ENABLED
#include "engine/network/NetworkObject.hpp"
#endif

namespace N2Engine::AI
{
    void Walkers::Begin(const Scene &scene)
    {
        _guests->clear();
        _field.reset();
        std::vector<std::pair<ECS::SteerNeighbour, NavAgent *>> agents;
        float reach = 0.0f;
        for (NavAgent *const agent : NavAgent::In(scene))
        {
            agent->_walker = {};
            const Positionable *const place = agent->GetGameObject().GetPositionable();
            if (place == nullptr)
            {
                continue;
            }
            const Math::Vector3 foot = agent->Foot(*place);
            const Math::Vector3 velocity = agent->GetVelocity();
            std::uint32_t number = 0; // the same on every machine of a session
#if N2ENGINE_NETWORK_ENABLED
            if (const auto *const net = agent->GetGameObject().GetComponent<Network::NetworkObject>())
            {
                number = net->GetNetworkId().value;
            }
#endif
            const bool looks = agent->IsMoving() && agent->lookAhead > 0.0f;
            agents.push_back({{.position = {foot.x, foot.y, foot.z},
                               .velocity = {velocity.x, velocity.y, velocity.z},
                               .radius = agent->radius,
                               .yields = looks,
                               .entity = {number, 0}},
                              agent});
            if (looks)
            {
                reach = std::max(reach, std::min(agent->speed * agent->lookAhead, kMostReach));
            }
        }
        // By what they are, not by when they attached: that differs from machine to machine
        std::ranges::stable_sort(agents, {}, [](const auto &entry)
        {
            const ECS::SteerNeighbour &of = entry.first;
            return std::tuple(of.position.x, of.position.z, of.position.y, of.entity.slot);
        });
        for (std::size_t i = 0; i < agents.size(); ++i)
        {
            // A handle that no entity gets, so that each knows which one it is itself
            agents[i].first.entity = {static_cast<std::uint32_t>(i), 0xFFFFFFFFu};
            agents[i].second->_walker = agents[i].first.entity;
            _guests->push_back(agents[i].first);
        }
        if (reach <= 0.0f)
        {
            return;
        }

        ECS::SteerField &field = _field.emplace();
        for (const ECS::SteerNeighbour &agent : *_guests)
        {
            field.Add(agent);
        }
        if (const ECS::Entities *const entities = scene.GetEntities())
        {
            ECS::AddBodies(*entities, ECS::SteerPlane::Ground, field);
        }
        field.Sort(ECS::SteerPlane::Ground, reach);
    }
}
