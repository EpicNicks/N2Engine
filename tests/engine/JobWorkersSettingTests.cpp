// The project setting jobs.workers (issue #563, docs/entities.html#jobs): how it is read, and that applying it only checks it.
// Application::Init gives it to WorkerPool::SetSharedWorkers, which tests never call: the pool is one for the process.

#include <gtest/gtest.h>

#include <optional>
#include <set>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "engine/ProjectSettings.hpp"
#include "engine/jobs/WorkerPool.hpp"

using namespace N2Engine;
using nlohmann::json;

TEST(JobWorkersSettingTest, ReadsANumberOrAuto)
{
    std::vector<std::string> problems;
    EXPECT_EQ(ReadJobWorkers(json{{"jobs", {{"workers", 0}}}}, &problems), 0u);
    EXPECT_EQ(ReadJobWorkers(json::parse(R"({"jobs": {"workers": 3}})"), &problems), 3u);
    EXPECT_EQ(ReadJobWorkers(json{{"jobs", {{"workers", 64}}}}, &problems), 64u);
    for (const json &unset : {json::object(), json::array(), json{{"jobs", 3}}, json{{"jobs", json::object()}},
                              json{{"jobs", {{"workers", nullptr}}}}, json{{"jobs", {{"workers", "auto"}}}}})
    {
        EXPECT_EQ(ReadJobWorkers(unset, &problems), std::nullopt) << unset.dump();
    }
    EXPECT_TRUE(problems.empty());
}

TEST(JobWorkersSettingTest, AnythingElseIsAWarningAndMeansAuto)
{
    for (const json &bad : {json(-1), json(65), json(2.0), json("4"), json(true), json::object()})
    {
        const json jobs{{"workers", bad}};
        std::vector<std::string> problems;
        EXPECT_EQ(ReadJobWorkers(json{{"jobs", jobs}}, &problems), std::nullopt) << bad.dump();
        ASSERT_EQ(problems.size(), 1u) << bad.dump();
        EXPECT_NE(problems[0].find("jobs.workers"), std::string::npos);
        EXPECT_EQ(ApplyProjectSettings(json{{"jobs", jobs}}, std::set<std::string>{"jobs"}), problems);
    }
    EXPECT_TRUE(ApplyProjectSettings(json{{"jobs", {{"workers", 2}}}}, std::set<std::string>{"jobs"}).empty());
    EXPECT_EQ(ApplyProjectSettings(json{{"jobs", 5}}, std::set<std::string>{"jobs"}).size(), 1u);
}

TEST(JobWorkersSettingTest, ThePoolInUseKeepsItsWorkers)
{
    const unsigned workers = Jobs::WorkerPool::Shared().WorkerCount();
    EXPECT_FALSE(Jobs::WorkerPool::SetSharedWorkers(workers + 1));
    EXPECT_EQ(Jobs::WorkerPool::Shared().WorkerCount(), workers);
}
