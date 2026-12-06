--!strict
-- Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
-- Use this as EntryModule, or require it before a project entry loads Core boot.
local Host = require("@luauflow/host")
local Protocol = require("@luauflow-actor-gas/Generated/ActorGAS.buffer.gen")
local Schema = require("@luauflow/schema")

local bindings = Host.bindings
if bindings and table.find(bindings.enabledModules, Protocol.Module) then
    Schema.register(Protocol)
    require("@luauflow-actor-gas/gas").registerAbilityScriptFallback()
end

return require("@luauflow/boot")
