# LuauFlowUEPlugin

**English** | [简体中文](./README.zh-CN.md)

[![License](https://img.shields.io/badge/License-Apache_2.0-blue.svg)](./LICENSE)
[![Unreal Engine](https://img.shields.io/badge/Unreal%20Engine-5.8%2B-313131.svg)](./LuauFlowCore/LuauFlowCore.uplugin)
[![Platform](https://img.shields.io/badge/Platform-Win64-0078D6.svg)](./LuauFlowCore/LuauFlowCore.uplugin)

[LuauFlow](https://github.com/LuauFlow/LuauFlow) orchestrates entity behavior in Luau. The Unreal Engine plugins route intents to Actor, Mass and GAS hosts. Project executors handle movement, navigation, animation and other actions, then report the results. This repository ships six source plugins, plugin protocols and automation tests. The sample project, copies of the native core and prebuilt libraries are excluded.

**Upgrading?** Sync the matching LuauFlow Core and rebuild. If you use Mass VAT, check your materials before running the project. The default layout has changed from four to five floats.

## Choose your plugins

| Plugin | Role | Direct plugin dependencies |
| --- | --- | --- |
| [LuauFlowCore](./LuauFlowCore) | Required. [`ULuauFlowSubsystem`](./LuauFlowCore/Source/LuauFlowRuntime/Public/LuauFlowSubsystem.h) manages the runtime, exclusive step driver, Virtual script bindings, read-only queries and numeric formulas. [`LuauFlowEditor`](./LuauFlowCore/Source/LuauFlowEditor) provides hot reload, debugging and type export | None |
| [LuauFlowActor](./LuauFlowActor) | Actor bindings via [`ULuauFlowComponent`](./LuauFlowActor/Source/LuauFlowActor/Public/LuauFlowComponent.h), intent execution through [`ILuauFlowActorIntentExecutor`](./LuauFlowActor/Source/LuauFlowActor/Public/LuauFlowActorInterfaces.h) and optional presentation state | LuauFlowCore |
| [LuauFlowActorGAS](./LuauFlowActorGAS) | Ability Tasks, Gameplay Effects, TargetData, SetByCaller and synchronous formulas | LuauFlowCore, LuauFlowActor, GameplayAbilities |
| [LuauFlowMass](./LuauFlowMass) | [`UMassLuauFlowTrait`](./LuauFlowMass/Source/LuauFlowMass/Public/LuauFlowMassTrait.h), entity bindings, fragment access declarations, batch dispatch and worker receipt staging | LuauFlowCore, MassGameplay |
| [LuauFlowMassStandard](./LuauFlowMassStandard) | Standard movement, VAT presentation and per-client replication bubbles | LuauFlowCore, LuauFlowMass, MassGameplay, MassAI |
| [LuauFlowMassActorBridge](./LuauFlowMassActorBridge) | Actor ↔ Mass handoff through [`ILuauFlowMigrationTarget`](./LuauFlowCore/Source/LuauFlowRuntime/Public/LuauFlowMigrationTarget.h), preserving the 48-bit `EntityId` and blackboard without linking LuauFlowActor | LuauFlowCore, LuauFlowMass, MassGameplay |

The five optional plugins set `EnabledByDefault: false`. Enable only the hosts and extensions you use. `LuauFlowEditor` builds for Editor targets only and stays out of Game, Client and Dedicated Server builds.

## Install on UE 5.8+ / Win64

Use a C++ project with the MSVC toolchain for UE, Git, Python 3.12+ and CMake 3.28+. These instructions cover UE 5.8+ on Win64. We also target compatibility with UE 5.4–5.7. These plugins require `lf::Runtime::HasHostActionToContinue` introduced in [Core `c5cd466`](https://github.com/LuauFlow/LuauFlow/commit/c5cd4666bfd15b4e5399d2b9d97c05927b042ba0). Run the following PowerShell commands from your project root with an empty or absent `Plugins` directory. If you already have plugins, clone this repository outside your project and copy the required plugin directories and their dependencies into `Plugins`.

```powershell
git clone https://github.com/LuauFlow/LuauFlowUEPlugin.git Plugins
git clone https://github.com/LuauFlow/LuauFlow.git ../LuauFlow
$plugin = (Resolve-Path ./Plugins/LuauFlowCore).Path
python ../LuauFlow/Tools/SyncToUE.py --plugin-dir "$plugin" --build-luau
```

[`SyncToUE.py`](https://github.com/LuauFlow/LuauFlow/blob/main/Tools/SyncToUE.py) `--build-luau` runs [`BuildLuau.py`](https://github.com/LuauFlow/LuauFlow/blob/main/Tools/BuildLuau.py) for the pinned [Luau 0.750](https://github.com/LuauFlow/LuauFlow/blob/main/Tools/luau_version.json) release. The default sync creates Windows junctions for the native headers, sources and scripts. After updating both repositories, close the editor, rerun the sync and rebuild your Editor and runtime targets. Omit `--build-luau` on subsequent syncs if the Luau version and toolchain are unchanged.

- For CI, use `--copy --clean` and add `--build-luau` on a fresh machine.
- For a standalone bundle, run `cmake -S . -B build` and `cmake --build build --config Release --target LuauFlowCompiler` in the Core repository. Then run `python ../LuauFlow/Tools/SyncToUE.py --plugin-dir "$plugin" --bundle` from the project root. This mode requires installed Win64 static libraries and also copies the protocols, generator and bytecode compiler.

With the sibling checkout above, Editor **Generate** and **Validate** need the [bundled generator](https://github.com/LuauFlow/LuauFlow/blob/main/Tools/LuauFlowBufferGen.py). In junction or copy mode, run `python ../LuauFlow/Tools/LuauFlowBufferGen.py --scan ../LuauFlow/Protocols --scan . --check` from your project root. Omit `--check` to generate files. For bytecode packaging, use [CompileScripts.py](https://github.com/LuauFlow/LuauFlow/blob/main/Tools/CompileScripts.py) with `LuauFlowCompiler`.

Merge the entries you need into the `Plugins` array in your `.uproject` file. A minimal Actor project uses these entries.

```json
{
  "Plugins": [
    { "Name": "LuauFlowCore", "Enabled": true },
    { "Name": "LuauFlowActor", "Enabled": true }
  ]
}
```

## Upgrade an existing project

### Actor teardown and migration

- `DestroyLogicalEntity` and `ULuauFlowSubsystem::DestroyEntity` share the same cleanup path. A project may register a guard at Boot via `RegisterBeforeDestroyEntity`. Returning `false` keeps the binding intact. An expired weak guard no longer vetoes destruction. The Actor plugin registers its cleanup separately via `RegisterHostCleanup`.
- Cancel tasks and remove delegates in `OnEntityUnbinding`. Do not advance the simulation or resume the debugger inside that callback. During a debug pause, guarded requests wait for resume. Unguarded requests release the local binding immediately. Faults and resets clear remaining bindings. With `ExternalCommandOnly`, recycling a visual shell leaves the authoritative entity alive.
- Actor ↔ Mass migration drains staged receipts first. A terminal result awaiting Luau delivery needs no replacement ticket. Only unfinished host actions using `ContinueExisting` require a target that can accept the transfer. Keep the newly issued immutable ticket and discard revoked tickets.

### Mass VAT materials

[`UMassLuauFlowPresentationTrait`](./LuauFlowMassStandard/Source/LuauFlowMassStandard/Public/LuauFlowMassStandardTraits.h) defaults to five zero-based Per Instance Custom Data channels.

| Channel | 0 | 1 | 2 | 3 | 4 |
| --- | --- | --- | --- | --- | --- |
| Default | RowIndex | StartTime | PlayRate | StateFlags low 16 bits | StateFlags high 16 bits |
| `bUseLegacyVATLayout = true` | RowIndex | StartTime | PlayRate | Numeric StateFlags | Unused |

**Existing four-channel materials need explicit legacy mode** or a matching material update. The legacy float represents every integer only through 2²⁴. With the new layout, reconstruct the mask using integer operations such as `uint(Low) | (uint(High) << 16)` and keep it in integer form.

Use one layout per ISM component and let VAT own the custom data. To switch layouts, use a separate component or leave the old one empty for a visualization update. Stationary ISMs with external ID tracking retain the old width if you remove all instances and add replacements in the same frame. On a layout mismatch the new rows receive zeros, or no data if the old width is zero.

## Multiple runtimes in one UWorld

Use the Phase 7 sources with the matching Core. `World->GetSubsystem<ULuauFlowSubsystem>()` owns the registry. Existing calls target key 0. Reserve a context with `CreateRuntime(7)`, configure its `OnConfigureRuntimeDelegate`, then call `BootWithConfig`. Unknown keys fail lookup. `RestartRuntime(7)` renews the generation. `DestroyRuntime(7)` releases only that context.

Set the matching `RuntimeKey` on Actor components, Virtual bindings and Mass traits. GAS uses the bound component. Mass shares graph access declarations. Unbind before changing instances. Rebind stays within a runtime. If producers are active, retry reset or destruction at a game-thread barrier outside Mass processing. Use `luauflow.PIEInstance` and `luauflow.RuntimeKey` for PIE debugging and reload. Log the key and local RuntimeId together. Replicate only the stable key agreed by the project.

## Watchdog and PIE load diagnostics

Development builds allow 2000 ms for Boot, 1000 ms for hot reload preparation and 50 ms for regular frames. The first frame inherits the regular limit. For a large initial Mass spawn, run these commands before starting PIE to extend only the first frame and log load timings.

```text
luauflow.watchdog.FirstStepMs 1000
luauflow.watchdog.LogTimings 1
```

Later frames keep the regular limit. Use `luauflow.watchdog.FirstStepMs -1` to inherit the World setting on the next Boot. Use `luauflow.watchdog.LogTimings 0` to stop logging successful loads. Failure diagnostics remain available. See [Configuring the watchdog in PIE](https://github.com/LuauFlow/LuauFlow/blob/main/UserGuide/en/05-UE-Integration.md#23-configuring-the-watchdog-in-pie) for the full list of fields, overrides and log details.

---

## Documentation

- [Getting started and protocol generation](https://github.com/LuauFlow/LuauFlow/blob/main/UserGuide/en/03-Getting-Started.md)
- [Luau scripting](https://github.com/LuauFlow/LuauFlow/blob/main/UserGuide/en/04-Luau-Scripting.md)
- [Unreal Engine integration and host selection](https://github.com/LuauFlow/LuauFlow/blob/main/UserGuide/en/05-UE-Integration.md)
- [Multi-runtime bindings and lifecycle](https://github.com/LuauFlow/LuauFlow/blob/main/UserGuide/en/05-UE-Integration.md#instances)
- [UE editor tools](https://github.com/LuauFlow/LuauFlow/blob/main/UserGuide/en/05-UE-Integration.md#tools)
- [Bytecode, cooking and release](https://github.com/LuauFlow/LuauFlow/blob/main/UserGuide/en/05-UE-Integration.md#cook)
- [Advanced topics · Isolation and policies](https://github.com/LuauFlow/LuauFlow/blob/main/UserGuide/en/07-Advanced-Topics.md#isolation)
- [Deterministic simulation and replay](https://github.com/LuauFlow/LuauFlow/blob/main/UserGuide/en/07-Advanced-Topics.md#determinism)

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
