# LuauFlowUEPlugin

[English](./README.md) | **简体中文**

[![License](https://img.shields.io/badge/License-Apache_2.0-blue.svg)](./LICENSE)
[![Unreal Engine](https://img.shields.io/badge/Unreal%20Engine-5.8%2B-313131.svg)](./LuauFlowCore/LuauFlowCore.uplugin)
[![Platform](https://img.shields.io/badge/Platform-Win64-0078D6.svg)](./LuauFlowCore/LuauFlowCore.uplugin)

[LuauFlow](https://github.com/LuauFlow/LuauFlow) 在 Luau 中编排实体行为。UE 插件把脚本意图分发给 Actor、Mass 或 GAS 宿主，项目执行器负责移动、寻路、动画等实际动作并提交回执。本仓库提供六个插件的源码、插件协议和自动化测试。示例工程、核心源码副本和预编译库不随仓库分发。

**升级提示**　请先同步配套的 LuauFlow Core 并重新编译。使用 Mass VAT 的项目还需检查材质，默认布局已从 4 个 float 改为 5 个。

## 选择插件

| 插件 | 用途 | 直接插件依赖 |
| --- | --- | --- |
| [LuauFlowCore](./LuauFlowCore) | 必选。[`ULuauFlowSubsystem`](./LuauFlowCore/Source/LuauFlowRuntime/Public/LuauFlowSubsystem.h) 管理 Runtime、唯一逻辑帧驱动、Virtual 脚本绑定、只读查询和数值公式。[`LuauFlowEditor`](./LuauFlowCore/Source/LuauFlowEditor) 提供热重载、调试和类型导出 | 无额外插件 |
| [LuauFlowActor](./LuauFlowActor) | [`ULuauFlowComponent`](./LuauFlowActor/Source/LuauFlowActor/Public/LuauFlowComponent.h) 绑定 Actor，通过 [`ILuauFlowActorIntentExecutor`](./LuauFlowActor/Source/LuauFlowActor/Public/LuauFlowActorInterfaces.h) 执行意图，可选同步表现状态 | LuauFlowCore |
| [LuauFlowActorGAS](./LuauFlowActorGAS) | Ability Task、Gameplay Effect、TargetData、SetByCaller 和同步公式 | LuauFlowCore、LuauFlowActor、GameplayAbilities |
| [LuauFlowMass](./LuauFlowMass) | [`UMassLuauFlowTrait`](./LuauFlowMass/Source/LuauFlowMass/Public/LuauFlowMassTrait.h)、实体绑定、Fragment 访问声明、批量分发和多线程回执暂存 | LuauFlowCore、MassGameplay |
| [LuauFlowMassStandard](./LuauFlowMassStandard) | 标准移动、VAT 表现和每客户端 Replication Bubble | LuauFlowCore、LuauFlowMass、MassGameplay、MassAI |
| [LuauFlowMassActorBridge](./LuauFlowMassActorBridge) | 通过 [`ILuauFlowMigrationTarget`](./LuauFlowCore/Source/LuauFlowRuntime/Public/LuauFlowMigrationTarget.h) 在 Actor 与 Mass 间迁移，保留 48 位 `EntityId` 和黑板，无需链接 LuauFlowActor | LuauFlowCore、LuauFlowMass、MassGameplay |

其余五个插件均设为 `EnabledByDefault: false`，按需启用。`LuauFlowEditor` 仅编入 Editor，不进入 Game、Client 或 Dedicated Server。

## 接入 UE 5.8+ / Win64

使用 C++ 工程，准备好 UE 的 MSVC 工具链、Git、Python 3.12+ 和 CMake 3.28+。以下步骤适用于 Win64 上的 UE 5.8+。插件也以兼容 UE 5.4～5.7 为目标。当前插件依赖 [Core `c5cd466`](https://github.com/LuauFlow/LuauFlow/commit/c5cd4666bfd15b4e5399d2b9d97c05927b042ba0) 引入的 `lf::Runtime::HasHostActionToContinue`。下列命令在 UE 工程根目录的 PowerShell 中运行，假定 `Plugins` 不存在或为空。已有其他插件时，先将本仓库克隆到工程外，再把需要的插件目录及依赖放入 `Plugins`。

```powershell
git clone https://github.com/LuauFlow/LuauFlowUEPlugin.git Plugins
git clone https://github.com/LuauFlow/LuauFlow.git ../LuauFlow
$plugin = (Resolve-Path ./Plugins/LuauFlowCore).Path
python ../LuauFlow/Tools/SyncToUE.py --plugin-dir "$plugin" --build-luau
```

[`SyncToUE.py`](https://github.com/LuauFlow/LuauFlow/blob/main/Tools/SyncToUE.py) 的 `--build-luau` 选项 调用 [`BuildLuau.py`](https://github.com/LuauFlow/LuauFlow/blob/main/Tools/BuildLuau.py) 编译锁定的 [Luau 0.750](https://github.com/LuauFlow/LuauFlow/blob/main/Tools/luau_version.json)。默认使用 Windows 目录联接同步核心头文件、源码和脚本。更新两个仓库后，关闭编辑器，重新执行同步命令并编译项目的 Editor 和运行目标。若 Luau 版本和工具链未变，后续同步可省略 `--build-luau`。

- CI 可使用 `--copy --clean`，在全新环境加上 `--build-luau`。
- 独立分发时，在 Core 仓库执行 `cmake -S . -B build` 和 `cmake --build build --config Release --target LuauFlowCompiler`。回到项目根目录，执行 `python ../LuauFlow/Tools/SyncToUE.py --plugin-dir "$plugin" --bundle`。此模式要求已安装 Win64 静态库，并额外复制协议、生成器和字节码编译器。

按上述同级目录放置仓库时，编辑器的 **Generate** 和 **Validate** 菜单需要 `--bundle` 提供的[生成器](https://github.com/LuauFlow/LuauFlow/blob/main/Tools/LuauFlowBufferGen.py)。使用联接或复制模式时，在工程根目录执行 `python ../LuauFlow/Tools/LuauFlowBufferGen.py --scan ../LuauFlow/Protocols --scan . --check` 校验协议，去掉 `--check` 即可生成。字节码打包使用 [CompileScripts.py](https://github.com/LuauFlow/LuauFlow/blob/main/Tools/CompileScripts.py) 和 `LuauFlowCompiler`。

将需要的条目合并到 `.uproject` 的 `Plugins` 数组中。最小 Actor 项目可使用以下配置。

```json
{
  "Plugins": [
    { "Name": "LuauFlowCore", "Enabled": true },
    { "Name": "LuauFlowActor", "Enabled": true }
  ]
}
```

## 升级现有项目

### Actor 销毁与迁移

- `DestroyLogicalEntity` 和 `ULuauFlowSubsystem::DestroyEntity` 走同一条解绑路径。项目可在 Boot 时用 `RegisterBeforeDestroyEntity` 注册 Guard。返回 `false` 会保留原绑定。Guard 的弱引用失效后不再拦截销毁。Actor 插件通过 `RegisterHostCleanup` 独立注册清理逻辑。
- 在 `OnEntityUnbinding` 中撤销任务和委托。不要在这里推进逻辑帧或恢复调试器。调试暂停期间有 Guard 时延迟到恢复后再判断，无 Guard 时立即释放本地绑定。Fault 或 Reset 会清理剩余绑定。`ExternalCommandOnly` 下回收本地表现壳不销毁权威实体。
- Actor ↔ Mass 迁移先排空回执。已接收的终态保留给 Luau，不要求目标接票。只有需要 `ContinueExisting` 的在途宿主动作才检查接票能力。执行器只使用刚签发的不可变 Ticket，不能复用已取消的票据。

### Mass VAT 材质

[`UMassLuauFlowPresentationTrait`](./LuauFlowMassStandard/Source/LuauFlowMassStandard/Public/LuauFlowMassStandardTraits.h) 默认使用五个 Per Instance Custom Data 通道，索引从 0 开始。

| 通道 | 0 | 1 | 2 | 3 | 4 |
| --- | --- | --- | --- | --- | --- |
| 默认 | RowIndex | StartTime | PlayRate | StateFlags 低 16 位 | StateFlags 高 16 位 |
| `bUseLegacyVATLayout = true` | RowIndex | StartTime | PlayRate | StateFlags 数值 | 不使用 |

**旧四通道材质需要显式启用兼容模式**，或同步升级材质。旧布局仅能保证 0 到 2²⁴ 的所有整数都精确。新布局在材质中用整数运算 `uint(Low) | (uint(High) << 16)` 还原状态位，避免再转成一个 float。

同一 ISM 组件只使用一种布局，VAT 独占自定义数据写入。切换布局请拆分组件，或先清空实例并等一次可视化更新完成。对使用外部 ID 跟踪的静态 ISM，同一帧移除全部旧实例再添加新实例时仍按原宽度处理。布局冲突时新增行填零，原有宽度为零时跳过写入。

## 同一 UWorld 的多个 Runtime

Phase 7 源码与对应版本的 Core 配套使用。`World->GetSubsystem<ULuauFlowSubsystem>()` 管理实例，原有接口继续访问键 0。用 `CreateRuntime(7)` 预留上下文，在其 `OnConfigureRuntimeDelegate` 中配置策略，再调用 `BootWithConfig`。显式查找未配置的键返回空。`RestartRuntime(7)` 更新运行世代，`DestroyRuntime(7)` 只销毁该上下文。

Actor 组件、Virtual Binding 与 Mass Trait 的 `RuntimeKey` 必须对应目标实例。GAS 使用实际绑定的组件，Mass 共享处理图的访问声明。切换实例须先解绑，重绑只在同一实例内进行。生产者活跃时，等到处理作用域外的 GT 栅栏再重试重置或销毁。PIE 使用 `luauflow.PIEInstance` 和 `luauflow.RuntimeKey` 选择调试与热重载目标。运行时诊断应同时记录键与本机 RuntimeId。网络只传项目约定的稳定键。

## Watchdog 与 PIE 加载诊断

开发环境默认给 Boot 2000 ms、热重载准备 1000 ms、常规帧 50 ms。首帧默认继承常规帧预算。若项目集中生成大量 Mass 实体，可在进入 PIE 前执行以下命令，单独放宽首帧预算并记录加载耗时。

```text
luauflow.watchdog.FirstStepMs 1000
luauflow.watchdog.LogTimings 1
```

后续帧继续使用常规预算。执行 `luauflow.watchdog.FirstStepMs -1` 后，下次 Boot 恢复继承 World 配置。执行 `luauflow.watchdog.LogTimings 0` 关闭成功摘要，失败诊断仍然保留。完整字段、控制台覆写和日志解读见[在 PIE 中配置 Watchdog](https://github.com/LuauFlow/LuauFlow/blob/main/UserGuide/zh-CN/05-UE-Integration.md#23-在-pie-中配置-watchdog)。

---

## 文档指引

- [快速开始与协议生成](https://github.com/LuauFlow/LuauFlow/blob/main/UserGuide/zh-CN/03-Getting-Started.md)
- [Luau 脚本](https://github.com/LuauFlow/LuauFlow/blob/main/UserGuide/zh-CN/04-Luau-Scripting.md)
- [UE 接入与宿主选择](https://github.com/LuauFlow/LuauFlow/blob/main/UserGuide/zh-CN/05-UE-Integration.md)
- [多 Runtime 绑定与生命周期](https://github.com/LuauFlow/LuauFlow/blob/main/UserGuide/zh-CN/05-UE-Integration.md#instances)
- [UE 编辑器工具链](https://github.com/LuauFlow/LuauFlow/blob/main/UserGuide/zh-CN/05-UE-Integration.md#tools)
- [字节码、Cook 与发布](https://github.com/LuauFlow/LuauFlow/blob/main/UserGuide/zh-CN/05-UE-Integration.md#cook)
- [高级主题 · 隔离与策略](https://github.com/LuauFlow/LuauFlow/blob/main/UserGuide/zh-CN/07-Advanced-Topics.md#isolation)
- [确定性模拟与回放](https://github.com/LuauFlow/LuauFlow/blob/main/UserGuide/zh-CN/07-Advanced-Topics.md#determinism)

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
