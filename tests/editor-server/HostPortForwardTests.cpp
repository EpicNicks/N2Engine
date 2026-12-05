#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifndef _WIN32
#include <arpa/inet.h>
#include <csignal>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <nlohmann/json.hpp>

#include <editor-server/Commands.hpp>
#include <editor-server/EditorServer.hpp>
#include <editor-server/HostBuild.hpp>
#include <editor-server/HostPortForward.hpp>
#include <editor-server/Protocol.hpp>
#include <editor-server/Serialization.hpp>
#include <engine/io/ProjectFile.hpp>

using namespace N2Engine;
using namespace N2Engine::Editor;
using namespace N2Engine::Editor::Protocol;
using nlohmann::json;
namespace fs = std::filesystem;
using namespace std::chrono_literals;

// "Through the editor" (protocol 1.43.0, frontend #106): the host reaches the game a served build listens to on its
// loopback and carries its bytes in PortData. HostPortForwarder is tested against a real game server on the loopback
// (POSIX: the host's own socket code is the same on Windows, where these tests do not run), and the three commands through
// the server with a stand-in n2build that reports that server's port.

namespace
{
    constexpr uint8_t PortType = static_cast<uint8_t>(ResponseType::Port);

    /// A folder under the temporary folder, removed at the end
    class TempDir
    {
    public:
        TempDir() : path(fs::temp_directory_path() / "n2-host-ports")
        {
            std::error_code error;
            fs::remove_all(path, error);
            fs::create_directories(path, error);
        }

        ~TempDir()
        {
            std::error_code error;
            fs::remove_all(path, error);
        }

        TempDir(const TempDir &) = delete;
        TempDir &operator=(const TempDir &) = delete;

        fs::path path;
    };

    template <typename Predicate>
    bool WaitFor(Predicate done, const std::chrono::milliseconds limit = 10000ms)
    {
        const auto end = std::chrono::steady_clock::now() + limit;
        while (std::chrono::steady_clock::now() < end)
        {
            if (done())
            {
                return true;
            }
            std::this_thread::sleep_for(5ms);
        }
        return done();
    }

    std::span<const uint8_t> Bytes(const std::string &text)
    {
        return {reinterpret_cast<const uint8_t *>(text.data()), text.size()};
    }

    /// A Port answer: the info object, then the game's bytes
    struct PortAnswer
    {
        uint8_t type = 0;
        json info;
        std::string data;
    };

    PortAnswer Execute(EditorServer &server, const CommandType command, const std::vector<uint8_t> &payload = {})
    {
        PortAnswer answer;
        const std::vector<uint8_t> frame = server.ExecuteCommand(static_cast<uint8_t>(command), payload);
        if (frame.size() < 9)
        {
            return answer;
        }
        answer.type = frame[0];
        uint32_t length = 0;
        for (int i = 0; i < 4; ++i)
        {
            length |= static_cast<uint32_t>(frame[5 + static_cast<std::size_t>(i)]) << (8 * i);
        }
        if (answer.type != PortType || frame.size() < 9u + length)
        {
            return answer;
        }
        answer.info = json::parse(std::string(frame.begin() + 9, frame.begin() + 9 + length));
        answer.data.assign(frame.begin() + 9 + length, frame.end());
        return answer;
    }

    std::vector<uint8_t> DataPayload(const uint32_t stream, const uint32_t maxBytes, const std::string &data = "")
    {
        BufferWriter writer;
        writer.WriteU32(stream);
        writer.WriteU32(maxBytes);
        writer.WriteBytes(Bytes(data));
        return writer.Release();
    }

    std::vector<uint8_t> ClosePayload(const uint32_t stream)
    {
        BufferWriter writer;
        writer.WriteU32(stream);
        return writer.Release();
    }
}

TEST(PortCommandsTest, AreAdminOnlyBuildCommandsAndNotForAPlayHostOrAnExtension)
{
    for (const CommandType command : {CommandType::PortOpen, CommandType::PortData, CommandType::PortClose})
    {
        const auto type = static_cast<uint8_t>(command);
        EXPECT_EQ(EditorServer::ClassifyCommand(type), EditorServer::CommandClass::Admin);
        EXPECT_TRUE(EditorServer::IsBuildCommand(type)) << "the owner's alone with --build-owner, like the builds";
        EXPECT_TRUE(EditorServer::IsEditOnlyCommand(type)) << "a play host serves no build";
        EXPECT_EQ(EditorServer::NestedCommandPolicy(type), std::optional<bool>(false));
        EXPECT_FALSE(EditorServer::RoleAllows(TokenRole::Editor, type));
        EXPECT_TRUE(EditorServer::IsPolledCommand(type)) << "no audit line per poll";
    }
}

