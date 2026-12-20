local _G = _G

local _I = Ext._Internal

-- Candidate payloads belong to the caller. Fit policy is expressed by the
-- evaluator, so the same search can use mesh, bounds or gameplay clearance.
Ext.Math.FitPlacement = function (reference, candidates, evaluate, minimumImprovement)
    local best = reference
    local bestScore, bestMeasurement = evaluate(reference)
    local baseline = bestScore or math.huge
    bestScore = baseline
    local improvement = minimumImprovement or 0
    for _, candidate in ipairs(candidates) do
        local score, measurement = evaluate(candidate)
        if score and score < bestScore and score + improvement < baseline then
            best, bestScore, bestMeasurement = candidate, score, measurement
        end
    end
    return best, bestMeasurement, bestScore
end

do
    local function copy(values)
        return {table.unpack(values)}
    end

    local function advance(value, velocity, target, dt, rate, decay)
        local remaining = 0
        for i = 1, #value do
            local difference = value[i] - target[i]
            local momentum = velocity[i] + rate * difference
            value[i] = target[i] + (difference + momentum * dt) * decay
            velocity[i] = (velocity[i] - rate * momentum * dt) * decay
            remaining = remaining + math.abs(value[i] - target[i]) + math.abs(velocity[i]) / rate
        end
        return remaining
    end

    Ext.Math.TargetTransformSpring = function (state, position, rotation, rate)
        if rate ~= nil then
            assert(type(rate) == "number" and rate > 0 and rate < math.huge, "spring rate must be finite and positive")
        end
        local targetRotation = Ext.Math.QuatNormalize(rotation)
        if not state then
            return {
                rate = rate or 21, settled = true,
                position = copy(position), rotation = copy(targetRotation),
                linear = {0, 0, 0}, angular = {0, 0, 0, 0},
                goalPosition = copy(position), goalRotation = targetRotation
            }
        end
        state.rate = rate or state.rate
        if Ext.Math.QuatDot(state.rotation, targetRotation) < 0 then
            for i = 1, 4 do targetRotation[i] = -targetRotation[i] end
        end
        local delta = 0
        for i = 1, 3 do delta = delta + math.abs(state.goalPosition[i] - position[i]) end
        for i = 1, 4 do delta = delta + math.abs(state.goalRotation[i] - targetRotation[i]) end
        if delta > 1e-5 then
            state.goalPosition, state.goalRotation = copy(position), targetRotation
            state.settled = false
        end
        return state
    end

    Ext.Math.StepTransformSpring = function (state, dt)
        assert(type(dt) == "number" and dt >= 0 and dt < math.huge, "spring step must be finite and nonnegative")
        if not state.settled then
            local rate = state.rate
            local decay = math.exp(-rate * dt)
            local distance = advance(state.position, state.linear, state.goalPosition, dt, rate, decay)
            local angle = advance(state.rotation, state.angular, state.goalRotation, dt, rate, decay)
            state.settled = distance < .00015 and angle < .00025
            if state.settled then
                state.position, state.rotation = copy(state.goalPosition), copy(state.goalRotation)
                state.linear, state.angular = {0, 0, 0}, {0, 0, 0, 0}
            end
        end
        return copy(state.position), Ext.Math.QuatNormalize(state.rotation), state.settled
    end
end

Mods = {}

_I._PublishedLocalEvents = {
    -- Thrown by Log module
    "Log"
}

_I._DoStartup = function ()
    _I.EventManager:RegisterEvents()
end

_I._LoadBootstrap = function (path, modTable)
    _I.ModLoader:LoadBootstrap(path, modTable)
end

-- Helper for dumping variables in console
Ext.DumpExport = function (val)
    local opts = {
        Beautify = true,
        StringifyInternalTypes = true,
        IterateUserdata = true,
        AvoidRecursion = true
    }
    return Ext.Json.Stringify(val, opts)
end

Ext.Dump = function (val)
    Ext.Log.Print(Ext.DumpExport(val))
end

Ext.DumpShallow = function (val)
    local opts = {
        Beautify = true,
        StringifyInternalTypes = true,
        IterateUserdata = true,
        AvoidRecursion = true,
        LimitDepth = 1,
        LimitArrayElements = 3
    }
    Ext.Log.Print(Ext.Json.Stringify(val, opts))
end

Ext.Utils.LoadTestLibrary = function ()
    local env = {}
    env._G = env
    setmetatable(env, {__index = _G})
    Ext.Test = env

    if Ext.IsServer() then
        Ext.Utils.Include(nil, "builtin://Tests/ServerTestRunner.lua", env)
    else
        Ext.Utils.Include(nil, "builtin://Tests/ClientTestRunner.lua", env)
    end
end

Ext.OnNextTick = function (fun)
    Ext.Events.Tick:Subscribe(fun, {Once = true})
end

-- v20 compatibility wrappers for Ext.Utils.Print{x}
Ext.Utils.Print = function (...)
    Ext.Log.Print(...)
end
Ext.Utils.PrintWarning = function (...)
    Ext.Log.PrintWarning(...)
end
Ext.Utils.PrintError = function (...)
    Ext.Log.PrintError(...)
end

-- Global helper aliases for Ext.Dump, Ext.Log.Print
_D = Ext.Dump
_DS = Ext.DumpShallow
_P = Ext.Log.Print
_PW = Ext.Log.PrintWarning
_PE = Ext.Log.PrintError
Print = Ext.Log.Print
print = Ext.Log.Print

require = function (name)
    if string.sub(name, -4) == ".lua" then
        -- Name is already a path (backwards compatibility with v21)
        return Ext.Require(name)
    else
        -- Convert module name to .lua path
        return Ext.Require(string.gsub(name, "%.", "/") .. ".lua")
    end
end

-- Backwards compatibility with v3
Ext.Definition = Ext.StaticData
Ext.Utils.Round = Ext.Math.Round
Ext.Utils.Random = Ext.Math.Random

-- Backwards compatibility with v21 beta
Ext.Entity.GetTile = Ext.Level.GetTile
Ext.Entity.GetEntitiesOnTile = Ext.Level.GetEntitiesOnTile

-- Backwards compatibility with v23
Ext.Utils.MonotonicTime = Ext.Timer.MonotonicTime
Ext.Utils.MicrosecTime = Ext.Timer.MicrosecTime
Ext.Utils.GameTime = Ext.Timer.GameTime

-- New table lib aliases
table.find = Ext.Table.Find
