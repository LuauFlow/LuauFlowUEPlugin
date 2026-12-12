# LuauFlowUEPlugin

[English](./README.md) | **简体中文**

[![License](https://img.shields.io/badge/License-Apache_2.0-blue.svg)](./LICENSE)
[![Unreal Engine](https://img.shields.io/badge/Unreal%20Engine-5.8%20(5.4--5.8)-313131.svg)](./LuauFlowCore/LuauFlowCore.uplugin)
[![Platform](https://img.shields.io/badge/Platform-Win64-0078D6.svg)](./LuauFlowCore/LuauFlowCore.uplugin)

> **[LuauFlow](https://github.com/LuauFlow/LuauFlow) 的模块化 Unreal Engine 插件套件 — 面向 Actor、Mass ECS 与 GAS 的高性能 Luau ↔ C++ 二进制通信协议与实体行为驱动接入层。**

本仓库提供轻量化的 UE 插件桥接源码，搭配引擎无关的 **[LuauFlow 通用核心仓库](https://github.com/LuauFlow/LuauFlow)**（`BuildLuau.py` + `SyncToUE.py`）协同使用，保持核心升级与 UE 工程完全解耦。

---

## 插件套件总览

所有独立可选扩展插件均显式设置 `"EnabledByDefault": false`，未勾选时完全不参与 UBT 编译：

| 插件 | 定位与职责 | `EnabledByDefault` | 主要依赖 |
| --- | --- | --- | --- |
| **`LuauFlowCore`** | **必选底座。** 薄 UE WorldSubsystem 桥接（`ULuauFlowSubsystem`）、独占 `StepDriver` 凭据、共享 Virtual 脚本绑定（`ULuauFlowScriptBinding` 与组合 Virtual 路由，供 `UWorldSubsystem` / `UGameplayAbility` 宿主使用）、`OnRuntimeUnavailableDelegate`、可选受限同步数值公式转发、只读查询 `LF.query.*`、`ILuauFlowMigrationTarget`，以及仅限编辑器的 `LuauFlowEditor`（依赖图原子热重载、Visual Logger、`luau-lsp` 类型导出、VSCode TCP DAP、`.luauc` 纯字节码打包） | `true`（默认） | 仅依赖 UE Core（零 AIModule / GAS / Mass*） |
| **`LuauFlowActor`** | 按需启用的最小 Object/Actor 宿主绑定（`ULuauFlowComponent`、`ILuauFlowActorIntentExecutor`、可选 16 字节 `SyncedState` 表现镜像） | `false` | `LuauFlowCore` |
| **`LuauFlowActorGAS`** | 按需启用的 Gameplay Ability System 桥接（`ULuauFlowGASSubsystem`、`UAbilityTask_RunLuauScript`、支持 `oneof` 实体/TargetData 槽与 `SetByCaller` map 的 `ApplyEffectToTarget`、同步 Luau 公式结算 `ULuauFlowGameplayEffectExecutionCalculation`、`ActorGAS.buffer.yaml`） | `false` | `LuauFlowCore`、`LuauFlowActor`、`GameplayAbilities` |
| **`LuauFlowMass`** | 按需启用的最小 Mass ECS 绑定（`UMassLuauFlowTrait`、`ILuauFlowMassIntentExecutor`、线程安全 `InboundStaging`、冻结 Fragment 权限注册表） | `false` | `LuauFlowCore`、`MassGameplay` |
| **`LuauFlowMassStandard`** | 按需启用的标准 UE Mass 移动、VAT 渲染与每客户端 Replication Bubble | `false` | `LuauFlowCore`、`LuauFlowMass`、`MassGameplay`、`MassAI` |
| **`LuauFlowMassActorBridge`** | 按需启用的 Actor ↔ Mass 无损重绑交接，保留 48 位 `EntityId` 与黑板状态（零链接依赖 `LuauFlowActor`） | `false` | `LuauFlowCore`、`LuauFlowMass`、`MassGameplay` |

> `LuauFlowEditor` 严格限定为 `Editor` Target，绝不会编入 Game / Client / Dedicated Server 构建产物。

---

## 安装与接入步骤（UE 5.8 / Win64）

本仓库为轻量源码版（不含预编译第三方 `.lib` 与重复的核心源码副本），拉取后按以下两步即可完成接入：

### 1. 拉取两个仓库

将本仓库克隆至你的 UE 工程 `Plugins/` 目录（或仅复制所需插件目录），并在同级拉取 `LuauFlow` 通用核心仓库：

```powershell
# 在你的 UE 工程根目录
git clone https://github.com/LuauFlow/LuauFlowUEPlugin Plugins

# 拉取配套的 LuauFlow 通用核心仓库
git clone https://github.com/LuauFlow/LuauFlow ../LuauFlow
```

### 2. 编译预编译 Luau 并同步核心至 `LuauFlowCore`

在 `LuauFlow` 通用核心仓库根目录执行：

```powershell
# 1. 编译预编译 Luau 0.748 静态库（含 LUA_USE_LONGJMP=1 与异常隔离桥接）
python Tools/BuildLuau.py --output "<YourUEProject>/Plugins/LuauFlowCore/Source/LuauThirdParty/Win64"

# 2a. 开发模式（自动创建 Windows Junction 联接指向 LuauFlow/include、src 与 Scripts）
python Tools/SyncToUE.py --plugin "<YourUEProject>/Plugins/LuauFlowCore"

# 2b. 或独立打包模式（实体复制核心源码、协议、生成器与字节码编译器，适合独立分发或 Fab 打包）
python Tools/SyncToUE.py --plugin "<YourUEProject>/Plugins/LuauFlowCore" --bundle
```

### 3. 在 `.uproject` 中启用所需插件

```json
{
  "Plugins": [
    { "Name": "LuauFlowCore", "Enabled": true },
    { "Name": "LuauFlowActor", "Enabled": true }
  ]
}
```

仅在项目实际需要时启用 `LuauFlowMass`、`LuauFlowActorGAS`、`LuauFlowMassStandard` 或 `LuauFlowMassActorBridge`。

---

## Watchdog 与 PIE 加载诊断

升级插件时请同时更新 [LuauFlow 内核](https://github.com/LuauFlow/LuauFlow)，按上文重新同步并编译。插件使用了新的 C++ 配置字段和加载统计接口。

开发环境默认给 Boot 2000 ms、热重载准备 1000 ms、常规帧 50 ms。首帧默认继承常规帧预算。若项目集中生成大量 Mass 实体，可在进入 PIE 前执行以下命令，单独放宽首帧预算并记录加载耗时。

```text
luauflow.watchdog.FirstStepMs 1000
luauflow.watchdog.LogTimings 1
```

后续帧继续使用常规预算。执行 `luauflow.watchdog.FirstStepMs -1` 后，下次 Boot 恢复继承 World 配置。执行 `luauflow.watchdog.LogTimings 0` 关闭成功摘要，失败诊断仍然保留。完整字段、控制台覆写和日志解读见[在 PIE 中配置 Watchdog](https://github.com/LuauFlow/LuauFlow/blob/main/UserGuide/zh-CN/05-UE-Integration.md#23-在-pie-中配置-watchdog)。

---

## 文档指引

完整的架构说明、Luau 脚本编写、自定义 Buffer 协议生成、UE 接入与编辑器工具链教程请查阅 **[LuauFlow 用户指南](https://github.com/LuauFlow/LuauFlow)**（位于 `LuauFlow` 仓库的 `UserGuide/README.md`）：

- **03 · 快速开始**：自定义 `*.buffer.yaml` 协议（`schema: 1` 含 `struct`/`oneof`/`repeated`/`map`）、三端代码生成与最小守卫巡逻示例
- **04 · Luau 脚本编写**：`--!strict` HFSM、池化协程调度器、终态可靠交付、纯数值公式规范与零 GC 最佳实践
- **05 · Unreal Engine 接入**：`LuauFlowCore`、共享 Virtual `ULuauFlowScriptBinding`、`LuauFlowActor`、`LuauFlowActorGAS`（`UAbilityTask_RunLuauScript`、`ApplyEffectToTarget`、`ULuauFlowGameplayEffectExecutionCalculation`）、`LuauFlowMass` 与 Actor↔Mass 重绑
- **06 · 高级主题**：C/C++ 嵌入与同步数值求值、联机预设、确定性锁步回放、原子热重载、Visual Logger、DAP 与混合 `.luauc` 打包

---

## 开源协议与署名说明

本插件套件采用 **Apache License 2.0** 协议开源（免费且可商用），详见 [`LICENSE`](./LICENSE) 与 [`NOTICE`](./NOTICE)。

根据 **Apache License 2.0 第 4(d) 条**，分发包含本插件套件的产品或衍生作品（含商业游戏）时，请保留 `NOTICE` 文件或在文档、第三方开源许可列表、游戏内 Credits / 关于界面中注明以下信息：

```text
本产品使用了 LuauFlow Unreal Engine 插件套件（Copyright 2026 TXH Cat, https://github.com/LuauFlow/LuauFlowUEPlugin），
遵循 Apache License 2.0 开源协议。
LuauFlowCore 内嵌了 Luau（MIT License, Copyright (c) Roblox Corporation）。
```

> Unreal Engine 本体不包含在本插件分发范围内，仍受 Epic Games Unreal Engine EULA 约束。
