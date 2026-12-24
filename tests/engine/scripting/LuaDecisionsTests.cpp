// Issue #563: StateMachine and BehaviourTree (docs/decisions.html). The library needs no engine: a state of its own runs it.

#include <gtest/gtest.h>

#include <string>

#include <sol/sol.hpp>

#include "engine/scripting/LuaDecisions.hpp"
#include "engine/scripting/LuaDeterministic.hpp"

using namespace N2Engine::Scripting;

namespace
{
    class LuaDecisionsTest : public ::testing::Test
    {
    protected:
        void SetUp() override
        {
            lua.open_libraries(sol::lib::base, sol::lib::math, sol::lib::string, sol::lib::table);
            InstallOrderedPairs(lua);
            InstallDecisions(lua);
            lua["describe"] = lua.registry()[kDescribeDecisions].get<sol::function>();
            Run(kHelpers);
        }

        void Run(const char *script)
        {
            const auto result = lua.safe_script(script, sol::script_pass_on_error);
            if (!result.valid())
            {
                const sol::error error = result;
                ADD_FAILURE() << error.what();
            }
        }

        // A script that notes what is called; `refused` gives the message of a call that fails
        static constexpr const char *kHelpers = R"lua(
            function script(fields)
                local self = fields or {}
                self.log = {}
                function self:Note(what) self.log[#self.log + 1] = what end
                function self:Took()
                    local all = table.concat(self.log, " ")
                    self.log = {}
                    return all
                end
                return self
            end
            function same(got, expected)
                if got ~= expected then
                    error("got '" .. tostring(got) .. "', expected '" .. tostring(expected) .. "'", 2)
                end
            end
            function refused(part, call, ...)
                local ok, message = pcall(call, ...)
                if ok or not string.find(message, part, 1, true) then
                    error("expected a refusal with '" .. part .. "', got " .. tostring(message), 2)
                end
            end
            function leaf(name, ...) -- gives these results one after another, then the last one again
                local results, at = { ... }, 0
                return { name = name, run = function(self)
                    self:Note(name)
                    at = at < #results and at + 1 or at
                    return results[at]
                end, enter = function(self) self:Note("+" .. name) end,
                    exit = function(self, how) self:Note("-" .. name .. ":" .. how) end }
            end
        )lua";

        sol::state lua;
    };
}

TEST_F(LuaDecisionsTest, SequencesAndSelectorsGoInOrderAndRememberWhereTheyWere)
{
    Run(R"lua(
        local self = script()
        local tree = BehaviourTree.New(self, { type = "sequence", leaf("a", true), leaf("b", "running", true), leaf("c", false) })
        same(tree:IsRunning(), false)
        same(tree:Update(0.1), "running")
        same(self:Took(), "+a a -a:success +b b")
        same(tree:IsRunning(), true)
        same(tree:Update(0.1), "failure")
        same(self:Took(), "b -b:success +c c -c:failure")
        same(tree:IsRunning(), false)

        self = script()
        tree = BehaviourTree.New(self, { type = "selector", leaf("a", nil), leaf("b", "failure"), leaf("c", "success"), leaf("d", true) })
        same(tree:Update(0.1), "success")
        same(self:Took(), "+a a -a:failure +b b -b:failure +c c -c:success")
    )lua");
}

TEST_F(LuaDecisionsTest, AReactiveOneAsksAgainAndStopsWhatRan)
{
    Run(R"lua(
        local self = script({ alarm = false })
        function self:Alarmed() return self.alarm end
        local tree = BehaviourTree.New(self, { type = "selector", reactive = true,
            { type = "sequence", { check = "Alarmed" }, leaf("flee", "running") },
            { type = "sequence", leaf("eat", "running") } })
        tree:Update(0.1)
        tree:Update(0.1)
        same(self:Took(), "+eat eat eat")
        self.alarm = true
        same(tree:Update(0.1), "running")
        same(self:Took(), "+flee flee -eat:aborted")
        tree:Stop()
        same(self:Took(), "-flee:aborted")
        same(tree:IsRunning(), false)

        -- A condition in front of something that runs
        self = script({ alarm = true })
        self.Alarmed = function(this) return this.alarm end
        tree = BehaviourTree.New(self, { type = "sequence", reactive = true, { check = "Alarmed" }, leaf("flee", "running") })
        tree:Update(0.1)
        self.alarm = false
        same(tree:Update(0.1), "failure")
        same(self:Took(), "+flee flee -flee:aborted")
    )lua");
}

