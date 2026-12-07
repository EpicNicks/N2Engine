#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>

#include <editor-server/HostRemotePlay.hpp>

using namespace N2Engine::Editor;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

// Remote Play on the host that edits (protocol 1.44.0, frontend #105): the play child's life, with a shell script standing
// in for the host's own program (POSIX, as remote play is Linux's). The real child is run by the CI smoke test
// (scripts/remote-play-stream-smoke.py).

TEST(HostRemotePlayTest, SettingsOutsideTheStreamsLimitsAreRefused)
{
    EXPECT_EQ(CheckRemotePlaySettings({}), "");
    EXPECT_NE(CheckRemotePlaySettings({.codec = "vp8"}), "");
    EXPECT_NE(CheckRemotePlaySettings({.width = 961}), "");
    EXPECT_NE(CheckRemotePlaySettings({.height = 8}), "");
    EXPECT_NE(CheckRemotePlaySettings({.fps = 61}), "");
    EXPECT_NE(CheckRemotePlaySettings({.bitrateKbps = 99}), "");
}

#ifndef _WIN32
namespace
{
    class Script
    {
    public:
        Script(const std::string &name, const std::string &body) : folder(fs::temp_directory_path() / name)
        {
            fs::create_directories(folder);
            path = folder / "host.sh";
            std::ofstream(path) << "#!/bin/sh\n" << body;
            fs::permissions(path, fs::perms::owner_all);
        }

        ~Script()
        {
            std::error_code error;
            fs::remove_all(folder, error);
        }

        Script(const Script &) = delete;
        Script &operator=(const Script &) = delete;

        fs::path folder;
        fs::path path;
    };

    /// The state once its status is `status`, or the last one seen
    nlohmann::json WaitForStatus(const HostRemotePlay &play, const std::string &status)
    {
        const auto end = std::chrono::steady_clock::now() + 10s;
        nlohmann::json state = play.State();
        while (state.at("status") != status && std::chrono::steady_clock::now() < end)
        {
            std::this_thread::sleep_for(10ms);
            state = play.State();
        }
        return state;
    }
}

TEST(HostRemotePlayTest, ARunningPlayHasItsPortAndTokenAndStops)
{
    // Ready only with both tokens in the environment, and until its stdin closes
    const Script script("n2-remote-play-ready",
                        "[ -n \"$N2_PLAY_STREAM_TOKEN\" ] && [ -n \"$N2_PLAY_EDITOR_TOKEN\" ] || exit 3\n"
                        "echo 'N2EditorHost ready port=4000 stream=4001'\n"
                        "cat >/dev/null\n");
    HostRemotePlay play({.program = script.path, .projectRoot = script.folder});
    EXPECT_EQ(play.State().at("status"), "idle");
    ASSERT_EQ(play.Start({}, script.folder / "snapshot.scene"), "");
    const nlohmann::json running = WaitForStatus(play, "running");
    ASSERT_EQ(running.at("status"), "running") << running.dump();
    EXPECT_EQ(running.at("port"), 4001);
    EXPECT_EQ(running.at("token").get<std::string>().size(), 64u);
    EXPECT_EQ(running.at("renderer"), "vulkan");
    EXPECT_EQ(play.StreamPort(), 4001);
    EXPECT_NE(play.Start({}, script.folder / "snapshot.scene"), "") << "one at a time";

    play.Stop();
    EXPECT_EQ(play.State().at("status"), "ended");
    EXPECT_EQ(play.StreamPort(), 0);
    EXPECT_FALSE(play.State().contains("token"));
}

TEST(HostRemotePlayTest, WithoutVulkanItDrawsInSoftwareAndSaysSo)
{
    const Script script("n2-remote-play-fallback",
                        "case \"$*\" in *'--renderer vulkan'*) echo 'no Vulkan device' >&2; exit 1;; esac\n"
                        "echo 'N2EditorHost ready port=4000 stream=4002'\n"
                        "cat >/dev/null\n");
    HostRemotePlay play({.program = script.path, .projectRoot = script.folder});
    ASSERT_EQ(play.Start({}, script.folder / "snapshot.scene"), "");
    const nlohmann::json running = WaitForStatus(play, "running");
    ASSERT_EQ(running.at("status"), "running") << running.dump();
    EXPECT_EQ(running.at("renderer"), "software");
    EXPECT_TRUE(running.contains("note"));
}

TEST(HostRemotePlayTest, AChildThatNeverGetsReadyFailsWithItsLastLines)
{
    const Script script("n2-remote-play-failed", "echo 'the scene is broken' >&2\nexit 1\n");
    HostRemotePlay play({.program = script.path, .projectRoot = script.folder});
    ASSERT_EQ(play.Start({}, script.folder / "snapshot.scene"), "");
    const nlohmann::json failed = WaitForStatus(play, "failed");
    ASSERT_EQ(failed.at("status"), "failed") << failed.dump();
    EXPECT_NE(failed.at("error").get<std::string>().find("the scene is broken"), std::string::npos);
}
#endif
