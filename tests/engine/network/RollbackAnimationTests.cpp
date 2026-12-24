// Simulated Animators under rollback (docs/animation.html#simulated): what they play is in snapshots, in the state hash and in
// the bytes a late joiner receives, so a run that is taken back and repeated moves the bones exactly as before.

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "NetworkTestSupport.hpp"
#include "engine/Positionable.hpp"
#include "engine/animation/AnimationClip.hpp"
#include "engine/animation/Animator.hpp"
#include "engine/network/NetworkWorld.hpp"
#include "engine/network/RollbackWorld.hpp"
#include "engine/network/StateHash.hpp"
#include "engine/network/n2net/HashTree.hpp"

using namespace N2Engine;
using namespace N2Engine::Network;
using namespace N2Engine::Network::Testing;
using Animation::Animator;

namespace
{
    constexpr float kTick = 1.0f / 60.0f;

    std::shared_ptr<Animation::AnimationClip> Clip(const std::string &name, const float duration, const float x, const float turn)
    {
        Animation::NodeTree nodes;
        nodes.nodes = {{"Arm", {1}}, {"Hand", {}}};
        nodes.roots = {0};
        Animation::AnimationChannel arm;
        arm.node = 0;
        arm.path = Animation::ChannelPath::Rotation;
        arm.times = {0.0f, duration};
        arm.values = {0.0f, 0.0f, 0.0f, 1.0f, turn, 0.0f, 0.0f, std::sqrt(1.0f - turn * turn)};
        Animation::AnimationChannel hand;
        hand.node = 1;
        hand.times = {0.0f, duration};
        hand.values = {0.0f, 0.0f, 0.0f, x, -x, 0.5f};
        return std::make_shared<Animation::AnimationClip>(name, duration, std::vector{arm, hand},
                                                          std::make_shared<const Animation::NodeTree>(nodes));
    }

    /// Two characters whose game plays, fades, blends and stops by the tick
    struct Game
    {
        explicit Game(const bool simulated = true) : scene(MakeScene("Animated", {10, 20})), rollback(world, nullptr)
        {
            for (const std::uint32_t n : {10u, 20u})
            {
                const GameObject::Ptr object = FindByNumber(*scene, n);
                const auto arm = GameObject::Create("Arm");
                const auto hand = GameObject::Create("Hand");
                for (const auto &part : {object, arm, hand})
                {
                    part->CreatePositionable();
                }
                hand->GetPositionable()->SetLocalPosition({7.0f, 0.0f, 0.0f});
                object->AddChild(arm, false);
                arm->AddChild(hand, false);
                auto *const animator = object->AddComponent<Animator>();
                animator->SetSimulated(simulated);
                animator->SetClips({Clip("Walk", 0.7f, 1.0f, 0.3f), Clip("Run", 0.4f, 3.0f, 0.6f), Clip("Wave", 0.3f, -2.0f, 0.1f)});
            }
            EXPECT_TRUE(world.BindScene(*scene).has_value());
            scene->ProcessAttachQueue();
        }

        Animator &Of(const std::uint32_t id) { return *world.Find(NetworkId{id})->GetGameObject().GetComponent<Animator>(); }

        /// As a tick goes: the Animators step, and then OnFixedUpdate plays what shows from the next one on
        void Step(const std::uint32_t tick)
        {
            Animator::UpdateAll(*scene, kTick, true);
            for (std::uint32_t id = 1; id <= 2; ++id)
            {
                Animator &animator = Of(id);
                switch ((tick + id * 5) % 40)
                {
                case 7: animator.PlayBlend({"Walk", "Run"}, {0.0f, 1.0f}); break;
                case 11: animator.Play("Wave", {.fade = 0.1f, .loop = false, .layer = 2, .fadeOut = 0.1f}); break;
                case 13: animator.SetLayerMask(2, {"Hand"}); break;
                case 15: animator.SetBlend(0.4f); break;
                case 24: animator.Play("Run", {.fade = 0.2f}); break;
                case 30: animator.SetSpeed(0.5f + static_cast<float>(id)); break;
                case 36: animator.Stop(); break;
                default: break;
                }
            }
        }

        /// Where the hands are, to the bit
        [[nodiscard]] std::vector<float> Hands()
        {
            std::vector<float> values;
            for (const std::uint32_t n : {10u, 20u})
            {
                const auto hand = FindByNumber(*scene, n)->GetChild(0)->GetChild(0);
                const Math::Vector3 at = hand->GetPositionable()->GetPosition();
                values.insert(values.end(), {at.x, at.y, at.z});
            }
            return values;
        }