TEST_F(LuaDecisionsTest, ParallelWaitsForAsManyAsItNeeds)
{
    Run(R"lua(
        local self = script()
        local tree = BehaviourTree.New(self, { type = "parallel", need = 2, leaf("a", true), leaf("b", "running"), leaf("c", "running", true) })
        same(tree:Update(0.1), "running")
        same(self:Took(), "+a a -a:success +b b +c c")
        same(tree:Update(0.1), "success")
        same(self:Took(), "b c -c:success -b:aborted")

        tree = BehaviourTree.New(self, { type = "parallel", leaf("a", "running"), leaf("b", false) })
        same(tree:Update(0.1), "failure")
        same(self:Took(), "+a a +b b -b:failure -a:aborted")
    )lua");
}

TEST_F(LuaDecisionsTest, TheOnesWithOneNodeChangeWhatItGives)
{
    Run(R"lua(
        local self = script()
        local function one(def) return BehaviourTree.New(self, def) end
        same(one({ type = "invert", leaf("a", true) }):Update(0.1), "failure")
        same(one({ type = "invert", leaf("a", false) }):Update(0.1), "success")
        same(one({ type = "invert", leaf("a", "running") }):Update(0.1), "running")
        same(one({ type = "succeed", leaf("a", false) }):Update(0.1), "success")
        self:Took()

        local tree = one({ type = "repeat", times = 2, leaf("a", true) })
        same(tree:Update(0.1), "running")
        same(tree:Update(0.1), "success")
        same(tree:Update(0.1), "running")
        tree = one({ type = "repeat", leaf("a", true, true, true, false) })
        for _ = 1, 3 do same(tree:Update(0.1), "running") end
        same(tree:Update(0.1), "failure")
    )lua");
}

TEST_F(LuaDecisionsTest, TimeIsCountedInWholeMicroseconds)
{
    Run(R"lua(
        local self = script()
        local function ticks(tree, wanted)
            for i = 1, 1000 do
                if tree:Update(1 / 60) == wanted then return i end
            end
        end
        local tree = BehaviourTree.New(self, { type = "wait", seconds = 1 })
        same(ticks(tree, "success"), 61) -- it begins to wait in the first
        same(ticks(tree, "success"), 61)
        same(BehaviourTree.New(self, { type = "wait", seconds = 0 }):Update(0.1), "success")

        tree = BehaviourTree.New(self, { type = "limit", seconds = 0.5, leaf("a", "running") })
        same(ticks(tree, "failure"), 31)
        same(string.sub(self:Took(), -10), "-a:aborted")

        tree = BehaviourTree.New(self, { type = "cooldown", seconds = 0.5, leaf("shoot", true) })
        same(tree:Update(0.1), "success")
        for _ = 1, 4 do same(tree:Update(0.1), "failure") end
        same(tree:IsRunning(), false)
        same(tree:Update(0.1), "success")
        same(self:Took(), "+shoot shoot -shoot:success +shoot shoot -shoot:success")
        refused("seconds", tree.Update, tree, -1)
        refused("seconds", tree.Update, tree, 0 / 0)
    )lua");
}

