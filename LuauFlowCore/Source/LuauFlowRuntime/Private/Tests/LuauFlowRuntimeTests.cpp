// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#if WITH_DEV_AUTOMATION_TESTS

#include "LuauFlowSubsystem.h"

#include "Engine/World.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "LuauFlowSettings.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/BitReader.h"
#include "Serialization/BitWriter.h"
#include "Templates/UnrealTemplate.h"
#include <type_traits>
#include <utility>

static_assert(std::is_same_v<decltype(std::declval<ULuauFlowSubsystem&>().GetRuntime()), const lf::Runtime*>);
static_assert(std::is_same_v<decltype(&FLuauFlowRuntimeBootContext::RegisterQueryProvider),
    bool (FLuauFlowRuntimeBootContext::*)(ILuauFlowQueryProvider*)>);
static_assert(!std::is_base_of_v<lf::IQueryProvider, ILuauFlowQueryProvider>);
static_assert(std::is_same_v<decltype(std::declval<const FLuauFlowQueryContext&>().GetRuntime()),
    const lf::Runtime&>);
static_assert(std::is_same_v<FLuauFlowQueryFn, int (*)(lua_State*, const FLuauFlowQueryContext&, void*)>);
static_assert(!std::is_copy_constructible_v<FLuauFlowQueryContext>);

namespace
{
constexpr EAutomationTestFlags LuauFlowTestFlags = EAutomationTestFlags::EditorContext |
    EAutomationTestFlags::EngineFilter;

struct FLuauFlowTestWorld
{
    FLuauFlowTestWorld()
    {
        const UWorld::InitializationValues Values = GetInitializationValues();
        World = UWorld::CreateWorld(EWorldType::Game, false, NAME_None, nullptr, true,
            ERHIFeatureLevel::Num, &Values);
    }

#if WITH_EDITOR
    explicit FLuauFlowTestWorld(ENetMode NetMode)
    {
        const UWorld::InitializationValues Values = GetInitializationValues();
        World = UWorld::CreateWorld(EWorldType::PIE, false, NAME_None, nullptr, true,
            ERHIFeatureLevel::Num, &Values, /*bInSkipInitWorld=*/true);
        World->SetPlayInEditorInitialNetMode(NetMode);
        World->InitWorld(Values);
    }
#endif

    ~FLuauFlowTestWorld()
    {
        World->DestroyWorld(false);
    }

    ULuauFlowSubsystem* GetSubsystem() const { return World->GetSubsystem<ULuauFlowSubsystem>(); }

    UWorld* World;

private:
    static UWorld::InitializationValues GetInitializationValues()
    {
        return UWorld::InitializationValues().InitializeScenes(false).CreatePhysicsScene(false)
            .CreateNavigation(false).CreateAISystem(false).ShouldSimulatePhysics(false);
    }
};

struct FLuauFlowTestScript
{
    explicit FLuauFlowTestScript(const TCHAR* Source)
        : Directory(FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir()))
        , File(FPaths::CreateTempFilename(*Directory, TEXT("LuauFlowTest-"), TEXT(".luau")))
        , EntryModule(TEXT("@wp9-test/") + FPaths::GetBaseFilename(File))
        , bSaved(FFileHelper::SaveStringToFile(Source, *File, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
    {
    }

    ~FLuauFlowTestScript()
    {
        IFileManager::Get().Delete(*File, false, true, true);
    }

    const FString Directory;
    const FString File;
    const FString EntryModule;
    const bool bSaved;
};

class FLuauFlowTestDriver final : public ILuauFlowStepDriver
{
public:
    FLuauFlowTestDriver(ELuauFlowStepDriver InMode, uint64 InId) : Mode(InMode), Id(InId) {}

    ELuauFlowStepDriver GetDriverMode() const override { return Mode; }
    uint64 GetDriverId() const override { return Id; }

    void OnSelected(ULuauFlowSubsystem* Subsystem, FLuauFlowStepDriverToken InToken) override
    {
        ++Selections;
        Token = MoveTemp(InToken);
        bSteppedDuringSelection = Subsystem->ExecuteStep(Token, 10, 0.016);
    }

    void OnDeselected() override
    {
        Token = FLuauFlowStepDriverToken();
    }

    ELuauFlowStepDriver Mode;
    uint64 Id;
    FLuauFlowStepDriverToken Token;
    int32 Selections = 0;
    bool bSteppedDuringSelection = false;
};

class FLuauFlowTestDispatcher final : public ILuauFlowBufferDispatcher
{
public:
    bool Dispatch(const lf::MessageView& Message, FLuauFlowHandle, const FLuauFlowActionTicket*) override
    {
        ++Calls;
        if (OnDispatch)
        {
            OnDispatch(Message);
        }
        return true;
    }

    TFunction<void(const lf::MessageView&)> OnDispatch;
    int32 Calls = 0;
};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuauFlowConfigValidationTest, "LuauFlow.Core.ConfigValidationAndPresets", LuauFlowTestFlags)

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuauFlowDeterministicPresetTest, "LuauFlow.Core.DeterministicPresetAndIsolation",
    LuauFlowTestFlags)