        [[nodiscard]] N2Net::HashTree Tree(const std::uint32_t tick)
        {
            auto tree = BuildStateHashTree(world, rollback.Layouts(), tick, nullptr, rollback.StatePlugins());
            EXPECT_TRUE(tree.has_value());
            return tree.value_or(N2Net::HashTree());
        }

        std::unique_ptr<Scene> scene;
        NetworkWorld world;
        RollbackWorld rollback;
    };

    class RollbackAnimationTest : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            if (!Animator::IsInBuild())
            {
                GTEST_SKIP() << "no animation module in this build";
            }
        }
    };
}

TEST_F(RollbackAnimationTest, ARunTakenBackAtAnyTickRepeatsToTheBit)
{
    Game game;
    const std::vector<float> atRest = game.Hands();
    std::vector<std::vector<float>> hands;
    std::vector<std::uint64_t> roots;
    std::vector<WorldSnapshot> snapshots(80);
    for (std::uint32_t tick = 0; tick < 80; ++tick)
    {
        ASSERT_TRUE(game.rollback.Save(tick, snapshots[tick]));
        game.Step(tick);
        hands.push_back(game.Hands());
        roots.push_back(game.Tree(tick).Root());
    }
    for (std::uint32_t from = 0; from < 80; from += 3)
    {
        const auto restored = game.rollback.Restore(snapshots[from]);
        ASSERT_TRUE(restored.has_value()) << restored.error();
        ASSERT_EQ(game.Hands(), from == 0 ? atRest : hands[from - 1]) << "right after the restore of " << from;
        for (std::uint32_t tick = from; tick < std::min(from + 12, 80u); ++tick)
        {
            game.Step(tick);
            ASSERT_EQ(game.Hands(), hands[tick]) << "from " << from << ", tick " << tick;
            ASSERT_EQ(game.Tree(tick).Root(), roots[tick]) << "from " << from << ", tick " << tick;
        }
    }
}

TEST_F(RollbackAnimationTest, ALateJoinerTakesItOverAndTheHashNamesADifference)
{
    Game first;
    for (std::uint32_t tick = 0; tick < 23; ++tick)
    {
        first.Step(tick);
    }
    WorldSnapshot snapshot;
    ASSERT_TRUE(first.rollback.Save(23, snapshot));
    const auto decoded = DeserializeWorldSnapshot(SerializeWorldSnapshot(snapshot));
    ASSERT_TRUE(decoded.has_value()) << decoded.error();
    Game joiner;
    const auto joined = joiner.rollback.RestoreForJoin(*decoded);
    ASSERT_TRUE(joined.has_value()) << joined.error();
    EXPECT_EQ(joiner.Hands(), first.Hands());
    for (std::uint32_t tick = 23; tick < 70; ++tick)
    {
        first.Step(tick);
        joiner.Step(tick);
        ASSERT_EQ(joiner.Hands(), first.Hands()) << "tick " << tick;
        ASSERT_EQ(joiner.Tree(tick).Root(), first.Tree(tick).Root()) << "tick " << tick;
    }

    joiner.Of(2).SetSpeed(9.0f);
    N2Net::HashTree local = first.Tree(70);
    N2Net::HashTree remote = joiner.Tree(70);
    const N2Net::Divergence divergence = N2Net::Bisect(local, remote);
    EXPECT_EQ(divergence.objectId, 2u);
    EXPECT_EQ(divergence.fieldId, kInstanceStateFieldId);
    EXPECT_EQ(DescribeHashedField(first.world, first.rollback.Layouts(), divergence.objectId, divergence.fieldId,
                                  first.rollback.StatePlugins()),
              "<instance Animator>");
}

TEST_F(RollbackAnimationTest, OneThatIsNotSimulatedIsInNoSnapshot)
{
    Game game(false);
    game.Of(1).Play("Walk");
    const std::uint64_t before = game.Tree(0).Root();
    Animator::UpdateAll(*game.scene, 0.2f);
    EXPECT_EQ(game.Tree(0).Root(), before);
    WorldSnapshot snapshot;
    ASSERT_TRUE(game.rollback.Save(0, snapshot));
    EXPECT_TRUE(snapshot.instanceBytes.empty());

    // A peer whose Animator is simulated refuses it, or is refused, before anything changes
    Game other;
    ASSERT_TRUE(other.rollback.Save(0, snapshot));
    EXPECT_FALSE(snapshot.instanceBytes.empty());
    EXPECT_FALSE(game.rollback.Restore(snapshot).has_value());
    EXPECT_TRUE(game.Of(1).IsPlaying());
}
