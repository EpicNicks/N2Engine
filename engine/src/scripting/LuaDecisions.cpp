// StateMachine and BehaviourTree (docs/decisions.html), in Lua. What runs is described by plain tables; what a running one
// remembers is a few whole numbers, so that it fits into one replicated string field and a rollback puts it back.

#include "engine/scripting/LuaDecisions.hpp"

#include <string>

namespace N2Engine::Scripting
{
    namespace
    {
        // In two parts: MSVC takes no string literal over 16 KB
        constexpr const char *kTreeSource = R"lua(
local type, error, pairs, next, tostring = type, error, pairs, next, tostring
local orderedPairs, remove = Ordered.pairs, table.remove
local setmetatable, getmetatable, mathType, tointeger = setmetatable, getmetatable, math.type, math.tointeger
local floor, concat, tonumber = math.floor, table.concat, tonumber
local format, match, gmatch = string.format, string.match, string.gmatch

local SUCCESS, FAILURE, RUNNING = 1, 2, 3
local names = { "success", "failure", "running" }

local function fail(message, ...)
    error(format(message, ...), 0)
end

-- Time is counted in whole microseconds: adding them gives the same on every machine, and they are short to write
local function micros(seconds, what)
    if type(seconds) ~= "number" or not (seconds >= 0 and seconds <= 1e9) then
        fail("%s must be a number of seconds from 0 on, not %s", what, tostring(seconds))
    end
    return floor(seconds * 1000000 + 0.5)
end

-- A function, or the name of a method of the script. Named ones are looked up at each call, so a reloaded script's are new.
local function checkCall(of, value, what)
    if type(value) == "string" then
        if type(of[value]) ~= "function" then
            fail("%s: the script has no function '%s'", what, value)
        end
    elseif type(value) ~= "function" then
        fail("%s must be a function or the name of one of the script's, not %s", what, type(value))
    end
end

local function call(of, value, ...)
    if type(value) == "string" then
        return of[value](of, ...)
    end
    return value(of, ...)
end

-- A script's own table of what it runs, for the editor
local running = setmetatable({}, { __mode = "k" })

local function register(of, one)
    local list = running[of]
    if not list then
        list = {}
        running[of] = list
    end
    for i = #list, 1, -1 do
        if list[i].field == one.field then
            remove(list, i) -- made again, by a script that attached again
        end
    end
    list[#list + 1] = one
end

-- ----- Keeping the state in a field of the script -----

local kLongest = 128 -- what a replicated string holds

local function isReplicated(of, field)
    local declared = type(of.SerializableFields) == "table" and of.SerializableFields[field]
    return type(declared) == "table" and declared.replicated == true
end

local function checkField(of, field, who)
    if field == nil then
        return
    end
    if type(field) ~= "string" or type(of[field]) ~= "string" then
        fail("%s: '%s' must be a string field of the script (SerializableFields = { %s = { type = \"string\", default = \"\", "
            .. "replicated = true } })", who, tostring(field), tostring(field))
    end
end

-- Somebody else wrote the field, such as a rollback: that is the state now
local function takeField(one)
    local field = one.field
    if field then
        local text = one.of[field]
        if text ~= one.written and not one:Load(type(text) == "string" and text or "") then
            one:Load("")
        end
    end
end

local function giveField(one)
    local field = one.field
    if field then
        local text = one:Save()
        if #text > kLongest and #text ~= one.told and isReplicated(one.of, field) then
            one.told = #text
            fail("the state in '%s' takes %d bytes, and a replicated string holds %d: use shorter names, or two of them", field,
                #text, kLongest)
        end
        one.written = text
        one.of[field] = text
    end
end

-- ----- Behaviour trees -----

local kinds = {
    sequence = true, selector = true, parallel = true,
    invert = "one", succeed = "one", ["repeat"] = "one", cooldown = "one", limit = "one",
    wait = false, run = false, check = false,
}

-- A definition in a definition in a definition: a table that has itself in it would never end
local kDeepest = 32

local function checkDepth(depth, where)
    if depth > kDeepest then
        fail("%s: more than %d inside each other", where, kDeepest)
    end
end

local function compileNode(nodes, def, parent, of, where, depth)
    checkDepth(depth, where)
    if type(def) == "string" or type(def) == "function" then
        def = { run = def }
    elseif type(def) ~= "table" then
        fail("%s: a node is a table, a function or the name of one, not %s", where, type(def))
    end
    local kind = def.type or (def.run ~= nil and "run") or (def.check ~= nil and "check") or nil
    local childs = kinds[kind]
    if childs == nil then
        fail("%s: %s", where, kind == nil and "a node needs a type, run or check" or "there is no node type '" .. tostring(kind) .. "'")
    end
    local node = { id = #nodes + 1, kind = kind, def = def, parent = parent }
    nodes[node.id] = node
    if def.name ~= nil and type(def.name) ~= "string" then
        fail("%s, node %d (%s): its name must be a string", where, node.id, kind)
    end
    node.name = def.name or (type(def[kind]) == "string" and def[kind]) or nil
    where = format("%s, node %d (%s)", where, node.id, node.name or kind)
    for i = 1, #def do
        if not childs then
            fail("%s: it can have no nodes under it", where)
        end
        node[i] = compileNode(nodes, def[i], node.id, of, where, depth + 1)
    end
    if childs == "one" and #node ~= 1 then
        fail("%s: it needs one node under it, not %d", where, #node)
    elseif childs == true and #node == 0 then
        fail("%s: it needs nodes under it", where)
    end
    if kind == "run" or kind == "check" then
        node.call = def[kind]
        checkCall(of, node.call, where)
        for _, also in pairs({ "enter", "exit" }) do
            if def[also] ~= nil then
                if kind == "check" then
                    fail("%s: a check has no %s", where, also)
                end
                checkCall(of, def[also], where .. ": " .. also)
            end
        end
    elseif kind == "wait" or kind == "cooldown" or kind == "limit" then
        node.micros = micros(def.seconds, where .. ": seconds")
    elseif kind == "repeat" then
        node.times = def.times
        if node.times ~= nil and (mathType(node.times) ~= "integer" or node.times < 1) then
            fail("%s: times must be a whole number from 1 on", where)
        end
    elseif kind == "parallel" then
        node.need = def.need or #node
        if mathType(node.need) ~= "integer" or node.need < 1 or node.need > #node then
            fail("%s: need must be a whole number from 1 to %d, the nodes under it", where, #node)
        end
        if #node > 30 then
            fail("%s: at most 30 nodes", where)
        end
    end
    return node
end

-- Ends what runs in the node and under it, the innermost first
local function abort(tree, node)
    local memory = tree.memory
    local had = memory[node.id]
    if had == nil then
        return
    end
    local kind = node.kind
    if kind == "cooldown" then
        if had >= 0 then
            return -- it waits, and goes on doing so
        end
        abort(tree, node[1])
        memory[node.id] = tree.clock + node.micros
        return
    end
    for i = 1, #node do
        abort(tree, node[i])
    end
    memory[node.id] = nil
    if kind == "run" and node.def.exit then
        call(tree.of, node.def.exit, "aborted")
    end
end

local visit

local steps = {}

function steps.run(tree, node, dt)
    local def, of, memory = node.def, tree.of, tree.memory
    if memory[node.id] == nil then
        memory[node.id] = 1
        if def.enter then
            call(of, def.enter, def)
        end
    end
    local result = call(of, node.call, dt, def)
    if result == "running" then
        return RUNNING
    elseif result == true or result == "success" then
        result = SUCCESS
    elseif not result or result == "failure" then
        result = FAILURE
    else
        fail("node %d (%s) returned %s: it must be true or \"success\", false, nil or \"failure\", or \"running\"", node.id,
            node.name or node.kind, tostring(result))
    end
    memory[node.id] = nil
    if def.exit then
        call(of, def.exit, names[result])
    end
    return result
end

function steps.check(tree, node, dt)
    return call(tree.of, node.call, dt, node.def) and SUCCESS or FAILURE
end

-- A sequence goes on while they succeed, a selector while they fail
local function inOrder(goesOn)
    return function(tree, node, dt)
        local memory, id = tree.memory, node.id
        local before = memory[id]
        for i = node.def.reactive and 1 or before or 1, #node do
            local result = visit(tree, node[i], dt)
            if result ~= goesOn then
                if before and before ~= i then
                    abort(tree, node[before]) -- an earlier one decides now
                end
                memory[id] = result == RUNNING and i or nil
                return result
            end
            if before == i then
                before = nil
            end
        end
        if before then
            abort(tree, node[before])
        end
        memory[id] = nil
        return goesOn
    end
end
steps.sequence = inOrder(SUCCESS)
steps.selector = inOrder(FAILURE)

-- What each has come to: two bits a node
function steps.parallel(tree, node, dt)
    local memory, id = tree.memory, node.id
    local ended = memory[id] or 0
    local won, lost = 0, 0
    for i = 1, #node do
        local shift = 2 * (i - 1)
        local result = ended >> shift & 3
        if result == 0 then
            result = visit(tree, node[i], dt)
            if result ~= RUNNING then
                ended = ended | result << shift
            end
        end
        won = won + (result == SUCCESS and 1 or 0)
        lost = lost + (result == FAILURE and 1 or 0)
    end
    if won < node.need and lost <= #node - node.need then
        memory[id] = ended
        return RUNNING
    end
    for i = 1, #node do
        abort(tree, node[i])
    end
    memory[id] = nil
    return won >= node.need and SUCCESS or FAILURE
end

local function wrapped(change)
    return function(tree, node, dt)
        local result = visit(tree, node[1], dt)
        tree.memory[node.id] = result == RUNNING and 1 or nil
        return change[result]
    end
end
steps.invert = wrapped({ FAILURE, SUCCESS, RUNNING })
steps.succeed = wrapped({ SUCCESS, SUCCESS, RUNNING })

steps["repeat"] = function(tree, node, dt)
    local memory, id = tree.memory, node.id
    local done = memory[id] or 0
    local result = visit(tree, node[1], dt)
    if result == SUCCESS then
        done = done + 1
        result = done == node.times and SUCCESS or RUNNING
        if not node.times then
            done = 0
        end
    end
    memory[id] = result == RUNNING and done or nil
    return result
end

function steps.wait(tree, node)
    local memory, id = tree.memory, node.id
    local since = memory[id]
    if since == nil then
        since = tree.clock
        memory[id] = since
    end
    if tree.clock - since < node.micros then
        return RUNNING
    end
    memory[id] = nil
    return SUCCESS
end

-- Its memory is -1 while the node under it runs, then the time from which it may again
function steps.cooldown(tree, node, dt)
    local memory, id = tree.memory, node.id
    local ready = memory[id]
    if ready and ready >= 0 and tree.clock < ready then
        return FAILURE
    end
    local result = visit(tree, node[1], dt)
    memory[id] = result == RUNNING and -1 or tree.clock + node.micros
    return result
end

function steps.limit(tree, node, dt)
    local memory, id = tree.memory, node.id
    local since = memory[id]
    if since == nil then
        since = tree.clock
        memory[id] = since
    end
    if tree.clock - since >= node.micros and node.micros > 0 then
        abort(tree, node[1])
        memory[id] = nil
        return FAILURE
    end
    local result = visit(tree, node[1], dt)
    if result ~= RUNNING then
        memory[id] = nil
    end
    return result
end

function visit(tree, node, dt)
    local result = steps[node.kind](tree, node, dt)
    tree.seen[node.id] = tree.round * 4 + result
    return result
end

local Tree = {}
Tree.__index = Tree
Tree.__name = "BehaviourTree"

local function newTree(of, def, where, depth)
    local nodes = {}
    compileNode(nodes, def, 0, of, where, depth or 1)
    return setmetatable({ of = of, nodes = nodes, memory = {}, clock = 0, seen = {}, round = 0 }, Tree)
end

local function advanceTree(tree, dt)
    tree.clock = tree.clock + micros(dt, "the time that Update gets")
    tree.round = tree.round + 1
    return visit(tree, tree.nodes[1], dt)
end

function Tree:Update(dt)
    takeField(self)
    local result = advanceTree(self, dt)
    giveField(self)
    return names[result]
end

function Tree:Stop()
    takeField(self)
    abort(self, self.nodes[1])
    giveField(self)
end

function Tree:IsRunning()
    takeField(self)
    local root = self.memory[1]
    return root ~= nil and not (self.nodes[1].kind == "cooldown" and root >= 0)
end

-- "clock;id=value,id=value": empty before the first Update
function Tree:Save()
    if self.clock == 0 and next(self.memory) == nil then
        return ""
    end
    local parts = {}
    for id = 1, #self.nodes do
        local value = self.memory[id]
        if value then
            parts[#parts + 1] = format("%d=%d", id, value)
        end
    end
    return format("%d;%s", self.clock, concat(parts, ","))
end

function Tree:Load(text)
    local clock, rest = match(text, "^(%d+);([%d=,%-]*)$")
    if text ~= "" and not tointeger(tonumber(clock or "")) then
        return false
    end
    local memory = {}
    for id, value in gmatch(rest or "", "(%d+)=(%-?%d+)") do
        id, value = tointeger(tonumber(id)), tointeger(tonumber(value))
        local node = id and self.nodes[id]
        if not node or not value or ((node.kind == "sequence" or node.kind == "selector") and not node[value]) then
            return false -- of another tree
        end
        memory[id] = value
    end
    self.memory = memory
    self.clock = tointeger(tonumber(clock or "0"))
    self.written = text
    return true
end

function Tree:Describe()
    local nodes = {}
    for i, node in pairs(self.nodes) do
        local seen = self.seen[i]
        local isNow = seen and seen // 4 == self.round
        nodes[i] = { type = node.kind, name = node.name, parent = node.parent,
            status = isNow and names[seen & 3] or "idle" }
    end
    return { kind = "behaviourTree", field = self.field, nodes = nodes }
end
)lua";

        constexpr const char *kMachineSource = R"lua(
-- ----- State machines -----

local Machine = {}
Machine.__index = Machine
Machine.__name = "StateMachine"

local newMachine

local function checkWays(of, ways, states, where)
    if ways == nil then
        return {}
    end
    if type(ways) ~= "table" then
        fail("%s must be a list of tables", where)
    end
    local list = {}
    for i = 1, #ways do
        local way = ways[i]
        local at = format("%s, entry %d", where, i)
        if type(way) ~= "table" or type(way.to) ~= "string" then
            fail("%s: it needs a to, the name of a state", at)
        elseif type(states[way.to]) ~= "table" then
            fail("%s: there is no state '%s'", at, way.to)
        elseif way.when == nil and way.after == nil and way.on == nil then
            fail("%s: it needs when, after or on", at)
        elseif way.on ~= nil and way.on ~= "success" and way.on ~= "failure" and way.on ~= "end" then
            fail("%s: on must be \"success\", \"failure\" or \"end\"", at)
        end
        if way.when ~= nil then
            checkCall(of, way.when, at .. ": when")
        end
        list[i] = { to = way.to, when = way.when, on = way.on, after = way.after and micros(way.after, at .. ": after") }
    end
    return list
end

function newMachine(of, def, where, depth)
    depth = depth or 1
    checkDepth(depth, where)
    if type(def) ~= "table" or type(def.states) ~= "table" then
        fail("%s: a state machine is a table with states", where)
    elseif type(def.initial) ~= "string" or type(def.states[def.initial]) ~= "table" then
        fail("%s: initial must be the name of one of its states", where)
    end
    local states, order = {}, {}
    for name, state in orderedPairs(def.states) do
        if type(name) ~= "string" or not match(name, "^[%w_%-]+$") then
            fail("%s: the name of a state is letters, digits, _ and -, not '%s'", where, tostring(name))
        elseif type(state) ~= "table" then
            fail("%s: state '%s' must be a table", where, name)
        end
        local at = format("%s, state '%s'", where, name)
        for _, key in pairs({ "enter", "update", "exit" }) do
            if state[key] ~= nil then
                checkCall(of, state[key], at .. ": " .. key)
            end
        end
        if state.ends ~= nil and state.ends ~= "success" and state.ends ~= "failure" then
            fail("%s: ends must be \"success\" or \"failure\"", at)
        elseif state.tree ~= nil and state.machine ~= nil then
            fail("%s: it can have a tree or a machine, not both", at)
        end
        states[name] = {
            name = name, def = state, ways = checkWays(of, state.go, def.states, at .. ": go"),
            inner = (state.tree ~= nil and newTree(of, state.tree, at .. ": tree", depth + 1))
                or (state.machine ~= nil and newMachine(of, state.machine, at .. ": machine", depth + 1)) or nil,
        }
        order[#order + 1] = name
    end
    return setmetatable({ of = of, states = states, order = order, initial = def.initial,
        always = checkWays(of, def.always, def.states, where .. ": always"), elapsed = 0 }, Machine)
end

local function leave(machine, to)
    local state = machine.states[machine.state]
    if state then
        if state.inner then
            if getmetatable(state.inner) == Machine then
                leave(state.inner, nil)
            else
                abort(state.inner, state.inner.nodes[1])
            end
        end
        if state.def.exit then
            call(machine.of, state.def.exit, to)
        end
    end
    machine.state = nil
end

-- A state's enter can ask for another one
local function change(machine, to)
    for _ = 1, 16 do
        local from = machine.state
        leave(machine, to)
        local state = machine.states[to]
        machine.state = to
        machine.elapsed = 0
        machine.pending = nil
        if state.inner then
            state.inner:Load("")
        end
        if state.def.enter then
            call(machine.of, state.def.enter, from)
        end
        to = machine.pending
        if to == nil then
            return
        end
    end
    fail("the state machine went through 16 states at once: their enter functions send it round in a circle")
end

local function wayOut(machine, ways, ended)
    for i = 1, #ways do
        local way = ways[i]
        if way.to ~= machine.state or ways ~= machine.always then
            if (way.on == nil and ended == nil or way.on ~= nil and (way.on == ended or way.on == "end" and ended ~= nil))
                and (way.after == nil or machine.elapsed >= way.after)
                and (way.when == nil or call(machine.of, way.when)) then
                return way.to
            end
        end
    end
end

-- "success" or "failure" once it is in a state that ends it
local function advanceMachine(machine, dt)
    machine.busy = true
    if machine.state == nil then
        change(machine, machine.initial)
    else
        machine.elapsed = machine.elapsed + micros(dt, "the time that Update gets")
        local to = wayOut(machine, machine.always) or wayOut(machine, machine.states[machine.state].ways)
        if to then
            change(machine, to)
        end
    end
    local state = machine.states[machine.state]
    local to
    if state.def.update then
        to = call(machine.of, state.def.update, dt)
        if to ~= nil and (type(to) ~= "string" or not machine.states[to]) then
            fail("the update of state '%s' returned %s, which is no state", state.name, tostring(to))
        end
    end
    to = machine.pending or to
    if to == nil and state.inner then
        local ended
        if getmetatable(state.inner) == Machine then
            ended = advanceMachine(state.inner, dt)
        else
            local result = advanceTree(state.inner, dt)
            ended = result ~= RUNNING and names[result] or nil
        end
        to = machine.pending or (ended and (wayOut(machine, machine.always, ended) or wayOut(machine, state.ways, ended)))
    end
    if to then
        change(machine, to)
    end
    machine.busy = false
    return machine.states[machine.state].def.ends
end

function Machine:Update(dt)
    takeField(self)
    local ended = advanceMachine(self, dt)
    giveField(self)
    return ended or "running"
end

function Machine:Go(name)
    if type(name) ~= "string" or not self.states[name] then
        fail("there is no state '%s'", tostring(name))
    end
    if self.busy then
        self.pending = name -- when the function that asks has returned
        return
    end
    takeField(self)
    self.busy = true
    change(self, name)
    self.busy = false
    giveField(self)
end

function Machine:Stop()
    takeField(self)
    leave(self, nil)
    self.elapsed = 0
    giveField(self)
end

function Machine:GetState()
    takeField(self)
    return self.state
end

-- With the states of the machines inside: "fight/reload"
function Machine:GetPath()
    takeField(self)
    local path, one = self.state, self
    while one.state and one.states[one.state].inner and getmetatable(one.states[one.state].inner) == Machine do
        one = one.states[one.state].inner
        path = one.state and path .. "/" .. one.state or path
    end
    return path
end

function Machine:GetTimeInState()
    takeField(self)
    return self.elapsed / 1000000
end

-- "state@elapsed" and, for one with something inside, "{...}"
function Machine:Save()
    if self.state == nil then
        return ""
    end
    local inner = self.states[self.state].inner
    local text = format("%s@%d", self.state, self.elapsed)
    return inner and format("%s{%s}", text, inner:Save()) or text
end

function Machine:Load(text)
    self.busy = false
    self.pending = nil
    if text == "" then
        self.state = nil
        self.elapsed = 0
        self.written = ""
        return true
    end
    local name, elapsed, rest = match(text, "^([%w_%-]+)@(%d+)(.*)$")
    local state = name and self.states[name]
    elapsed = tointeger(tonumber(elapsed or ""))
    if not state or not elapsed then
        return false
    end
    if state.inner then
        local within = match(rest, "^{(.*)}$")
        if not within or not state.inner:Load(within) then
            return false
        end
    elseif rest ~= "" then
        return false
    end
    self.state = name
    self.elapsed = elapsed
    self.written = text
    return true
end

function Machine:Describe()
    local states = {}
    for i, name in pairs(self.order) do
        local state = self.states[name]
        local go
        for n, way in pairs(state.ways) do
            go = go or {}
            go[n] = way.to
        end
        states[i] = { name = name, active = name == self.state, go = go, ends = state.def.ends,
            inner = state.inner and state.inner:Describe() }
    end
    return { kind = "stateMachine", field = self.field, state = self.state, seconds = self.elapsed / 1000000, states = states }
end

local function maker(make, who)
    return function(of, def, field)
        if type(of) ~= "table" then
            error(who .. ".New: the first argument is the script (self), not " .. type(of), 2)
        end
        checkField(of, field, who .. ".New")
        local one = make(of, def, who .. ".New")
        one.field = field
        register(of, one)
        return one
    end
end

StateMachine = { New = maker(newMachine, "StateMachine") }
BehaviourTree = { New = maker(newTree, "BehaviourTree") }

return function(of)
    local list = {}
    for i, one in pairs(running[of] or {}) do
        takeField(one)
        list[i] = one:Describe()
    end
    return list
end
)lua";
    }

    void InstallDecisions(sol::state_view lua)
    {
        const sol::protected_function_result result = lua.safe_script(std::string(kTreeSource) + kMachineSource, "=decisions");
        lua.registry()[kDescribeDecisions] = result.get<sol::function>();
    }
}