bool FLuauFlowDeterministicPresetTest::RunTest(const FString&)
{
    struct FLocalObservation final : ILuauFlowQueryProvider
    {
        int32 Calls = 0;
        FLuauFlowQueryFnMeta Function{"localObservation", "() -> ()",
            [](lua_State*, const FLuauFlowQueryContext&, void* UserData)
            {
                ++static_cast<FLocalObservation*>(UserData)->Calls;
                return 0;
            }, this, false};

        const FLuauFlowQueryFnMeta* GetFunctions(std::size_t& Count) const override
        {
            Count = 1;
            return &Function;
        }
    };

    const FLuauFlowTestScript Script(TEXT(R"lua(
local boot = require('@luauflow/boot')
local LF = require('@luauflow/core')
local Step = require('@luauflow/step')
local Core = require('@luauflow-gen/Core.buffer.gen')
local Wire = require('@luauflow/wire')
local det = assert(LF.det)
assert(LF.query.localObservation == nil and math.random == nil)
local marker = LF.name('DeterministicPresetTest')
Step.onPostStep(function()
    assert(LF.query.localObservation == nil and det.dt() == 50 and det.frame() == 7)
    assert(Core.write_EmitSignal(Wire.out, 0, marker, det.randRange(-100000, 100000), 0))
end)
return boot
)lua"));
    if (!TestTrue(TEXT("Write deterministic Luau test entry"), Script.bSaved))
    {
        return false;
    }

    const auto RunWorld = [this, &Script](uint64& OutHash)
    {
        FLocalObservation Observation;
        FLuauFlowTestDriver External(ELuauFlowStepDriver::ExternalLogicFrame, 2);
        FLuauFlowTestWorld World;
        ULuauFlowSubsystem* Subsystem = World.GetSubsystem();
        if (!TestNotNull(TEXT("Game world subsystem"), Subsystem) ||
            !TestTrue(TEXT("Register external logical frame driver"), Subsystem->RegisterStepDriverProvider(External)))
        {
            return false;
        }
        Subsystem->OnConfigureRuntimeDelegate.AddLambda([this, &Script, &Observation](FLuauFlowRuntimeBootContext& Context)
        {
            TestTrue(TEXT("Register deterministic test script root"), Context.RegisterScriptRoot(TEXT("wp9-test"), Script.Directory));
            TestTrue(TEXT("Offer a non-deterministic provider"), Context.RegisterQueryProvider(&Observation));
        });

        FLuauFlowWorldConfig Config;
        Config.ExecutionPreset = ELuauFlowExecutionPreset::CoreDeterministic;
        Config.EntryModule = Script.EntryModule;
        Config.FixedDtMs = 50;
        Config.MatchSeed = 173;
        Config.BootWatchdogMs = Config.FirstStepWatchdogMs = Config.HotReloadWatchdogMs = 1u;
        Config.bEnableCoreDeterminism = true;
        if (!TestTrue(TEXT("Boot deterministic preset with built-in AST guard"), Subsystem->BootWithConfig(Config)) ||
            !TestTrue(TEXT("Execute one deterministic logical frame"), Subsystem->ExecuteStep(External.Token, 7, 0.05)))
        {
            return false;
        }
        const lf::Runtime& Runtime = *Subsystem->GetRuntime();
        TestEqual(TEXT("Deterministic boot ignores wall time"), Runtime.GetBootTimings().BudgetMs, 0u);
        TestEqual(TEXT("Deterministic first frame ignores wall time"), Runtime.GetStats().FirstStepWatchdogMs, 0u);
        TestEqual(TEXT("Deterministic reload budget is off"), Subsystem->GetWorldConfig().HotReloadWatchdogMs.GetValue(), 0u);
        OutHash = Runtime.GetLastFrameHash();
        uint64 Historical = 0;
        TestTrue(TEXT("Preset installed the core simulation authority"), Runtime.GetDeterministicSim() != nullptr);
        TestTrue(TEXT("Runtime recorded a nonzero deterministic hash"), OutHash != 0);
        TestTrue(TEXT("Historical hash agrees"), Runtime.GetFrameHash(7, Historical) && Historical == OutHash);
        TestEqual(TEXT("Non-deterministic query callback calls"), Observation.Calls, 0);
        return true;
    };
    uint64 FirstHash = 0, SecondHash = 0;
    return RunWorld(FirstHash) && RunWorld(SecondHash) && TestEqual(TEXT("Both worlds produced the same hash"), SecondHash, FirstHash);
}

bool FLuauFlowConfigValidationTest::RunTest(const FString&)
{
    using EPreset = ELuauFlowExecutionPreset;
    using ENode = ELuauFlowVMNodePolicy;
    using ESpawn = ELuauFlowEntitySpawnPolicy;
    using EDriver = ELuauFlowStepDriver;
    using ECompletion = ELuauFlowCompletionAuthority;
    const auto TestPreset = [this](EPreset Preset, ENode Node, ESpawn Spawn, EDriver Driver, bool bDeterministic,
        ECompletion Completion)
    {
        FLuauFlowWorldConfig Config;
        Config.ExecutionPreset = Preset;
        const FLuauFlowWorldConfig Resolved = ULuauFlowSubsystem::ResolveConfig(Config);
        TestEqual(TEXT("VM node"), Resolved.VMNodePolicy.GetValue(), Node);
        TestEqual(TEXT("Entity spawn"), Resolved.EntitySpawnPolicy.GetValue(), Spawn);
        TestEqual(TEXT("Step driver"), Resolved.StepDriverMode.GetValue(), Driver);
        TestEqual(TEXT("Deterministic execution"), Resolved.bDeterministicExecution.GetValue(), bDeterministic);
        TestEqual(TEXT("Completion authority"), Resolved.CompletionAuthority.GetValue(), Completion);
    };
    TestPreset(EPreset::UEDefaultReplication, ENode::AuthorityOnly, ESpawn::HostLifecycleAuto,
        EDriver::DefaultWorldTick, false, ECompletion::HostExecutor);
    TestPreset(EPreset::ExternalSimulation, ENode::AuthorityOnly, ESpawn::ExternalCommandOnly,
        EDriver::ExternalLogicFrame, false, ECompletion::ProjectSimulation);
    TestPreset(EPreset::CoreDeterministic, ENode::AllSimulationNodes, ESpawn::ExternalCommandOnly,
        EDriver::ExternalLogicFrame, true, ECompletion::CoreDeterministicSim);

    FLuauFlowTestWorld TestWorld;
    ULuauFlowSubsystem* Subsystem = TestWorld.GetSubsystem();
    if (!TestNotNull(TEXT("Game world subsystem"), Subsystem))
    {
        return false;
    }
    AddExpectedErrorPlain(TEXT("requires ExternalLogicFrame and FixedDtMs"), EAutomationExpectedErrorFlags::Contains, 2);
    AddExpectedErrorPlain(TEXT("forbids HostExecutor"), EAutomationExpectedErrorFlags::Contains);
    AddExpectedErrorPlain(TEXT("requires bEnableNativeCodegen=false"), EAutomationExpectedErrorFlags::Contains, 2);
    AddExpectedErrorPlain(TEXT("cannot enable the CoreRealtime protocol"), EAutomationExpectedErrorFlags::Contains);
    AddExpectedErrorPlain(TEXT("CoreDeterministicSim requires"), EAutomationExpectedErrorFlags::Contains, 2);
    AddExpectedErrorPlain(TEXT("AllSimulationNodes with deterministic execution"), EAutomationExpectedErrorFlags::Contains);
    AddExpectedErrorPlain(TEXT("No step driver provider registered for ExternalLogicFrame"), EAutomationExpectedErrorFlags::Contains);
    const auto TestRejected = [this, Subsystem](const TCHAR* Diagnostic, const FLuauFlowWorldConfig& Config)
    {
        TestFalse(Diagnostic, Subsystem->BootWithConfig(Config));
        TestEqual(TEXT("Faulted before boot"), Subsystem->GetVMState(), ELuauFlowVMState::Faulted);
        TestNull(TEXT("Invalid configuration leaves no native runtime"), Subsystem->GetRuntime());
    };

    AddExpectedErrorPlain(TEXT("Unsupported GC mode or WatchdogClockInterval"), EAutomationExpectedErrorFlags::Contains, 2);
    FLuauFlowWorldConfig Performance;
    Performance.PerformanceConfig.WatchdogClockInterval = 3;
    TestRejected(TEXT("Unsupported sparse interval"), Performance);
    Performance.PerformanceConfig.WatchdogClockInterval = 1;
    Performance.PerformanceConfig.GarbageCollection = static_cast<ELuauFlowGCMode>(255);
    TestRejected(TEXT("Unsupported GC mode"), Performance);

    FLuauFlowWorldConfig Deterministic;
    Deterministic.ExecutionPreset = EPreset::CoreDeterministic;
    Deterministic.FixedDtMs = 16;

    FLuauFlowWorldConfig Invalid = Deterministic;
    Invalid.StepDriverMode = EDriver::DefaultWorldTick;
    TestRejected(TEXT("requires ExternalLogicFrame and FixedDtMs"), Invalid);
    Invalid = Deterministic;
    Invalid.FixedDtMs = 0;
    TestRejected(TEXT("requires ExternalLogicFrame and FixedDtMs"), Invalid);
    Invalid = Deterministic;
    Invalid.CompletionAuthority = ECompletion::HostExecutor;
    TestRejected(TEXT("forbids HostExecutor"), Invalid);
    Invalid = Deterministic;
    Invalid.bEnableNativeCodegen = true;
    TestRejected(TEXT("requires bEnableNativeCodegen=false"), Invalid);
    Invalid = Deterministic;
    Invalid.ScriptWatchdogMs = 1u;
    TestRejected(TEXT("requires bEnableNativeCodegen=false"), Invalid);
    Invalid = Deterministic;
    Invalid.bEnableCoreRealtime = true;
    TestRejected(TEXT("cannot enable the CoreRealtime protocol"), Invalid);
    Invalid = Deterministic;
    Invalid.EntitySpawnPolicy = ESpawn::HostLifecycleAuto;
    TestRejected(TEXT("CoreDeterministicSim requires"), Invalid);
    Invalid = Deterministic;
    Invalid.bDeterministicExecution = false;
    TestRejected(TEXT("CoreDeterministicSim requires"), Invalid);
    Invalid = Deterministic;
    Invalid.EntitySpawnPolicy = ESpawn::HostLifecycleAuto;
    Invalid.CompletionAuthority = ECompletion::ProjectSimulation;
    TestRejected(TEXT("AllSimulationNodes with deterministic execution"), Invalid);
    TestRejected(TEXT("No step driver provider registered for ExternalLogicFrame"), Deterministic);
    return true;
}

#if WITH_EDITOR
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuauFlowPassiveConfigTest, "LuauFlow.Core.PassiveConfigValidation", LuauFlowTestFlags)