TEST_F(LuaDecisionsTest, AStateMachineGoesWhereItsWaysLead)
{
    Run(R"lua(
        local self = script({ sees = false, health = 10 })
        function self:Sees() return self.sees end
        local machine = StateMachine.New(self, {
            initial = "patrol",
            always = { { to = "dead", when = function(this) return this.health <= 0 end } },
            states = {
                patrol = {
                    enter = function(this, from) this:Note("+patrol:" .. tostring(from)) end,
                    update = function(this, dt) this:Note("walk") end,
                    exit = function(this, to) this:Note("-patrol:" .. tostring(to)) end,
                    go = { { to = "chase", when = "Sees" }, { to = "rest", after = 0.3 } },
                },
                chase = { update = function(this) if not this.sees then return "patrol" end end },
                rest = {},
                dead = { ends = "failure", enter = function(this) this:Note("+dead") end },
            },
        })
        same(machine:GetState(), nil)
        same(machine:Update(0.1), "running")
        same(self:Took(), "+patrol:nil walk")
        self.sees = true
        machine:Update(0.1)
        same(self:Took(), "-patrol:chase")
        same(machine:GetState(), "chase")
        self.sees = false
        machine:Update(0.1)
        same(self:Took(), "+patrol:chase")
        for _ = 1, 3 do machine:Update(0.1) end
        same(self:Took(), "walk walk -patrol:rest")
        machine:Update(0.25)
        same(machine:GetTimeInState(), 0.25)
        self.health = 0
        same(machine:Update(0.1), "failure")
        same(machine:Update(0.1), "failure")
        same(self:Took(), "+dead") -- once: always does not lead to the state it is in

        machine:Go("patrol")
        same(self:Took(), "+patrol:dead")
        machine:Stop()
        same(self:Took(), "-patrol:nil")
        same(machine:GetState(), nil)
        refused("no state 'fly'", machine.Go, machine, "fly")
    )lua");
}

TEST_F(LuaDecisionsTest, GoInsideAFunctionHappensWhenItHasReturned)
{
    Run(R"lua(
        local self = script()
        local machine
        machine = StateMachine.New(self, { initial = "a", states = {
            a = { enter = function(this) machine:Go("b") this:Note("a") end },
            b = { enter = function(this) this:Note("b") end, update = function(this) machine:Go("c") this:Note("still") end },
            c = { enter = function(this) this:Note("c") end },
            round = { enter = function() machine:Go("again") end },
            again = { enter = function() machine:Go("round") end },
        } })
        machine:Update(0.1)
        same(self:Took(), "a b still c")
        same(machine:GetState(), "c")
        refused("circle", machine.Go, machine, "round")
    )lua");
}

TEST_F(LuaDecisionsTest, AStateRunsATreeOrAMachineInside)
{
    Run(R"lua(
        local self = script({ hurt = false })
        local machine = StateMachine.New(self, {
            initial = "work",
            states = {
                work = {
                    exit = function(this) this:Note("-work") end,
                    tree = { type = "sequence", leaf("dig", "running", true), leaf("carry", "running", true) },
                    go = { { to = "fight", when = function(this) return this.hurt end }, { to = "rest", on = "success" } },
                },
                rest = { go = { { to = "work", after = 0.1 } } },
                fight = {
                    machine = {
                        initial = "aim",
                        states = {
                            aim = { go = { { to = "shoot", after = 0.1 } }, exit = function(this) this:Note("-aim") end },
                            shoot = { go = { { to = "won", after = 0.1 } } },
                            won = { ends = "success" },
                        },
                    },
                    go = { { to = "work", on = "end" } },
                },
            },
        })
        machine:Update(0.1)
        machine:Update(0.1)
        same(self:Took(), "+dig dig dig -dig:success +carry carry")
        same(machine:GetPath(), "work")
        self.hurt = true
        machine:Update(0.1)
        same(self:Took(), "-carry:aborted -work") -- the inside first
        same(machine:GetPath(), "fight/aim")
        machine:Update(0.1)
        same(self:Took(), "-aim")
        same(machine:GetPath(), "fight/shoot")
        self.hurt = false
        machine:Update(0.1)
        same(machine:GetState(), "work")
        machine:Update(0.1)
        machine:Update(0.1)
        same(machine:GetState(), "rest") -- its tree had ended
    )lua");
}

