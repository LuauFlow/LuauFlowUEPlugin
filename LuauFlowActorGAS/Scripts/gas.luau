--!strict
-- Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
local Core = require("@luauflow-gen/Core.buffer.gen")
local Entity = require("@luauflow/entity")
local Scheduler = require("@luauflow/scheduler")
local Schema = require("@luauflow/schema")
local Wire = require("@luauflow/wire")

type Context = Entity.EntityContext
type Protocol = typeof(require("@luauflow-actor-gas/Generated/ActorGAS.buffer.gen"))

local GAS = { Result = Core.ActionResult }

local function protocol(): Protocol?
    return Schema.protocol("ActorGAS") :: any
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

return GAS