bool FLuauFlowPassiveConfigTest::RunTest(const FString&)
{
    FLuauFlowWorldConfig Invalid;
    Invalid.ExecutionPreset = ELuauFlowExecutionPreset::CoreDeterministic;
    Invalid.VMNodePolicy = ELuauFlowVMNodePolicy::AuthorityOnly;
    Invalid.FixedDtMs = 16;
    Invalid.CompletionAuthority = ELuauFlowCompletionAuthority::HostExecutor;

    AddExpectedErrorPlain(TEXT("forbids HostExecutor"), EAutomationExpectedErrorFlags::Contains, 2);
    FLuauFlowWorldConfig& DefaultConfig = GetMutableDefault<ULuauFlowSettings>()->WorldConfig;
    TGuardValue<FLuauFlowWorldConfig> RestoreSettings(DefaultConfig, Invalid);
    {
        FLuauFlowTestWorld InvalidWorld(NM_Client);
        ULuauFlowSubsystem* Subsystem = InvalidWorld.GetSubsystem();
        if (!TestNotNull(TEXT("Client world subsystem"), Subsystem))
        {
            return false;
        }
        TestEqual(TEXT("Client net mode"), InvalidWorld.World->GetNetMode(), NM_Client);
        TestEqual(TEXT("Initialize faults an invalid client config"), Subsystem->GetVMState(), ELuauFlowVMState::Faulted);
        TestNull(TEXT("Invalid client config leaves no native runtime"), Subsystem->GetRuntime());
    }

    FLuauFlowWorldConfig Valid;
    Valid.ExecutionPreset = ELuauFlowExecutionPreset::ExternalSimulation;
    DefaultConfig = Valid;
    FLuauFlowTestWorld ValidWorld(NM_Client);
    ULuauFlowSubsystem* Subsystem = ValidWorld.GetSubsystem();
    if (!TestNotNull(TEXT("Client world subsystem"), Subsystem))
    {
        return false;
    }
    bool bConfiguredNativeRuntime = false;
    Subsystem->OnConfigureRuntimeDelegate.AddLambda([&](FLuauFlowRuntimeBootContext&)
    {
        bConfiguredNativeRuntime = true;
    });
    TestEqual(TEXT("Initialize accepts a valid passive config without a driver"),
        Subsystem->GetVMState(), ELuauFlowVMState::Passive);
    TestFalse(TEXT("Boot rejects an invalid passive config"), Subsystem->BootWithConfig(Invalid));
    TestEqual(TEXT("Boot faults an invalid passive config"), Subsystem->GetVMState(), ELuauFlowVMState::Faulted);
    TestNull(TEXT("Faulted client has no runtime"), Subsystem->GetRuntime());
    TestTrue(TEXT("Boot accepts a valid passive config without a driver"), Subsystem->BootWithConfig(Valid));
    TestEqual(TEXT("Valid client becomes passive"), Subsystem->GetVMState(), ELuauFlowVMState::Passive);
    TestNull(TEXT("Passive client has no runtime"), Subsystem->GetRuntime());
    TestFalse(TEXT("Client never configures a native runtime"), bConfiguredNativeRuntime);
    return true;
}
#endif

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuauFlowRuntimeIsolationTest, "LuauFlow.Core.RuntimeIsolation", LuauFlowTestFlags)

bool FLuauFlowRuntimeIsolationTest::RunTest(const FString&)
{
    FLuauFlowTestDriver First(ELuauFlowStepDriver::ExternalLogicFrame, 2);
    FLuauFlowTestDriver Second(ELuauFlowStepDriver::ExternalLogicFrame, 2);
    FLuauFlowTestWorld TestWorld;
    auto* Root = TestWorld.GetSubsystem();
    if (!TestNotNull(TEXT("Registry"), Root)) return false;
    auto* Child = Root->CreateRuntime(7);
    if (!TestNotNull(TEXT("Create nondefault context"), Child)) return false;
    TestNull(TEXT("No fallback for unknown keys"), Root->FindRuntime(9));
    TestNull(TEXT("Unique instance"), Root->CreateRuntime(7));
    TestTrue(TEXT("Default provider"), Root->RegisterStepDriverProvider(First));
    TestTrue(TEXT("Scoped provider"), Child->RegisterStepDriverProvider(Second));
    Child->OnConfigureRuntimeDelegate.AddLambda([](FLuauFlowRuntimeBootContext& Context)
    {
        lf::RuntimePolicy Policy;
        Policy.Limits.MaxEntities = 1;
        Context.SetPolicy(Policy);
    });
    FLuauFlowWorldConfig Config;
    Config.ExecutionPreset = ELuauFlowExecutionPreset::ExternalSimulation;
    if (!TestTrue(TEXT("Boot default"), Root->BootWithConfig(Config)) ||
        !TestTrue(TEXT("Boot child"), Child->BootWithConfig(Config))) return false;
    const uint64 FirstId = Root->GetRuntimeId();
    const uint64 SecondId = Child->GetRuntimeId();
    TestTrue(TEXT("Independent generations"), FirstId != SecondId);
    TestTrue(TEXT("Child policy"), Child->GetRuntime()->GetPolicyHash() != Root->GetRuntime()->GetPolicyHash());
    bool bDispatched = false;
    const auto Hook = Root->OnOutboundReadyDelegate.AddLambda([&](const uint8*, uint32, uint32, uint32)
    {
        bDispatched = true;
        TestFalse(TEXT("Nested step refused"), Child->ExecuteStep(Second.Token, 1, 0.01));
        TestFalse(TEXT("Nested destruction refused"), Root->DestroyRuntime(7));
    });
    TestTrue(TEXT("Default frame"), Root->ExecuteStep(First.Token, 10, 0.016));
    Root->OnOutboundReadyDelegate.Remove(Hook);
    TestTrue(TEXT("Borrow window observed"), bDispatched);
    TestTrue(TEXT("Independent clock"), Child->ExecuteStep(Second.Token, 1, 0.01));
    const auto Old = MoveTemp(Second.Token);
    TestTrue(TEXT("Restart only child"), Root->RestartRuntime(7));
    TestTrue(TEXT("Renew generation"), Child->GetRuntimeId() != SecondId);
    TestFalse(TEXT("Reject stale driver"), Child->ExecuteStep(Old, 1, 0.01));
    TestTrue(TEXT("New driver"), Child->ExecuteStep(Second.Token, 1, 0.01));
    TestTrue(TEXT("Release child"), Root->DestroyRuntime(7));
    TestNull(TEXT("Removed"), Root->FindRuntime(7));
    TestEqual(TEXT("Default generation unchanged"), Root->GetRuntimeId(), FirstId);
    TestTrue(TEXT("Default still advances"), Root->ExecuteStep(First.Token, 11, 0.016));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuauFlowObserveInstances, "LuauFlow.Core.ObserveExistingInstances", LuauFlowTestFlags)

bool FLuauFlowObserveInstances::RunTest(const FString&)
{
    const FLuauFlowTestScript Script(TEXT("local b = require('@luauflow/boot') require('@luauflow/core').name('RoomEntity') return b"));
    TArray<uint32> Observed, Removed;
    FLuauFlowTestWorld TestWorld;
    auto* Root = TestWorld.GetSubsystem();
    if (!TestTrue(TEXT("Create existing instances"), Script.bSaved && Root &&
        Root->CreateRuntime(900001) && Root->CreateRuntime(3) && Root->CreateRuntime(11))) return false;
    const auto Subscription = Root->ObserveInstances(
        FOnLuauFlowInstance::FDelegate::CreateLambda([&](ULuauFlowSubsystem& Instance) { Observed.Add(Instance.GetRuntimeKey()); }),
        FOnLuauFlowInstance::FDelegate::CreateLambda([&](ULuauFlowSubsystem& Instance) { Removed.Add(Instance.GetRuntimeKey()); }));
    const TArray<uint32> Keys{0, 3, 11, 900001};
    TestTrue(TEXT("Replay in key order including the default"), Observed == Keys);
    FLuauFlowWorldConfig Config;
    Config.EntryModule = Script.EntryModule;
    TArray<FLuauFlowRuntimeEntityRef> Refs;
    for (uint32 Key : Keys)
    {
        auto* Instance = Root->FindRuntime(Key);
        Instance->OnConfigureRuntimeDelegate.AddLambda([&Script](FLuauFlowRuntimeBootContext& Context)
        {
            Context.RegisterScriptRoot(TEXT("wp9-test"), Script.Directory);
        });
        if (!TestTrue(TEXT("Boot each world"), Instance->BootWithConfig(Config))) return false;
        const auto Id = Instance->GetRuntime()->GetNameTable().Find("RoomEntity");
        const auto Entity = Instance->CreateEntity(ELuauFlowHostType::Virtual, Id, 0, 0);
        TestTrue(TEXT("Instance-local EntityId"), Entity.IsValid() && (Refs.IsEmpty() || Refs[0].Entity == Entity));
        Refs.Add(FLuauFlowRuntimeEntityRef{Instance->GetRuntimeId(), Entity});
    }
    for (int32 Index = 0; Index < Keys.Num(); ++Index)
        for (int32 Other = 0; Other < Keys.Num(); ++Other)
            TestEqual(TEXT("Equal handle cannot cross generations"), Root->FindRuntime(Keys[Index])->IsCurrent(Refs[Other]), Index == Other);

    if (!TestTrue(TEXT("Recreate"), Root->DestroyRuntime(3) && Root->CreateRuntime(3))) return false;
    TestTrue(TEXT("Observe recreation"), Observed.Num() == 5 && Observed.Last() == 3 && Removed.Num() == 1 && Removed[0] == 3);
    Root->OnInstanceAdded.Remove(Subscription.Added);
    Root->OnInstanceRemoving.Remove(Subscription.Removing);
    Root->DestroyRuntime(3);
    TestEqual(TEXT("Unsubscribed"), Removed.Num(), 1);
    Observed.Reset();
    const auto DuringReplay = Root->ObserveInstances(
        FOnLuauFlowInstance::FDelegate::CreateLambda([&](ULuauFlowSubsystem& Instance)
        {
            Observed.Add(Instance.GetRuntimeKey());
            if (!Instance.GetRuntimeKey()) TestTrue(TEXT("Destroy a later key"), Root->DestroyRuntime(11));
        }),
        FOnLuauFlowInstance::FDelegate::CreateLambda([](ULuauFlowSubsystem&) {}));
    Root->OnInstanceAdded.Remove(DuringReplay.Added);
    Root->OnInstanceRemoving.Remove(DuringReplay.Removing);
    TestTrue(TEXT("Recheck each key before replay"), Observed.Num() == 2 && Observed[0] == 0 && Observed[1] == 900001);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuauFlowStepDriverSelectionTest, "LuauFlow.Core.StepDriverSelection", LuauFlowTestFlags)

