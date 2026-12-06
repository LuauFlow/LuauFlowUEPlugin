--!strict
-- Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
local Core = require("@luauflow-gen/Core.buffer.gen")
local Entity = require("@luauflow/entity")
local Inbound = require("@luauflow/inbound")
local ActorGAS = require("@luauflow-actor-gas/Generated/ActorGAS.buffer.gen")
local Scheduler = require("@luauflow/scheduler")
local Schema = require("@luauflow/schema")
local Wire = require("@luauflow/wire")

type Context = Entity.EntityContext
type Protocol = typeof(require("@luauflow-actor-gas/Generated/ActorGAS.buffer.gen"))

local GAS = { Result = Core.ActionResult }

local function protocol(): Protocol?
    return Schema.protocol("ActorGAS") :: any
end

local function writeFinished(ctx: Context, result: number, reasonTag: number?, outcomeCode: number?): boolean
    local actorGAS = protocol()
    return actorGAS ~= nil and actorGAS.write_AbilityScriptFinished(Wire.out, ctx.id, result, reasonTag or 0, outcomeCode or 0)
end

function GAS.registerAbilityScriptFallback()
    Inbound.registerTerminalFallback(ActorGAS.Id.AbilityScriptStarted, writeFinished, Core.ActionResult.Failed)
end

function GAS.finishAbility(ctx: Context, result: number, reasonTagNameId: number?, outcomeCode: number?): boolean
    if not protocol() then return false end
    assert(result == Core.ActionResult.Succeeded or result == Core.ActionResult.Failed
        or result == Core.ActionResult.Cancelled or result == Core.ActionResult.Interrupted, "Invalid ability script result")
    assert(Wire.validScalar("name", reasonTagNameId or 0) and Wire.validScalar("i32", outcomeCode or 0),
        "Invalid ability script reason or outcome")
    return Entity.queueTerminal(ctx, writeFinished, result, reasonTagNameId, outcomeCode)
end

local function emitActivation(ctx: Context, token: number, abilityTagNameId: number): boolean
    local actorGAS = protocol()
    return actorGAS ~= nil and actorGAS.write_TryActivateAbility(Wire.out, ctx.id, token, abilityTagNameId)
end

function GAS.tryActivateAbility(ctx: Context, abilityTagNameId: number): number
    local result = Scheduler.runAction(ctx, emitActivation, emitActivation, abilityTagNameId)
    return result
end

function GAS.cancelAbility(ctx: Context, abilityTagNameId: number): boolean
    local actorGAS = protocol()
    return actorGAS ~= nil and actorGAS.write_CancelAbility(Wire.out, ctx.id, abilityTagNameId)
end

function GAS.applyEffect(ctx: Context, effectNameId: number, level: number): boolean
    local actorGAS = protocol()
    return actorGAS ~= nil and actorGAS.write_ApplyEffect(Wire.out, ctx.id, effectNameId, level)
end

local MaxF32 = 3.4028234663852886e38
local EmptyScalars: { number } = table.freeze({})
-- The generated writer consumes this payload synchronously. No waiter retains it.
local EffectTarget = { Tag = 0, Value = 0 }
local SetByCaller = { Keys = EmptyScalars, Values = EmptyScalars, Count = 0 }
local TargetEffectPayload = { Token = 0, EffectName = 0, Level = 0, EffectTarget = EffectTarget, SetByCaller = SetByCaller }

local function finiteF32(value: any): boolean
    return type(value) == "number" and value >= -MaxF32 and value <= MaxF32
end

local function emitTargetEffect(ctx: Context, token: number, keys: { number }, values: { number }, count: number): boolean
    local actorGAS = protocol()
    if not actorGAS then return false end
    TargetEffectPayload.Token = token
    SetByCaller.Keys, SetByCaller.Values, SetByCaller.Count = keys, values, count
    local written = actorGAS.write_ApplyEffectToTarget(Wire.out, ctx.id, TargetEffectPayload)
    SetByCaller.Keys, SetByCaller.Values = EmptyScalars, EmptyScalars
    return written
end

local function applyEffectToTarget(ctx: Context, effect: number, level: number, tag: number, target: number,
    keys: { number }?, values: { number }?, count: number?): number
    if not finiteF32(level) or (keys ~= nil and type(keys) ~= "table") or (values ~= nil and type(values) ~= "table") then
        return Core.ActionResult.Failed
    end
    local mapKeys, mapValues = keys or EmptyScalars, values or EmptyScalars
    local mapCount = if count == nil then rawlen(mapKeys) else count
    if (count == nil and mapCount ~= rawlen(mapValues)) or not Wire.validScalar("u16", mapCount) or mapCount > 64 then
        return Core.ActionResult.Failed
    end
    for i = 1, mapCount do
        if not finiteF32(rawget(mapValues, i)) then return Core.ActionResult.Failed end
    end
    TargetEffectPayload.EffectName, TargetEffectPayload.Level = effect, level
    EffectTarget.Tag, EffectTarget.Value = tag, target
    -- A dispatched GameplayEffect can already have taken effect when the host changes.
    local result = Scheduler.runAction(ctx, emitTargetEffect, nil, mapKeys, mapValues, mapCount)
    return result
end

function GAS.applyEffectToEntity(ctx: Context, effectNameId: number, level: number, targetEntityId: number,
    setByCallerKeys: { number }?, setByCallerValues: { number }?, setByCallerCount: number?): number
    return applyEffectToTarget(ctx, effectNameId, level, 1, targetEntityId, setByCallerKeys, setByCallerValues, setByCallerCount)
end

function GAS.applyEffectToSlot(ctx: Context, effectNameId: number, level: number, targetSlot: number,
    setByCallerKeys: { number }?, setByCallerValues: { number }?, setByCallerCount: number?): number
    if targetSlot == 0 then return Core.ActionResult.Failed end
    return applyEffectToTarget(ctx, effectNameId, level, 2, targetSlot, setByCallerKeys, setByCallerValues, setByCallerCount)
end

return GAS