TEST(PortCommandsTest, AHostThatDoesNotBuildReachesNoGameAndSaysWhy)
{
    TempDir folder;
    const auto created = IO::CreateProject(folder.path / "game");
    ASSERT_TRUE(created);
    EditorServer server;
    server.SetProject(folder.path / "game", *created);
    const PortAnswer open = Execute(server, CommandType::PortOpen);
    ASSERT_EQ(open.type, PortType);
    EXPECT_FALSE(open.info.at("ok").get<bool>());
    EXPECT_NE(open.info.at("gate").get<std::string>(), "open");
    EXPECT_FALSE(open.info.contains("stream"));
    const PortAnswer data = Execute(server, CommandType::PortData, DataPayload(1, 100, "GET / HTTP/1.1\r\n\r\n"));
    EXPECT_FALSE(data.info.at("ok").get<bool>());
    EXPECT_TRUE(data.data.empty());
}

#ifndef _WIN32

namespace
{
    /// A game on 127.0.0.1 (a port the system picks): each connection is given to `serve` on a thread of its own
    class GameServer
    {
    public:
        using Serve = std::function<void(int socket, const std::atomic<bool> &stop)>;

        explicit GameServer(Serve serve) : _serve(std::move(serve))
        {
            std::signal(SIGPIPE, SIG_IGN);
            _listener = ::socket(AF_INET, SOCK_STREAM, 0);
            const int reuse = 1;
            ::setsockopt(_listener, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
            sockaddr_in address{};
            address.sin_family = AF_INET;
            address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            address.sin_port = 0;
            EXPECT_EQ(::bind(_listener, reinterpret_cast<sockaddr *>(&address), sizeof(address)), 0);
            EXPECT_EQ(::listen(_listener, 16), 0);
            socklen_t length = sizeof(address);
            ::getsockname(_listener, reinterpret_cast<sockaddr *>(&address), &length);
            port = ntohs(address.sin_port);
            _acceptor = std::thread([this] { AcceptLoop(); });
        }

        ~GameServer()
        {
            _stop = true;
            _acceptor.join();
            ::close(_listener);
            const std::lock_guard lock(_mutex);
            for (std::thread &connection : _connections)
            {
                connection.join();
            }
        }

        GameServer(const GameServer &) = delete;
        GameServer &operator=(const GameServer &) = delete;

        uint16_t port = 0;

    private:
        void AcceptLoop()
        {
            while (!_stop)
            {
                pollfd ready{_listener, POLLIN, 0};
                if (::poll(&ready, 1, 20) <= 0)
                {
                    continue;
                }
                const int socket = ::accept(_listener, nullptr, nullptr);
                if (socket < 0)
                {
                    continue;
                }
                const std::lock_guard lock(_mutex);
                _connections.emplace_back([this, socket] {
                    _serve(socket, _stop);
                    ::close(socket);
                });
            }
        }

        Serve _serve;
        int _listener = -1;
        std::atomic<bool> _stop{false};
        std::thread _acceptor;
        std::mutex _mutex;
        std::vector<std::thread> _connections;
    };

    /// Reads with a short wait, so a serve function notices the server stopping
    ssize_t ReadSome(const int socket, char *buffer, const std::size_t size, const std::atomic<bool> &stop)
    {
        while (!stop)
        {
            pollfd ready{socket, POLLIN, 0};
            if (::poll(&ready, 1, 20) > 0)
            {
                return ::recv(socket, buffer, size, 0);
            }
        }
        return 0;
    }

    void WriteAll(const int socket, const std::string &text)
    {
        std::size_t sent = 0;
        while (sent < text.size())
        {
            const ssize_t n = ::send(socket, text.data() + sent, text.size() - sent, MSG_NOSIGNAL);
            if (n <= 0)
            {
                return;
            }
            sent += static_cast<std::size_t>(n);
        }
    }

    /// Sends back every byte it reads, until the client closes
    GameServer::Serve Echo()
    {
        return [](const int socket, const std::atomic<bool> &stop) {
            char buffer[4096];
            for (;;)
            {
                const ssize_t n = ReadSome(socket, buffer, sizeof(buffer), stop);
                if (n <= 0)
                {
                    return;
                }
                WriteAll(socket, std::string(buffer, static_cast<std::size_t>(n)));
            }
        };
    }