bool FLuauFlowStepDriverSelectionTest::RunTest(const FString&)
{
    FLuauFlowTestDriver External(ELuauFlowStepDriver::ExternalLogicFrame, 2);
    FLuauFlowTestDriver Mass(ELuauFlowStepDriver::MassPhase, 3);
    FLuauFlowTestDriver Duplicate(ELuauFlowStepDriver::ExternalLogicFrame, 4);
    FLuauFlowTestDriver OtherWorldExternal(ELuauFlowStepDriver::ExternalLogicFrame, 2);
    FLuauFlowTestWorld TestWorld;
    FLuauFlowTestWorld OtherWorld;
    ULuauFlowSubsystem* Subsystem = TestWorld.GetSubsystem();
    ULuauFlowSubsystem* OtherSubsystem = OtherWorld.GetSubsystem();
    if (!TestNotNull(TEXT("Game world subsystem"), Subsystem) ||
        !TestNotNull(TEXT("Other game world subsystem"), OtherSubsystem))
    {
        return false;
    }

    FLuauFlowWorldConfig Config;
    Config.ExecutionPreset = ELuauFlowExecutionPreset::ExternalSimulation;
    AddExpectedError(TEXT("No step driver provider registered for ExternalLogicFrame"),
        EAutomationExpectedErrorFlags::Contains, 1, false);
    TestFalse(TEXT("Missing provider rejects Boot"), Subsystem->BootWithConfig(Config));
    if (ILuauFlowStepDriver* InstalledMass = Subsystem->FindStepDriver(ELuauFlowStepDriver::MassPhase))
    {
        // This fixture tests registration with and without a Mass provider in the same world.
        TestTrue(TEXT("Remove the project's unselected Mass capability"),
            Subsystem->UnregisterStepDriverProvider(*InstalledMass));
    }
    TestTrue(TEXT("Register Mass capability"), Subsystem->RegisterStepDriverProvider(Mass));
    TestTrue(TEXT("Register external provider"), Subsystem->RegisterStepDriverProvider(External));
    TestFalse(TEXT("Reject duplicate mode"), Subsystem->RegisterStepDriverProvider(Duplicate));
    TestTrue(TEXT("Register external provider in other world"), OtherSubsystem->RegisterStepDriverProvider(OtherWorldExternal));

    if (!TestTrue(TEXT("Boot external world"), Subsystem->BootWithConfig(Config)) ||
        !TestTrue(TEXT("Boot other external world"), OtherSubsystem->BootWithConfig(Config)))
    {
        return false;
    }
    TestEqual(TEXT("Selected external exactly once"), External.Selections, 1);
    TestEqual(TEXT("Mass capability never selected"), Mass.Selections, 0);
    TestFalse(TEXT("Selection callback cannot step during Boot"), External.bSteppedDuringSelection);
    TestFalse(TEXT("Nonselected provider cannot claim first frame"), Subsystem->ExecuteStep(Mass.Token, 10, 0.016));
    TestFalse(TEXT("Token from another runtime cannot claim first frame"),
        Subsystem->ExecuteStep(OtherWorldExternal.Token, 10, 0.016));
    TestFalse(TEXT("Selected driver cannot be unregistered"), Subsystem->UnregisterStepDriverProvider(External));
    TestTrue(TEXT("Unselected Mass capability can unregister"), Subsystem->UnregisterStepDriverProvider(Mass));

    int32 OutboundCount = 0;
    Subsystem->OnOutboundReadyDelegate.AddLambda([&](const uint8*, uint32, uint32, uint32 Frame)
    {
        ++OutboundCount;
        TestFalse(TEXT("Dispatch callback cannot advance another frame"),
            Subsystem->ExecuteStep(External.Token, Frame + 1, 0.016));
    });
    TestTrue(TEXT("Selected driver can advance the first frame"), Subsystem->ExecuteStep(External.Token, 10, 0.016));
    TestFalse(TEXT("Duplicate frame rejected"), Subsystem->ExecuteStep(External.Token, 10, 0.016));
    TestTrue(TEXT("Reentrant attempt left the next frame available"), Subsystem->ExecuteStep(External.Token, 11, 0.016));
    TestEqual(TEXT("One outbound observer call per frame"), OutboundCount, 2);
    TestFalse(TEXT("Queue requires a registered Mass consumer"), Subsystem->SubmitExternalFrame(External.Token, 12, 0.016));
    TestTrue(TEXT("Mass capability can register after Boot"), Subsystem->RegisterStepDriverProvider(Mass));
    TestFalse(TEXT("Unselected driver cannot queue a frame"), Subsystem->SubmitExternalFrame(Mass.Token, 12, 0.016));
    TestTrue(TEXT("Selected external provider can queue a frame"), Subsystem->SubmitExternalFrame(External.Token, 12, 0.016));
    TestFalse(TEXT("Duplicate queued frame rejected"), Subsystem->SubmitExternalFrame(External.Token, 12, 0.016));
    TestFalse(TEXT("Direct execution cannot skip an authorized frame"),
        Subsystem->ExecuteStep(External.Token, 13, 0.016));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuauFlowQueryProviderReadOnlyTest, "LuauFlow.Core.QueryProviderReadOnly", LuauFlowTestFlags)