// What a rollback and a late joiner rely on: the text is all there is
TEST_F(LuaDecisionsTest, TheTextOfOneGoesOnInAnother)
{
    Run(R"lua(
        local function make(self)
            self.n = self.n or 0
            function self:Count() self.n = self.n + 1 return self.n % 7 == 0 or "running" end
            function self:Odd() return self.n % 2 == 1 end
            return StateMachine.New(self, {
                initial = "one",
                states = {
                    one = { go = { { to = "two", after = 0.35 } },
                        tree = { type = "parallel",
                            { type = "cooldown", seconds = 0.4, { type = "limit", seconds = 0.2, "Count" } },
                            { type = "repeat", times = 3, { type = "wait", seconds = 0.15 } },
                            { type = "selector", reactive = true, { check = "Odd" }, { type = "wait", seconds = 5 } } } },
                    two = { go = { { to = "one", on = "end" } },
                        machine = { initial = "in", states = {
                            ["in"] = { tree = { type = "repeat", "Count" }, go = { { to = "out", after = 0.5 } } },
                            out = { ends = "success" } } } },
                },
            }, "mind")
        end
        local self = script({ mind = "" })
        local machine = make(self)
        for tick = 1, 200 do
            local before, n = self.mind, self.n
            machine:Update(1 / 60)
            local after, m = self.mind, self.n
            same(#after > 0 and #after <= 128, true)

            -- A new one with that field does the same
            local other = script({ mind = before, n = n })
            local twin = make(other)
            twin:Update(1 / 60)
            same(other.mind, after)
            same(other.n, m)

            -- And this one, put back
            if tick % 5 == 0 then
                self.mind, self.n = before, n
                machine:Update(1 / 60)
                same(self.mind, after)
            end
        end
    )lua");
}

TEST_F(LuaDecisionsTest, ATextOfAnotherOneIsNotTaken)
{
    Run(R"lua(
        local self = script({ mind = "" })
        local tree = { type = "sequence", "Go", { type = "wait", seconds = 1 } }
        function self:Go() return true end
        local one = BehaviourTree.New(self, tree, "mind")
        one:Update(0.1)
        local text = self.mind
        for _, wrong in ipairs({ "x", "12", "5;9=1", "5;1=7", "5;1=99999999999999999999", "99999999999999999999;", ";", "5;1=2;" }) do
            same(one:Load(wrong), false)
            same(one:Save(), text)
            self.mind = wrong
            same(one:Update(0.1), "running") -- it begins again
        end
        self.mind = nil
        same(one:Update(0.1), "running")

        local machine = StateMachine.New(self, { initial = "a", states = { a = { tree = tree }, b = {} } })
        machine:Update(0.1)
        text = machine:Save()
        for _, wrong in ipairs({ "c@1", "a@1", "a@1{", "a@1{}x", "b@1{}", "a@{}", "@1", "a@1{9;9=9}" }) do
            same(machine:Load(wrong), false)
        end
        same(machine:Load(""), true)
        same(machine:GetState(), nil)
        same(machine:Load(text), true)
        same(machine:Save(), text)
    )lua");
}

TEST_F(LuaDecisionsTest, AWrongDefinitionIsRefusedWithThePlace)
{
    Run(R"lua(
        local self = script({ mind = "", Go = function() end, SerializableFields = { mind = { type = "string", replicated = true } } })
        local function tree(part, def) refused(part, BehaviourTree.New, self, def) end
        tree("a node is a table", 5)
        tree("needs a type, run or check", {})
        tree("no node type 'sequnce'", { type = "sequnce", "Go" })
        tree("no function 'Fly'", { type = "sequence", "Go", "Fly" })
        tree("node 3 (Fly)", { type = "sequence", "Go", "Fly" })
        tree("nodes under it", { type = "selector" })
        tree("one node under it, not 2", { type = "invert", "Go", "Go" })
        tree("no nodes under it", { run = "Go", "Go" })
        tree("seconds", { type = "wait" })
        tree("times", { type = "repeat", times = 0.5, "Go" })
        tree("need", { type = "parallel", need = 3, "Go", "Go" })
        tree("its name must be a string", { type = "wait", seconds = 1, name = 5 })
        local round = { type = "invert" }
        round[1] = round
        tree("more than 32 inside each other", round)
        tree("a check has no exit", { check = "Go", exit = "Go" })

        local function machine(part, def) refused(part, StateMachine.New, self, def) end
        machine("a table with states", {})
        machine("initial", { states = { a = {} } })
        machine("no state 'b'", { initial = "a", states = { a = { go = { { to = "b", after = 1 } } } } })
        machine("needs when, after or on", { initial = "a", states = { a = { go = { { to = "a" } } } } })
        machine("state 'a': enter", { initial = "a", states = { a = { enter = 5 } } })
        machine("letters", { initial = "a b", states = { ["a b"] = {} } })
        machine("state 'a': tree", { initial = "a", states = { a = { tree = { type = "wait" } } } })
        machine("not both", { initial = "a", states = { a = { tree = "Go", machine = {} } } })

        round = { initial = "a", states = { a = {} } }
        round.states.a.machine = round
        machine("more than 32 inside each other", round)

        refused("self", StateMachine.New, nil, {})
        refused("'other' must be a string field", BehaviourTree.New, self, "Go", "other")
        local one = BehaviourTree.New(self, function() return 5 end)
        refused("returned 5", one.Update, one, 0.1)
        one = StateMachine.New(self, { initial = "a", states = { a = { update = function() return "b" end } } })
        refused("returned b, which is no state", one.Update, one, 0.1)
        one = StateMachine.New(self, { initial = string.rep("long", 40), states = { [string.rep("long", 40)] = {} } }, "mind")
        refused("a replicated string holds 128", one.Update, one, 0.1)
    )lua");
}

TEST_F(LuaDecisionsTest, TheEditorIsToldWhatRuns)
{
    Run(R"lua(
        local self = script({ mind = "" })
        same(#describe(self), 0)
        StateMachine.New(self, { initial = "a", states = { a = {} } }, "mind") -- made again below: only the later one counts
        local machine = StateMachine.New(self, { initial = "a", states = {
            a = { go = { { to = "b", after = 1 } }, tree = { type = "sequence", leaf("dig", true), leaf("rest", "running"), leaf("eat", true) } },
            b = { ends = "success" } } }, "mind")
        BehaviourTree.New(self, leaf("alone", true))
        machine:Update(0.5)
        machine:Update(0.5)
        local all = describe(self)
        same(#all, 2)
        local one = all[1]
        same(one.kind .. one.field .. one.state .. one.seconds, "stateMachineminda0.5")
        same(one.states[1].name .. one.states[1].go[1] .. tostring(one.states[1].active), "abtrue")
        same(one.states[2].ends .. tostring(one.states[2].active) .. tostring(one.states[2].go), "successfalsenil")
        local nodes = one.states[1].inner.nodes
        same(#nodes, 4)
        same(nodes[1].type .. nodes[1].status .. nodes[1].parent, "sequencerunning0")
        same(nodes[2].name .. nodes[2].status .. nodes[2].parent, "digidle1") -- it ended in the update before
        same(nodes[3].name .. nodes[3].status, "restrunning")
        same(nodes[4].status, "idle")
        same(all[2].kind .. all[2].nodes[1].name, "behaviourTreealone")

        -- It does not keep the script alive
        local gone = setmetatable({}, { __mode = "k" })
        gone[self] = true
        self, machine, all, one, nodes = nil, nil, nil, nil, nil
        collectgarbage()
        same(next(gone), nil)
    )lua");
}