    /// Holds the connection open until the game server stops
    void Hold(const std::atomic<bool> &stop)
    {
        while (!stop)
        {
            std::this_thread::sleep_for(10ms);
        }
    }

    /// Exchanges on `stream` until `wanted` bytes came back (or the stream closed); what came back
    std::string ReadBack(HostPortForwarder &ports, const uint32_t stream, const std::size_t wanted, bool *closed = nullptr)
    {
        std::string got;
        WaitFor([&] {
            PortExchange exchange;
            if (!ports.Exchange(stream, {}, 1u << 20, exchange).empty())
            {
                return true;
            }
            got.append(exchange.data.begin(), exchange.data.end());
            if (exchange.closed && closed != nullptr)
            {
                *closed = true;
            }
            return exchange.closed || got.size() >= wanted;
        });
        return got;
    }

    std::string Pattern(const std::size_t size)
    {
        std::string text(size, '\0');
        for (std::size_t i = 0; i < size; ++i)
        {
            text[i] = static_cast<char>('a' + (i * 7) % 26);
        }
        return text;
    }
}

TEST(HostPortForwarderTest, AStreamCarriesBytesBothWays)
{
    GameServer game(Echo());
    HostPortForwarder ports;
    uint32_t stream = 0;
    ASSERT_EQ(ports.Open(game.port, stream), "");
    EXPECT_NE(stream, 0u);
    EXPECT_EQ(ports.Count(), 1u);

    PortExchange sent;
    ASSERT_EQ(ports.Exchange(stream, Bytes("GET / HTTP/1.1\r\n\r\n"), 0, sent), "");
    EXPECT_EQ(sent.accepted, 18u);
    EXPECT_GT(sent.window, 0u);
    EXPECT_FALSE(sent.closed);
    EXPECT_EQ(ReadBack(ports, stream, 18), "GET / HTTP/1.1\r\n\r\n");

    uint32_t second = 0;
    ASSERT_EQ(ports.Open(game.port, second), "");
    EXPECT_GT(second, stream) << "ids are never reused";
    ports.Close(stream);
    PortExchange gone;
    EXPECT_NE(ports.Exchange(stream, {}, 10, gone), "") << "a closed stream is gone";
    EXPECT_EQ(ports.Count(), 1u);
}

TEST(HostPortForwarderTest, NothingListeningPortZeroAndTooManyStreamsAreRefusedWithTheReason)
{
    uint16_t closedPort = 0;
    {
        GameServer gone(Echo());
        closedPort = gone.port;
    }
    HostPortForwarder ports(PortForwardLimits{.maxStreams = 2});
    uint32_t stream = 0;
    EXPECT_NE(ports.Open(closedPort, stream).find("Couldn't reach the game"), std::string::npos);
    EXPECT_EQ(stream, 0u);
    EXPECT_NE(ports.Open(0, stream), "");

    GameServer game(Echo());
    uint32_t a = 0;
    uint32_t b = 0;
    uint32_t c = 0;
    ASSERT_EQ(ports.Open(game.port, a), "");
    ASSERT_EQ(ports.Open(game.port, b), "");
    EXPECT_NE(ports.Open(game.port, c).find("Too many streams"), std::string::npos);
}

TEST(HostPortForwarderTest, WhatTheGameSendsArrivesWholeAndInOrderThroughSmallBuffers)
{
    const std::string payload = Pattern(300'000);
    GameServer game([&](const int socket, const std::atomic<bool> &) { WriteAll(socket, payload); });
    HostPortForwarder ports(PortForwardLimits{.bufferBytes = 4096, .maxChunk = 1000});
    uint32_t stream = 0;
    ASSERT_EQ(ports.Open(game.port, stream), "");
    std::string got;
    bool closed = false;
    ASSERT_TRUE(WaitFor([&] {
        PortExchange exchange;
        if (!ports.Exchange(stream, {}, 1u << 20, exchange).empty())
        {
            return true;
        }
        EXPECT_LE(exchange.data.size(), 1000u) << "an answer carries at most maxChunk";
        got.append(exchange.data.begin(), exchange.data.end());
        closed = exchange.closed;
        return closed;
    }, 30000ms));
    EXPECT_TRUE(closed) << "the game closed after sending, and everything it sent was read";
    EXPECT_EQ(got.size(), payload.size());
    EXPECT_TRUE(got == payload);
}

TEST(HostPortForwarderTest, AGameThatDoesNotReadFillsTheWindowAndTheRestIsRefusedNotLost)
{
    GameServer game([&](const int, const std::atomic<bool> &stop) {
        Hold(stop);
    });
    HostPortForwarder ports(PortForwardLimits{.bufferBytes = 64 * 1024});
    uint32_t stream = 0;
    ASSERT_EQ(ports.Open(game.port, stream), "");
    const std::string chunk = Pattern(64 * 1024);
    uint64_t accepted = 0;
    bool full = false;
    // The kernel's buffers take some first; past them, the host's own buffer fills and takes no more
    for (int i = 0; i < 2000 && !full; ++i)
    {
        PortExchange exchange;
        ASSERT_EQ(ports.Exchange(stream, Bytes(chunk), 0, exchange), "");
        accepted += exchange.accepted;
        full = exchange.accepted < chunk.size() && exchange.window == 0;
    }
    EXPECT_TRUE(full) << "accepted " << accepted << " bytes and never refused any";
    PortExchange again;
    ASSERT_EQ(ports.Exchange(stream, Bytes(chunk), 0, again), "");
    EXPECT_EQ(again.accepted, 0u) << "a full window takes nothing: the client keeps the bytes and sends them later";
}

TEST(HostPortForwarderTest, TheBandwidthCapRefillsOverTime)
{
    const std::string payload = Pattern(5000);
    GameServer game([&](const int socket, const std::atomic<bool> &stop) {
        WriteAll(socket, payload);
        Hold(stop);
    });
    auto now = std::chrono::steady_clock::now();
    HostPortForwarder ports(PortForwardLimits{.bytesPerSecond = 1000}, [&] { return now; });
    uint32_t stream = 0;
    ASSERT_EQ(ports.Open(game.port, stream), "");
    ASSERT_TRUE(WaitFor([&] { return !ports.Ready().empty(); }));
    std::this_thread::sleep_for(50ms);

    PortExchange first;
    ASSERT_EQ(ports.Exchange(stream, {}, 1u << 20, first), "");
    EXPECT_EQ(first.data.size(), 1000u) << "a second's worth at most";
    PortExchange none;
    ASSERT_EQ(ports.Exchange(stream, {}, 1u << 20, none), "");
    EXPECT_TRUE(none.data.empty()) << "the budget is spent until time passes";
    now += 500ms;
    PortExchange half;
    ASSERT_EQ(ports.Exchange(stream, {}, 1u << 20, half), "");
    EXPECT_EQ(half.data.size(), 500u);
    now -= 10s;
    PortExchange backwards;
    ASSERT_EQ(ports.Exchange(stream, {}, 1u << 20, backwards), "");
    EXPECT_TRUE(backwards.data.empty()) << "a clock that went backwards refills nothing";
}

TEST(HostPortForwarderTest, ReadyListsStreamsWithBytesAndFollowClosesStreamsToAnotherPort)
{
    GameServer game([&](const int socket, const std::atomic<bool> &stop) {
        WriteAll(socket, "hello");
        Hold(stop);
    });
    HostPortForwarder ports;
    uint32_t stream = 0;
    ASSERT_EQ(ports.Open(game.port, stream), "");
    ASSERT_TRUE(WaitFor([&] { return ports.Ready() == std::vector<uint32_t>{stream}; }));
    ports.Follow(game.port);
    EXPECT_EQ(ports.Count(), 1u) << "the same port keeps its streams";
    ports.Follow(static_cast<uint16_t>(game.port == 1 ? 2 : 1));
    EXPECT_EQ(ports.Count(), 0u) << "the game moved: its streams go";
    uint32_t again = 0;
    ASSERT_EQ(ports.Open(game.port, again), "");
    ports.Follow(0);
    EXPECT_EQ(ports.Count(), 0u) << "nothing served: no streams";
    ASSERT_EQ(ports.Open(game.port, again), "");
    ports.CloseAll();
    EXPECT_EQ(ports.Count(), 0u);
}

// The commands, with a stand-in n2build that "serves" by reporting the game server's port and waiting
class PortCommandsOnAHostTest : public ::testing::Test
{
protected:
    PortCommandsOnAHostTest() : game(Echo())
    {
        const auto created = IO::CreateProject(folder.path / "game");
        EXPECT_TRUE(created);
        server.SetProject(folder.path / "game", *created);
        const fs::path script = folder.path / "fake-n2build.sh";
        std::ofstream(script) << "case \"$1\" in\n"
                                 "  run) echo '{\"type\":\"result\",\"ok\":true,\"output\":\"/x\",\"url\":\"http://127.0.0.1:"
                              << game.port << "/\",\"serving\":true}'; sleep 60 ;;\n"
                                              "esac\n";
        BuildTooling tooling;
        tooling.node = "/bin/sh";
        tooling.script = script;
        server.SetBuild(true, tooling, false);
    }

    /// BuildStart of the web target with serve, then waits for the port
    void Serve()
    {
        BufferWriter start;
        start.WriteString("web");
        start.WriteString("");
        start.WriteString("");
        start.WriteU8(1);
        const std::vector<uint8_t> frame = server.ExecuteCommand(static_cast<uint8_t>(CommandType::BuildStart), start.Release());
        ASSERT_FALSE(frame.empty());
        ASSERT_TRUE(WaitFor([&] {
            BufferWriter after;
            after.WriteU32(0);
            const std::vector<uint8_t> state = server.ExecuteCommand(static_cast<uint8_t>(CommandType::GetBuildState), after.Release());
            return std::string(state.begin(), state.end()).find("\"servePort\"") != std::string::npos;
        }));
    }

    void Cancel()
    {
        (void)server.ExecuteCommand(static_cast<uint8_t>(CommandType::BuildCancel), {});
        ASSERT_TRUE(WaitFor([&] {
            BufferWriter after;
            after.WriteU32(0);
            const std::vector<uint8_t> state = server.ExecuteCommand(static_cast<uint8_t>(CommandType::GetBuildState), after.Release());
            return std::string(state.begin(), state.end()).find("\"running\"") == std::string::npos;
        }));
    }

    TempDir folder;
    GameServer game;
    EditorServer server;
};

TEST_F(PortCommandsOnAHostTest, WithoutAServedGameNothingIsOpened)
{
    const PortAnswer open = Execute(server, CommandType::PortOpen);
    ASSERT_EQ(open.type, PortType);
    EXPECT_EQ(open.info.at("gate").get<std::string>(), "open");
    EXPECT_FALSE(open.info.at("ok").get<bool>());
    EXPECT_NE(open.info.at("error").get<std::string>().find("No game is being served"), std::string::npos);
    EXPECT_EQ(open.info.at("streams").get<int>(), 0);
}

TEST_F(PortCommandsOnAHostTest, AStreamReachesTheServedGameAndEndsWithIt)
{
    Serve();
    const PortAnswer open = Execute(server, CommandType::PortOpen);
    ASSERT_TRUE(open.info.at("ok").get<bool>()) << open.info.dump();
    const uint32_t stream = open.info.at("stream").get<uint32_t>();
    EXPECT_TRUE(open.data.empty());

    const PortAnswer sent = Execute(server, CommandType::PortData, DataPayload(stream, 0, "ping"));
    ASSERT_TRUE(sent.info.at("ok").get<bool>()) << sent.info.dump();
    EXPECT_EQ(sent.info.at("accepted").get<int>(), 4);
    EXPECT_FALSE(sent.info.at("closed").get<bool>());

    // Stream 0 only says which streams are ready
    ASSERT_TRUE(WaitFor([&] {
        const PortAnswer status = Execute(server, CommandType::PortData, DataPayload(0, 1000));
        return status.info.at("ready") == json::array({stream});
    }));
    const PortAnswer back = Execute(server, CommandType::PortData, DataPayload(stream, 1000));
    EXPECT_EQ(back.data, "ping");
    EXPECT_EQ(back.info.at("streams").get<int>(), 1);

    const PortAnswer closed = Execute(server, CommandType::PortClose, ClosePayload(stream));
    EXPECT_TRUE(closed.info.at("ok").get<bool>());
    EXPECT_EQ(closed.info.at("streams").get<int>(), 0);
    EXPECT_FALSE(Execute(server, CommandType::PortData, DataPayload(stream, 10)).info.at("ok").get<bool>());

    // A stream ends with the served build
    const PortAnswer another = Execute(server, CommandType::PortOpen);
    ASSERT_TRUE(another.info.at("ok").get<bool>());
    Cancel();
    const PortAnswer after = Execute(server, CommandType::PortData, DataPayload(another.info.at("stream").get<uint32_t>(), 10));
    EXPECT_FALSE(after.info.at("ok").get<bool>());
    EXPECT_EQ(after.info.at("streams").get<int>(), 0);
}

#endif