bool FLuauFlowQueryProviderReadOnlyTest::RunTest(const FString&)
{
    struct FObservation
    {
        int32 Calls = 0;
        uint64 RuntimeId = 0;
        lf::ResolvedHandle Entity;
        lf::NameId ScriptName = 0;
        bool bRegistryContainsEntity = false;

        static int Query(lua_State* State, const FLuauFlowQueryContext& Context, void* UserData)
        {
            if (!UserData)
            {
                return 0;
            }
            FObservation& Observed = *static_cast<FObservation*>(UserData);
            ++Observed.Calls;
            Observed.RuntimeId = Context.GetRuntimeId();
            Observed.Entity = Context.CheckHandle(State, 1);
            Observed.ScriptName = Context.GetNameTable().Find("ReadOnlyQueryEntity");
            Observed.bRegistryContainsEntity = Context.GetHandleRegistry().IsValidExact(Observed.Entity.Handle);
            // The second argument is already on top of the Luau stack.
            return Observed.bRegistryContainsEntity ? 1 : 0;
        }
    } Observed;

    struct FProvider final : ILuauFlowQueryProvider
    {
        explicit FProvider(std::span<const FLuauFlowQueryFnMeta> InFunctions) : Functions(InFunctions) {}

        const FLuauFlowQueryFnMeta* GetFunctions(std::size_t& Count) const override
        {
            Count = Functions.size();
            return Functions.data();
        }

        std::span<const FLuauFlowQueryFnMeta> Functions;
    };

    const FLuauFlowTestScript Script(TEXT(R"lua(
local boot = require("@luauflow/boot")
local LF = require("@luauflow/core")
local HFSM = require("@luauflow/hfsm")
HFSM.register(LF.name("ReadOnlyQueryEntity"), HFSM.define({
    name = "ReadOnlyQueryEntity", initial = "Active", stateNames = { "Active" },
    states = { Active = { run = function(ctx)
        local result = LF.query.wp9ReadOnly(ctx.id, 37)
        assert(result == 37 and LF.requestDespawn(ctx, result))
    end } },
}))
return boot
)lua"));
    if (!TestTrue(TEXT("Write loose Luau test entry module"), Script.bSaved))
    {
        return false;
    }

    uint8 QueryResult = 0;
    FLuauFlowTestDriver External(ELuauFlowStepDriver::ExternalLogicFrame, 2);
    FLuauFlowTestWorld TestWorld;
    ULuauFlowSubsystem* Subsystem = TestWorld.GetSubsystem();
    if (!TestNotNull(TEXT("Game world subsystem"), Subsystem) ||
        !TestTrue(TEXT("Register the external driver"), Subsystem->RegisterStepDriverProvider(External)))
    {
        return false;
    }

    Subsystem->OnConfigureRuntimeDelegate.AddLambda([&](FLuauFlowRuntimeBootContext& Context)
    {
        const FLuauFlowQueryFnMeta Valid[] = {
            {"wp9ReadOnly", "(entity: number, result: number) -> number", &FObservation::Query, &Observed},
        };
        const FLuauFlowQueryFnMeta MissingFunction[] = {Valid[0], {"missingFunction", "() -> ()"}};
        const FLuauFlowQueryFnMeta EmptyName[] = {{"", "() -> ()", &FObservation::Query}};
        FProvider EmptyProvider(std::span<const FLuauFlowQueryFnMeta>{});
        FProvider InvalidProvider(MissingFunction);
        FProvider UnnamedProvider(EmptyName);
        FProvider ValidProvider(Valid);
        TestTrue(TEXT("Register query test script root"), Context.RegisterScriptRoot(TEXT("wp9-test"), Script.Directory));
        TestFalse(TEXT("Reject a null query provider"), Context.RegisterQueryProvider(nullptr));
        TestFalse(TEXT("Reject an empty query table"), Context.RegisterQueryProvider(&EmptyProvider));
        TestFalse(TEXT("Reject a missing query function"), Context.RegisterQueryProvider(&InvalidProvider));
        TestFalse(TEXT("Reject an empty query name"), Context.RegisterQueryProvider(&UnnamedProvider));
        TestTrue(TEXT("Register the query after rejecting invalid providers"), Context.RegisterQueryProvider(&ValidProvider));
        TestFalse(TEXT("Reject a duplicate query registration"), Context.RegisterQueryProvider(&ValidProvider));
    });

    FLuauFlowWorldConfig Config;
    Config.ExecutionPreset = ELuauFlowExecutionPreset::ExternalSimulation;
    Config.EntryModule = Script.EntryModule;
    if (!TestTrue(TEXT("Boot the query test script"), Subsystem->BootWithConfig(Config)))
    {
        return false;
    }

    const lf::Runtime& Runtime = *Subsystem->GetRuntime();
    const lf::NameId ScriptName = Runtime.GetNameTable().Find("ReadOnlyQueryEntity");
    constexpr std::uint64_t HostUserData = 0x1234;
    const FLuauFlowHandle Entity = Subsystem->CreateEntity(ELuauFlowHostType::Virtual, ScriptName, 0, HostUserData);
    if (!TestFalse(TEXT("Spawn the query test entity"), Entity.IsZero()))
    {
        return false;
    }

    Subsystem->OnOutboundReadyDelegate.AddLambda([&](const uint8* Data, uint32 Size, uint32 Count, uint32)
    {
        using FDespawn = lf::gen::Core::RequestDespawn;
        constexpr uint32 HeadersSize = sizeof(lf::FrameHeader) + sizeof(lf::MessageHeader);
        if (Count == 1 && Size == HeadersSize + FDespawn::WireSize &&
            lf::ReadUnaligned<lf::MessageHeader>(Data + sizeof(lf::FrameHeader)).MessageId == FDespawn::MessageId)
        {
            QueryResult = lf::ReadUnaligned<FDespawn>(Data + HeadersSize).Reason;
        }
    });
    TestTrue(TEXT("Advance an authorized frame containing the query"), Subsystem->ExecuteStep(External.Token, 1, 0.016));
    TestEqual(TEXT("Query updated the supplied UserData once"), Observed.Calls, 1);
    TestEqual(TEXT("Query sees the current Runtime ID"), Observed.RuntimeId, Runtime.GetRuntimeId());
    TestEqual(TEXT("CheckHandle resolves the full entity handle"), Observed.Entity.Handle.Raw, LuauFlow::FromUE(Entity).Raw);
    TestEqual(TEXT("CheckHandle resolves the entity host epoch"), Observed.Entity.HostEpoch, uint16{1});
    TestEqual(TEXT("CheckHandle resolves the entity host data"), Observed.Entity.HostUserData, HostUserData);
    TestEqual(TEXT("CheckHandle resolves the entity script name"), Observed.Entity.ScriptName, ScriptName);
    TestEqual(TEXT("Name table resolves the interned script name"), Observed.ScriptName, ScriptName);
    TestTrue(TEXT("Handle registry contains the resolved entity"), Observed.bRegistryContainsEntity);
    TestEqual(TEXT("Luau consumed the returned value"), QueryResult, uint8{37});
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuauFlowFrameWrapTest, "LuauFlow.Core.StepDriverFrameWrap", LuauFlowTestFlags)

bool FLuauFlowFrameWrapTest::RunTest(const FString&)
{
    const FLuauFlowTestScript Script(TEXT(R"lua(
local boot = require("@luauflow/boot")
local LF = require("@luauflow/core")
local HFSM = require("@luauflow/hfsm")
local Scheduler = require("@luauflow/scheduler")
HFSM.register(LF.name("WaitThroughWrap"), HFSM.define({
    name = "WaitThroughWrap", initial = "Waiting", stateNames = { "Waiting" },
    states = { Waiting = { run = function(ctx)
        assert(LF.frame() == 4294967295)
        Scheduler.waitFrames(ctx, 1)
        assert(LF.frame() == 0 and LF.requestDespawn(ctx, 7))
    end } },
}))
return boot
)lua"));
    if (!TestTrue(TEXT("Write loose Luau test entry module"), Script.bSaved))
    {
        return false;
    }
    FLuauFlowTestDriver External(ELuauFlowStepDriver::ExternalLogicFrame, 2);
    FLuauFlowTestWorld TestWorld;
    ULuauFlowSubsystem* Subsystem = TestWorld.GetSubsystem();
    if (!TestNotNull(TEXT("Game world subsystem"), Subsystem))
    {
        return false;
    }
    FLuauFlowWorldConfig Config;
    Config.ExecutionPreset = ELuauFlowExecutionPreset::ExternalSimulation;
    Config.EntryModule = Script.EntryModule;
    Subsystem->OnConfigureRuntimeDelegate.AddLambda([&](FLuauFlowRuntimeBootContext& Context)
    {
        TestEqual(TEXT("Boot context exposes the resolved driver mode"), Context.GetWorldConfig().StepDriverMode.GetValue(),
            ELuauFlowStepDriver::ExternalLogicFrame);
        TestTrue(TEXT("Register entry module alias during Boot"), Context.RegisterScriptRoot(TEXT("@wp9-test"), Script.Directory));
    });
    Subsystem->RegisterStepDriverProvider(External);
    if (!TestTrue(TEXT("Boot reads the registered entry module through UE VFS"), Subsystem->BootWithConfig(Config)))
    {
        return false;
    }

    const lf::NameId ScriptName = Subsystem->GetRuntime()->GetNameTable().Find("WaitThroughWrap");
    const FLuauFlowHandle Entity = Subsystem->CreateEntity(ELuauFlowHostType::Virtual, ScriptName, 0, 0);
    if (!TestFalse(TEXT("Spawn the waiting entity"), Entity.IsZero()))
    {
        return false;
    }
    using FDespawn = lf::gen::Core::RequestDespawn;
    TArray<uint32> ObservedFrames;
    Subsystem->OnOutboundReadyDelegate.AddLambda([&](const uint8* Data, uint32 Size, uint32 Count, uint32 Frame)
    {
        ObservedFrames.Add(Frame);
        if (Frame == MAX_uint32)
        {
            TestEqual(TEXT("Coroutine waits on its spawn frame"), Count, uint32{0});
        }
        else if (Frame == 0 && TestEqual(TEXT("Coroutine emitted one message on frame zero"), Count, uint32{1}) &&
            TestEqual(TEXT("RequestDespawn frame bytes"), Size,
                static_cast<uint32>(sizeof(lf::FrameHeader) + sizeof(lf::MessageHeader) + FDespawn::WireSize)))
        {
            const uint8* Message = Data + sizeof(lf::FrameHeader);
            TestEqual(TEXT("Coroutine requested despawn"), lf::ReadUnaligned<lf::MessageHeader>(Message).MessageId,
                FDespawn::MessageId);
            TestEqual(TEXT("Coroutine emitted its expected reason"),
                lf::ReadUnaligned<FDespawn>(Message + sizeof(lf::MessageHeader)).Reason, uint8{7});
        }
        else if (Frame == 1)
        {
            TestEqual(TEXT("Coroutine resumed only once"), Count, uint32{0});
        }
    });
    TestTrue(TEXT("First frame may be uint32 max"), Subsystem->ExecuteStep(External.Token, MAX_uint32, 0.016));
    TestTrue(TEXT("Frame zero follows uint32 max"), Subsystem->ExecuteStep(External.Token, 0, 0.016));
    TestTrue(TEXT("Frame one follows frame zero"), Subsystem->ExecuteStep(External.Token, 1, 0.016));
    TestTrue(TEXT("Outbound retains each uint32 logical index"), ObservedFrames == TArray<uint32>{MAX_uint32, 0, 1});
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuauFlowExternalFrameQueueTest, "LuauFlow.Core.ExternalFrameQueueOrder", LuauFlowTestFlags)

bool FLuauFlowExternalFrameQueueTest::RunTest(const FString&)
{
    FLuauFlowTestDriver External(ELuauFlowStepDriver::ExternalLogicFrame, 2);
    FLuauFlowTestDriver Mass(ELuauFlowStepDriver::MassPhase, 3);
    FLuauFlowTestWorld TestWorld;
    ULuauFlowSubsystem* Subsystem = TestWorld.GetSubsystem();
    if (!TestNotNull(TEXT("Game world subsystem"), Subsystem))
    {
        return false;
    }
    FLuauFlowWorldConfig Config;
    Config.ExecutionPreset = ELuauFlowExecutionPreset::ExternalSimulation;
    Subsystem->RegisterStepDriverProvider(External);
    ILuauFlowStepDriver* MassConsumer = Subsystem->FindStepDriver(ELuauFlowStepDriver::MassPhase);
    if (!MassConsumer)
    {
        if (!TestTrue(TEXT("Register a Mass queue consumer"), Subsystem->RegisterStepDriverProvider(Mass)))
        {
            return false;
        }
        MassConsumer = &Mass;
    }
    if (!TestTrue(TEXT("Boot external world"), Subsystem->BootWithConfig(Config)))
    {
        return false;
    }

    TArray<uint32> ObservedFrames;
    Subsystem->OnOutboundReadyDelegate.AddLambda([&](const uint8*, uint32, uint32, uint32 Frame)
    {
        ObservedFrames.Add(Frame);
    });
    constexpr double Dt = 0.016;
    TestTrue(TEXT("Execute first frame"), Subsystem->ExecuteStep(External.Token, 1, Dt));
    TestFalse(TEXT("An empty queue rejects the last executed frame"),
        Subsystem->SubmitExternalFrame(External.Token, 1, Dt));
    TestTrue(TEXT("Queue the latest legal successor of frame one"),
        Subsystem->SubmitExternalFrame(External.Token, 0x80000000u, Dt));
    TestTrue(TEXT("Queue the next successor using the authorized tail"),
        Subsystem->SubmitExternalFrame(External.Token, 0x80000001u, Dt));
    TestFalse(TEXT("Reject a predecessor of the authorized tail"),
        Subsystem->SubmitExternalFrame(External.Token, 0x80000000u, Dt));

    const FMassStepConsumerKey Key(*MassConsumer);
    for (uint32 Expected : {0x80000000u, 0x80000001u})
    {
        TArray<FLuauFlowPendingExternalFrame> Frames;
        Subsystem->DrainAuthorizedExternalFramesForMassPhase(Key, Frames);
        if (!TestEqual(TEXT("Mass can consume one authorized frame at a time"), Frames.Num(), 1))
        {
            return false;
        }
        TestEqual(TEXT("Consume in authorization order"), Frames[0].LogicalFrameIndex, Expected);
        TestTrue(TEXT("Execute the authorized frame"), Subsystem->ExecuteAuthorizedExternalFrameForMassPhase(Key, Frames[0]));
    }
    TestTrue(TEXT("Native runtime emitted all three frames in order"),
        ObservedFrames == TArray<uint32>{1, 0x80000000u, 0x80000001u});
    TestFalse(TEXT("The drained queue uses the new last executed frame"),
        Subsystem->SubmitExternalFrame(External.Token, 0x80000001u, Dt));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuauFlowDispatchShutdownTest, "LuauFlow.Core.DispatchShutdown", LuauFlowTestFlags)

bool FLuauFlowDispatchShutdownTest::RunTest(const FString&)
{
    const FLuauFlowTestScript Script(TEXT(R"lua(
local boot = require("@luauflow/boot")
local LF = require("@luauflow/core")
local HFSM = require("@luauflow/hfsm")
HFSM.register(LF.name("SignalShutdown"), HFSM.define({
    name = "SignalShutdown", initial = "Active", stateNames = { "Active" },
    states = { Active = { run = function(ctx)
        assert(LF.requestDespawn(ctx, 11))
    end } },
}))
return boot
)lua"));
    if (!TestTrue(TEXT("Write shutdown test entry module"), Script.bSaved))
    {
        return false;
    }
    for (bool bShutdownInDispatcher : {true, false})
    {
        FLuauFlowTestDriver External(ELuauFlowStepDriver::ExternalLogicFrame, 2);
        FLuauFlowTestDispatcher Dispatcher;
        FLuauFlowTestWorld TestWorld;
        ULuauFlowSubsystem* Subsystem = TestWorld.GetSubsystem();
        if (!TestNotNull(TEXT("Game world subsystem"), Subsystem))
        {
            return false;
        }

        FLuauFlowWorldConfig Config;
        Config.ExecutionPreset = ELuauFlowExecutionPreset::ExternalSimulation;
        Config.EntryModule = Script.EntryModule;
        Subsystem->RegisterStepDriverProvider(External);
        Subsystem->OnConfigureRuntimeDelegate.AddLambda([&](FLuauFlowRuntimeBootContext& Context)
        {
            TestTrue(TEXT("Register shutdown test script root"), Context.RegisterScriptRoot(TEXT("wp9-test"), Script.Directory));
            TestTrue(TEXT("Register virtual host dispatcher"), Context.RegisterHostDispatcher(lf::HostType::Virtual, &Dispatcher));
        });
        if (!TestTrue(TEXT("Boot shutdown test"), Subsystem->BootWithConfig(Config)))
        {
            return false;
        }

        using FDespawn = lf::gen::Core::RequestDespawn;
        const FLuauFlowStepDriverToken Token = MoveTemp(External.Token);
        const auto RequestShutdown = [&]
        {
            Subsystem->Deinitialize();
            TestNotNull(TEXT("Native runtime remains alive during dispatch"), Subsystem->GetRuntime());
            TestFalse(TEXT("Another step cannot start after shutdown is requested"),
                Subsystem->ExecuteStep(Token, 1, 0.016));
        };
        Dispatcher.OnDispatch = [&](const lf::MessageView& Message)
        {
            if (bShutdownInDispatcher)
            {
                RequestShutdown();
                TestEqual(TEXT("Dispatcher still borrows its original payload"),
                    lf::ReadUnaligned<FDespawn>(Message.Payload).Reason, uint8{11});
            }
        };
        int32 ObserverCalls = 0;
        Subsystem->OnOutboundReadyDelegate.AddLambda([&](const uint8* Data, uint32 Size, uint32 Count, uint32)
        {
            ++ObserverCalls;
            if (!bShutdownInDispatcher)
            {
                RequestShutdown();
            }
            if (TestEqual(TEXT("Outbound frame contains one message"), Count, uint32{1}) &&
                TestEqual(TEXT("Outbound bytes remain borrowed through the callback"), Size,
                    static_cast<uint32>(sizeof(lf::FrameHeader) + sizeof(lf::MessageHeader) + FDespawn::WireSize)))
            {
                TestEqual(TEXT("Observer still borrows its original payload"),
                    lf::ReadUnaligned<FDespawn>(Data + sizeof(lf::FrameHeader) + sizeof(lf::MessageHeader)).Reason, uint8{11});
            }
        });
        const lf::NameId ScriptName = Subsystem->GetRuntime()->GetNameTable().Find("SignalShutdown");
        const FLuauFlowHandle Entity = Subsystem->CreateEntity(ELuauFlowHostType::Virtual, ScriptName, 0, 0);
        TestFalse(TEXT("Spawn shutdown test entity"), Entity.IsZero());
        Subsystem->ExecuteStep(Token, 0, 0.016);
        TestEqual(TEXT("Host dispatch completed"), Dispatcher.Calls, 1);
        TestEqual(TEXT("Observer completed"), ObserverCalls, 1);
        TestNull(TEXT("Native runtime released before ExecuteStep returns"), Subsystem->GetRuntime());
        TestEqual(TEXT("Subsystem is deinitialized"), Subsystem->GetVMState(), ELuauFlowVMState::Uninitialized);
        TestFalse(TEXT("Deinitialized driver cannot step"), Subsystem->ExecuteStep(Token, 1, 0.016));
    }
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuauFlowPresentationWireTest, "LuauFlow.Core.PresentationWireAndCatalog", LuauFlowTestFlags)

bool FLuauFlowPresentationWireTest::RunTest(const FString&)
{
    const auto RoundTrip = [this](FLuauFlowSyncedState Value, int64 ExpectedBits)
    {
        FBitWriter Writer(56);
        bool bSuccess = false;
        Value.NetSerialize(Writer, nullptr, bSuccess);
        TestTrue(TEXT("Save presentation state"), bSuccess);
        TestEqual(TEXT("Exact wire bit count"), Writer.GetNumBits(), ExpectedBits);

        FLuauFlowSyncedState Decoded;
        Decoded.StateFlags = MAX_uint32;
        Decoded.Stance = 15;
        Decoded.ActionId = 99;
        Decoded.ActionCounter = 222;
        Decoded.Reserved = 1;
        Decoded.LookAt.Raw = 1;
        FBitReader Reader(Writer.GetData(), Writer.GetNumBits());
        Decoded.NetSerialize(Reader, nullptr, bSuccess);
        TestTrue(TEXT("Load presentation state"), bSuccess);
        TestEqual(TEXT("Flags"), Decoded.StateFlags, Value.StateFlags);
        TestEqual(TEXT("Stance"), Decoded.Stance, FMath::Min<uint8>(Value.Stance, 15));
        TestEqual(TEXT("ActionId"), Decoded.ActionId, Value.ActionId);
        TestEqual(TEXT("Counter omitted at idle"), Decoded.ActionCounter, Value.ActionId ? Value.ActionCounter : uint8{0});
        TestEqual(TEXT("Reserved cleared"), Decoded.Reserved, uint8{0});
        TestTrue(TEXT("LookAt is omitted"), Decoded.LookAt.IsZero());
    };

    FLuauFlowSyncedState State;
    State.StateFlags = 0x0123;
    State.ActionCounter = 222;
    RoundTrip(State, 20);
    State.Stance = 7;
    RoundTrip(State, 24);
    State.ActionId = 12;
    RoundTrip(State, 40);
    State.StateFlags |= 0x45670000u;
    State.Stance = 255;
#if !UE_BUILD_SHIPPING
    AddExpectedMessagePlain(TEXT("synced stance 255 exceeds 15 and will be clamped"), ELogVerbosity::Warning);
#endif
    RoundTrip(State, 56);

    ULuauFlowActionCatalog* Catalog = NewObject<ULuauFlowActionCatalog>(GetTransientPackage());
    Catalog->Entries = {{TEXT("HitReact"), 2, 350}, {TEXT("Attack"), 1, 600}};
    uint64 Hash = 0;
    FString Error;
    TestTrue(TEXT("Hash catalog in UTF-8 name order"), Catalog->ComputeActionCatalogHash(Hash, Error));
    TestEqual(TEXT("Cross-platform catalog golden vector"), Hash, uint64{0x7B6BC32079D18C4Bull});
    lf::Runtime Runtime;
    lf::ActionCatalog NativeCatalog;
    TestTrue(TEXT("Export catalog"), Catalog->ExportTo(Runtime, NativeCatalog, Error));
    TestTrue(TEXT("Native catalog is frozen"), NativeCatalog.IsFrozen());
    TestEqual(TEXT("Native hash matches asset hash"), static_cast<uint64>(NativeCatalog.ComputeHash()), Hash);
    TestEqual(TEXT("Attack is interned before HitReact"), Runtime.GetNameTable().Find("Attack"), lf::NameId{1});
    TestEqual(TEXT("HitReact is interned second"), Runtime.GetNameTable().Find("HitReact"), lf::NameId{2});

    Catalog->Entries = {{TEXT("\U00010000"), 4, 200}, {TEXT("\uE000"), 3, 100}};
    lf::Runtime UnicodeRuntime;
    TestTrue(TEXT("Export UTF-8 action names"), Catalog->ExportTo(UnicodeRuntime, NativeCatalog, Error));
    TestEqual(TEXT("U+E000 sorts before U+10000 in UTF-8 byte order"),
        UnicodeRuntime.GetNameTable().Find("\xEE\x80\x80"), lf::NameId{1});
    TestEqual(TEXT("U+10000 is interned second"),
        UnicodeRuntime.GetNameTable().Find("\xF0\x90\x80\x80"), lf::NameId{2});
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuauFlowCatalogOrderTest, "LuauFlow.Core.CatalogOrder", LuauFlowTestFlags)

bool FLuauFlowCatalogOrderTest::RunTest(const FString&)
{
    const FLuauFlowTestScript Script(TEXT(R"lua(
local boot = require("@luauflow/boot")
local LF = require("@luauflow/core")
local HFSM = require("@luauflow/hfsm")
local attack, hitReact = LF.name("Attack"), LF.name("HitReact")
assert(LF.actionId(attack) == 1 and LF.actionId(hitReact) == 2)
HFSM.register(LF.name("CatalogSignals"), HFSM.define({
    name = "CatalogSignals", initial = "Active", stateNames = { "Active" },
    states = { Active = { run = function(ctx)
        assert(LF.emitSignal(ctx, attack, 1) and LF.emitSignal(ctx, hitReact, 2))
    end } },
}))
return boot
)lua"));
    if (!TestTrue(TEXT("Write catalog test entry module"), Script.bSaved))
    {
        return false;
    }

    ULuauFlowActionCatalog* Forward = NewObject<ULuauFlowActionCatalog>();
    ULuauFlowActionCatalog* Reverse = NewObject<ULuauFlowActionCatalog>();
    Forward->Entries = {{TEXT("Attack"), 1, 600}, {TEXT("HitReact"), 2, 350}};
    Reverse->Entries = {Forward->Entries[1], Forward->Entries[0]};

    const auto Capture = [&](ULuauFlowActionCatalog* Catalog, TArray<uint8>& OutBytes, uint64& OutHash,
        TArray<lf::NameId>& OutNames)
    {
        FLuauFlowTestDriver External(ELuauFlowStepDriver::ExternalLogicFrame, 2);
        FLuauFlowTestWorld TestWorld;
        ULuauFlowSubsystem* Subsystem = TestWorld.GetSubsystem();
        if (!TestNotNull(TEXT("Game world subsystem"), Subsystem))
        {
            return false;
        }
        FLuauFlowWorldConfig Config;
        Config.ExecutionPreset = ELuauFlowExecutionPreset::ExternalSimulation;
        Config.EntryModule = Script.EntryModule;
        Config.bEnableCorePresentation = true;
        Config.ActionCatalog = Catalog;
        Subsystem->RegisterStepDriverProvider(External);
        Subsystem->OnConfigureRuntimeDelegate.AddLambda([&](FLuauFlowRuntimeBootContext& Context)
        {
            TestTrue(TEXT("Register catalog test script root"), Context.RegisterScriptRoot(TEXT("wp9-test"), Script.Directory));
        });
        if (!TestTrue(TEXT("Boot catalog test"), Subsystem->BootWithConfig(Config)))
        {
            return false;
        }

        OutHash = Subsystem->GetActionCatalogHash();
        const auto& Names = Subsystem->GetRuntime()->GetNameTable();
        OutNames = {Names.Find("Attack"), Names.Find("HitReact")};
        Subsystem->OnOutboundReadyDelegate.AddLambda([&](const uint8* Data, uint32 Size, uint32 Count, uint32)
        {
            TestEqual(TEXT("Both catalog names were used in outbound messages"), Count, uint32{2});
            OutBytes.Append(Data, Size);
        });
        const FLuauFlowHandle Entity = Subsystem->CreateEntity(ELuauFlowHostType::Virtual, Names.Find("CatalogSignals"), 0, 0);
        return TestFalse(TEXT("Spawn catalog test entity"), Entity.IsZero()) &&
            TestTrue(TEXT("Emit catalog signals"), Subsystem->ExecuteStep(External.Token, 0, 0.016));
    };

    TArray<uint8> ForwardBytes, ReverseBytes;
    TArray<lf::NameId> ForwardNames, ReverseNames;
    uint64 ForwardHash = 0, ReverseHash = 0;
    if (!Capture(Forward, ForwardBytes, ForwardHash, ForwardNames) ||
        !Capture(Reverse, ReverseBytes, ReverseHash, ReverseNames))
    {
        return false;
    }
    TestEqual(TEXT("Both asset orders produce the same hash"), ForwardHash, ReverseHash);
    TestTrue(TEXT("Both asset orders assign the same NameIds"), ForwardNames == ReverseNames);
    TestTrue(TEXT("Both asset orders emit identical Outbound bytes"), !ForwardBytes.IsEmpty() && ForwardBytes == ReverseBytes);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuauFlowWatchdogTest, "LuauFlow.Core.WatchdogPhases", LuauFlowTestFlags)

bool FLuauFlowWatchdogTest::RunTest(const FString&)
{
    const auto Defaults = ULuauFlowSubsystem::ResolveConfig({});
    TestEqual(TEXT("Every safepoint by default"), Defaults.PerformanceConfig.WatchdogClockInterval, 1u);
    TestTrue(TEXT("Adaptive by default"), Defaults.PerformanceConfig.GarbageCollection == ELuauFlowGCMode::Adaptive);
    TestEqual(TEXT("Boot default"), Defaults.BootWatchdogMs.GetValue(), UE_BUILD_SHIPPING ? 0u : 2000u);
    TestEqual(TEXT("Reload default"), Defaults.HotReloadWatchdogMs.GetValue(), UE_BUILD_SHIPPING ? 0u : 1000u);
    TestEqual(TEXT("First step inherits regular"), Defaults.FirstStepWatchdogMs.GetValue(), UE_BUILD_SHIPPING ? 0u : 50u);
    FLuauFlowTestScript Script(TEXT("return require('@luauflow/boot')"));
    if (!TestTrue(TEXT("Write watchdog test entry"), Script.bSaved))
    {
        return false;
    }
    const auto CheckBudgets = [this, &Script](FLuauFlowWorldConfig Config, uint32 Boot, uint32 Reload,
        uint32 First, uint32 Regular)
    {
        FLuauFlowTestDriver Driver(ELuauFlowStepDriver::ExternalLogicFrame, 2);
        FLuauFlowTestWorld World;
        auto* Flow = World.GetSubsystem();
        Config.ExecutionPreset = ELuauFlowExecutionPreset::ExternalSimulation;
        Config.PerformanceConfig.GarbageCollection = ELuauFlowGCMode::Fixed;
        Config.PerformanceConfig.WatchdogClockInterval = 32;
        Config.ScriptRoots.Add(TEXT("wp9-test"), Script.Directory);
        Config.EntryModule = Script.EntryModule;
        if (!TestNotNull(TEXT("Game subsystem"), Flow) ||
            !TestTrue(TEXT("External driver"), Flow->RegisterStepDriverProvider(Driver)) ||
            !TestTrue(TEXT("Boot watchdog fixture"), Flow->BootWithConfig(Config)))
        {
            return false;
        }
        const auto* Native = Flow->GetRuntime();
        TestEqual(TEXT("Preserve clock sampling"), Flow->GetWorldConfig().PerformanceConfig.WatchdogClockInterval, 32u);
        TestTrue(TEXT("Preserve fixed GC"), Flow->GetWorldConfig().PerformanceConfig.GarbageCollection == ELuauFlowGCMode::Fixed);
        TestEqual(TEXT("Native Boot budget"), Native->GetBootTimings().BudgetMs, UE_BUILD_SHIPPING ? 0u : Boot);
        TestTrue(TEXT("Run first frame"), Flow->ExecuteStep(Driver.Token, 42, 0.016));
        TestEqual(TEXT("Actual first frame budget"), Native->GetStats().LastStepWatchdogMs, UE_BUILD_SHIPPING ? 0u : First);
        TestTrue(TEXT("Reload between frames"), Flow->ExecuteHotReloadNow({Script.EntryModule}).Status == lf::HotReloadStatus::Ok);
        TestEqual(TEXT("Native HotReload budget"), Native->GetHotReloadTimings().BudgetMs, UE_BUILD_SHIPPING ? 0u : Reload);
        TestTrue(TEXT("Run regular frame"), Flow->ExecuteStep(Driver.Token, 43, 0.016));
        TestEqual(TEXT("Regular frame after reload"), Native->GetStats().LastStepWatchdogMs, UE_BUILD_SHIPPING ? 0u : Regular);
        return true;
    };
    FLuauFlowWorldConfig Config;
    Config.ScriptWatchdogMs = 73u;
    Config.BootWatchdogMs = 900u;
    Config.HotReloadWatchdogMs = 810u;
    {
        const TGuardConsoleVariable<int32> Master(TEXT("luauflow.watchdog.Ms"), 91);
        const TGuardConsoleVariable<int32> Boot(TEXT("luauflow.watchdog.BootMs"), -1);
        const TGuardConsoleVariable<int32> Reload(TEXT("luauflow.watchdog.HotReloadMs"), -1);
        const TGuardConsoleVariable<int32> First(TEXT("luauflow.watchdog.FirstStepMs"), -1);
        if (!CheckBudgets(Config, 900, 810, 91, 91)) { return false; }
    }
    Config.FirstStepWatchdogMs = 1000u;
    const TGuardConsoleVariable<int32> Master(TEXT("luauflow.watchdog.Ms"), -1);
    const TGuardConsoleVariable<int32> Boot(TEXT("luauflow.watchdog.BootMs"), 950);
    const TGuardConsoleVariable<int32> Reload(TEXT("luauflow.watchdog.HotReloadMs"), 0);
    const TGuardConsoleVariable<int32> First(TEXT("luauflow.watchdog.FirstStepMs"), 125);
    if (!CheckBudgets(Config, 950, 0, 125, 73)) { return false; }
    Config.ScriptWatchdogMs = 0u;
    return CheckBudgets(Config, 0, 0, 0, 0);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuauFlowManualGCTest, "LuauFlow.Core.ManualGC", LuauFlowTestFlags)

bool FLuauFlowManualGCTest::RunTest(const FString&)
{
    const TGuardConsoleVariable<int32> DisableIncrementalGC(TEXT("luauflow.gc.StepKB"), 0);
    FLuauFlowTestDriver External(ELuauFlowStepDriver::ExternalLogicFrame, 2);
    FLuauFlowTestWorld TestWorld;
    ULuauFlowSubsystem* Subsystem = TestWorld.GetSubsystem();
    if (!TestNotNull(TEXT("Game world subsystem"), Subsystem))
    {
        return false;
    }
    FLuauFlowWorldConfig Config;
    Config.ExecutionPreset = ELuauFlowExecutionPreset::ExternalSimulation;
    Subsystem->RegisterStepDriverProvider(External);
    if (!TestTrue(TEXT("Boot with incremental GC disabled"), Subsystem->BootWithConfig(Config)))
    {
        return false;
    }

    const lf::Runtime* Runtime = Subsystem->GetRuntime();
    const uint64 InitialGCNanoseconds = Runtime->GetStats().GCNanoseconds;
    TestTrue(TEXT("Complete a frame without a GC request"), Subsystem->ExecuteStep(External.Token, 0, 0.016));
    TestEqual(TEXT("EndStep performed no incremental GC"), Runtime->GetStats().GCNanoseconds, InitialGCNanoseconds);
    {
        const TGuardConsoleVariable<int32> RequestManualGC(TEXT("luauflow.gc.Manual"), 1);
        TestTrue(TEXT("Complete the frame that handles the manual GC request"), Subsystem->ExecuteStep(External.Token, 1, 0.016));
    }
    const uint64 ManualGCNanoseconds = Runtime->GetStats().GCNanoseconds;
    TestTrue(TEXT("Manual GC completed even with no incremental GC budget"), ManualGCNanoseconds > InitialGCNanoseconds);
    TestTrue(TEXT("Complete a frame after consuming the manual GC request"), Subsystem->ExecuteStep(External.Token, 2, 0.016));
    TestEqual(TEXT("Manual GC ran only once"), Runtime->GetStats().GCNanoseconds, ManualGCNanoseconds);
    return true;
}

#endif
