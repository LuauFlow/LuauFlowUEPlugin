# LuauFlowUEPlugin

**English** | [简体中文](./README.zh-CN.md)

[![License](https://img.shields.io/badge/License-Apache_2.0-blue.svg)](./LICENSE)
[![Unreal Engine](https://img.shields.io/badge/Unreal%20Engine-5.8%20(5.4--5.8)-313131.svg)](./LuauFlowCore/LuauFlowCore.uplugin)
[![Platform](https://img.shields.io/badge/Platform-Win64-0078D6.svg)](./LuauFlowCore/LuauFlowCore.uplugin)

> **Modular Unreal Engine plugin suite for [LuauFlow](https://github.com/LuauFlow/LuauFlow) — cross-engine Luau ↔ C++ binary buffer protocol and entity behavior orchestration for Actors, Mass ECS, and GAS.**

This repository contains the lightweight Unreal Engine plugin source suite. It pairs with the engine-agnostic **[LuauFlow Core](https://github.com/LuauFlow/LuauFlow)** repository (`BuildLuau.py` + `SyncToUE.py`) to keep core runtime updates clean and decoupled from UE project files.

---

## Plugin Suite Overview

All optional extension plugins set `"EnabledByDefault": false` so unused modules are never compiled by UBT.

| Plugin | Role | `EnabledByDefault` | Key Dependencies |
| --- | --- | --- | --- |
| **`LuauFlowCore`** | **Required.** Thin UE WorldSubsystem bridge (`ULuauFlowSubsystem`), exclusive `StepDriver` token, shared Virtual `ULuauFlowScriptBinding` & composite Virtual router (for `UWorldSubsystem` / `UGameplayAbility` hosts), `OnRuntimeUnavailableDelegate`, opt-in synchronous numeric formula evaluation bridge, read-only `LF.query.*`, `ILuauFlowMigrationTarget`, and Editor tooling (`LuauFlowEditor`: atomic hot reload, Visual Logger, `luau-lsp` type export, VSCode TCP DAP, `.luauc` bytecode packaging) | `true` (default) | Engine Core only (zero AIModule / GAS / Mass*) |
| **`LuauFlowActor`** | Opt-in minimal Object/Actor host binding (`ULuauFlowComponent`, `ILuauFlowActorIntentExecutor`, optional 16-byte `SyncedState` mirror) | `false` | `LuauFlowCore` |
| **`LuauFlowActorGAS`** | Opt-in Gameplay Ability System bridge (`ULuauFlowGASSubsystem`, `UAbilityTask_RunLuauScript`, `ApplyEffectToTarget` with `oneof` Entity/TargetData Slot & `SetByCaller` map, `ULuauFlowGameplayEffectExecutionCalculation` sync Luau formula evaluator, `ActorGAS.buffer.yaml`) | `false` | `LuauFlowCore`, `LuauFlowActor`, `GameplayAbilities` |
| **`LuauFlowMass`** | Opt-in minimal Mass ECS binding (`UMassLuauFlowTrait`, `ILuauFlowMassIntentExecutor`, thread-safe `InboundStaging`, frozen Fragment access registry) | `false` | `LuauFlowCore`, `MassGameplay` |
| **`LuauFlowMassStandard`** | Opt-in standard UE Mass movement, VAT presentation, and per-client Replication Bubbles | `false` | `LuauFlowCore`, `LuauFlowMass`, `MassGameplay`, `MassAI` |
| **`LuauFlowMassActorBridge`** | Opt-in lossless Actor ↔ Mass entity rebinding preserving 48-bit `EntityId` and blackboard (zero link dependency on `LuauFlowActor`) | `false` | `LuauFlowCore`, `LuauFlowMass`, `MassGameplay` |

> `LuauFlowEditor` is strictly restricted to `Editor` targets and never ships in Game, Client, or Dedicated Server builds.

---

## Setup & Installation (UE 5.8 / Win64)

Because this repository ships lightweight plugin sources without prebuilt third-party `.lib` archives or duplicated core sources, follow these two steps after cloning:

### 1. Clone Both Repositories

Place `LuauFlowUEPlugin` inside your Unreal Engine project's `Plugins/` folder (or copy the specific plugin folders you need), and clone `LuauFlow` alongside your project:

```powershell
# Inside your UE project
git clone https://github.com/LuauFlow/LuauFlowUEPlugin Plugins

# Clone the companion LuauFlow Core repository
git clone https://github.com/LuauFlow/LuauFlow ../LuauFlow
```

### 2. Build Precompiled Luau & Sync Core into `LuauFlowCore`

Run from the `LuauFlow` Core repository:

```powershell
# 1. Build precompiled Luau 0.748 static libraries (LUA_USE_LONGJMP=1 + exception-safe C bridge)
python Tools/BuildLuau.py --output "<YourUEProject>/Plugins/LuauFlowCore/Source/LuauThirdParty/Win64"

# 2a. Development mode (creates Windows Junctions to LuauFlow/include, src, and Scripts)
python Tools/SyncToUE.py --plugin "<YourUEProject>/Plugins/LuauFlowCore"

# 2b. Or self-contained bundle mode (copies all Core files, protocols, tools, and LuauFlowCompiler for distribution / Fab packaging)
python Tools/SyncToUE.py --plugin "<YourUEProject>/Plugins/LuauFlowCore" --bundle
```

### 3. Enable Desired Plugins in `.uproject`

```json
{
  "Plugins": [
    { "Name": "LuauFlowCore", "Enabled": true },
    { "Name": "LuauFlowActor", "Enabled": true }
  ]
}
```

Enable `LuauFlowMass`, `LuauFlowActorGAS`, `LuauFlowMassStandard`, or `LuauFlowMassActorBridge` only when your project uses them.

---

## Watchdog and PIE load diagnostics

When upgrading the plugin, update [LuauFlow Core](https://github.com/LuauFlow/LuauFlow), sync it as described above and rebuild. The plugin uses new C++ configuration fields and load timing APIs.

Development builds allow 2000 ms for Boot, 1000 ms for hot reload preparation and 50 ms for regular frames. The first frame inherits the regular limit. For a large initial Mass spawn, run these commands before starting PIE to extend only the first frame and log load timings.

```text
luauflow.watchdog.FirstStepMs 1000
luauflow.watchdog.LogTimings 1
```

Later frames keep the regular limit. Use `luauflow.watchdog.FirstStepMs -1` to inherit the World setting on the next Boot. Use `luauflow.watchdog.LogTimings 0` to stop logging successful loads. Failure diagnostics remain available. See [Configuring the watchdog in PIE](https://github.com/LuauFlow/LuauFlow/blob/main/UserGuide/en/05-UE-Integration.md#23-configuring-the-watchdog-in-pie) for the full list of fields, overrides and log details.

---

## Documentation

Full architecture, scripting, custom Buffer protocol authoring, UE integration guides, and Editor tooling documentation live in the **[LuauFlow User Guide](https://github.com/LuauFlow/LuauFlow)** (`UserGuide/README.md` in the `LuauFlow` repository):

- **03 · Getting Started**: Custom `*.buffer.yaml` (`schema: 1`, including `struct` / `oneof` / `repeated` / `map`), code generation, and minimal Guard patrol example
- **04 · Luau Scripting**: `--!strict` HFSM, pooled coroutine scheduler, reliable terminal delivery, pure numeric formula rules, and zero-GC practices
- **05 · Unreal Engine Integration**: `LuauFlowCore`, shared Virtual `ULuauFlowScriptBinding`, `LuauFlowActor`, `LuauFlowActorGAS` (`UAbilityTask_RunLuauScript`, `ApplyEffectToTarget`, `ULuauFlowGameplayEffectExecutionCalculation`), `LuauFlowMass`, and Actor↔Mass Rebind
- **06 · Advanced Topics**: C/C++ embedding & sync numeric eval, networking presets, deterministic lockstep replay, atomic hot reload, Visual Logger, DAP, and mixed `.luauc` bytecode packaging

---

## License & Attribution

This plugin suite is licensed under the **Apache License, Version 2.0** (free for personal and commercial use). See [`LICENSE`](./LICENSE) and [`NOTICE`](./NOTICE).

In accordance with **Section 4(d) of the Apache License 2.0**, when distributing products or derivative works (including commercial games) using these plugins, please retain the `NOTICE` file or include the following attribution in your documentation, third-party notices, or in-game Credits / About screen:

```text
This product includes LuauFlow Unreal Engine Plugins (Copyright 2026 TXH Cat, https://github.com/LuauFlow/LuauFlowUEPlugin),
licensed under the Apache License, Version 2.0.
LuauFlowCore embeds Luau (MIT License, Copyright (c) Roblox Corporation).
```

> Unreal Engine is not distributed with these plugins and remains subject to the Epic Games Unreal Engine EULA.
