// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#include "LuauFlowSubsystem.h"
#include "LuauFlowUEConvert.h"

#include "Engine/Level.h"
#include "Engine/World.h"
#include "LuauFlowRuntimeModule.h"
#include "LuauFlowSettings.h"
#include "LuauFlowStats.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include "Templates/UnrealTemplate.h"
#include "UObject/StrongObjectPtr.h"
#if ENABLE_VISUAL_LOG && !UE_BUILD_SHIPPING
#include "VisualLogger/VisualLogger.h"
#endif
#include "lua.h"
#include "luauflow/generated/CoreDeterminism.buffer.gen.hpp"
#include "luauflow/generated/CorePresentation.buffer.gen.hpp"
#include "luauflow/generated/CoreRealtime.buffer.gen.hpp"
#include "luauflow/replay.hpp"
#include <string>
#include <type_traits>
#include <vector>

namespace
{
thread_local bool GLuauFlowDriving = false;
}

class FLuauFlowStepTickFunction final : public FTickFunction, public ILuauFlowStepDriver
{
public:
    static constexpr uint64 DriverId = 1;

    FLuauFlowStepTickFunction()
    {
        TickGroup = TG_PrePhysics;
        bCanEverTick = true;
        bStartWithTickEnabled = true;
    }

    ELuauFlowStepDriver GetDriverMode() const override { return ELuauFlowStepDriver::DefaultWorldTick; }
    uint64 GetDriverId() const override { return DriverId; }

    void OnSelected(ULuauFlowSubsystem* InSubsystem, FLuauFlowStepDriverToken InToken) override
    {
        Subsystem = InSubsystem;
        Token = MoveTemp(InToken);
        NextFrameIndex = 0;
        SetTickFunctionEnable(true);
        RegisterTickFunction(Subsystem->GetWorld()->PersistentLevel);
    }

    void OnDeselected() override
    {
        UnRegisterTickFunction();
        Subsystem = nullptr;
        Token = FLuauFlowStepDriverToken();
    }

    void ExecuteTick(float DeltaTime, ELevelTick, ENamedThreads::Type,
        const FGraphEventRef&) override
    {
        if (Subsystem->ExecuteStep(Token, NextFrameIndex, DeltaTime))
        {
            ++NextFrameIndex;
        }
    }

    FString DiagnosticMessage() override { return TEXT("LuauFlow DefaultWorldTick"); }

private:
    ULuauFlowSubsystem* Subsystem = nullptr;
    FLuauFlowStepDriverToken Token;
    uint32 NextFrameIndex = 0;
};

#include UE_INLINE_GENERATED_CPP_BY_NAME(LuauFlowSubsystem)

class ULuauFlowSubsystem::FQueryProviderAdapter final : public lf::IQueryProvider
{
public:
    bool Initialize(const ILuauFlowQueryProvider& Provider)
    {
        std::size_t Count = 0;
        const FLuauFlowQueryFnMeta* ProviderFunctions = Provider.GetFunctions(Count);
        if (!ProviderFunctions || Count == 0)
        {
            return false;
        }

        // Native metadata borrows these strings and binding addresses until Runtime is destroyed.
        Bindings.reserve(Count);
        Functions.reserve(Count);
        for (std::size_t Index = 0; Index < Count; ++Index)
        {
            const FLuauFlowQueryFnMeta& Query = ProviderFunctions[Index];
            if (!Query.Name || !*Query.Name || !Query.Signature || !Query.Function)
            {
                return false;
            }

            FBinding& Binding = Bindings.emplace_back(Query.Name, Query.Signature, Query.Function, Query.UserData);
            Functions.push_back({Binding.Name.c_str(), Binding.Signature.c_str(),
                &QueryTrampoline, &Binding, Query.bDeterministic});
        }
        return true;
    }

    const lf::NativeFnMeta* GetFunctions(std::size_t& Count) const override
    {
        Count = Functions.size();
        return Functions.data();
    }

private:
    struct FBinding
    {
        std::string Name;
        std::string Signature;
        FLuauFlowQueryFn Function;
        void* UserData;
    };

    static int QueryTrampoline(lua_State* State, lf::Runtime& Runtime, void* UserData)
    {
        const FBinding* Binding = static_cast<const FBinding*>(UserData);
        if (!State || !Binding || !Binding->Function)
        {
            return 0;
        }

        static_assert(std::is_trivially_destructible_v<FLuauFlowQueryContext>);
        const FLuauFlowQueryContext Context(Runtime);
        return Binding->Function(State, Context, Binding->UserData);
    }

    std::vector<FBinding> Bindings;
    std::vector<lf::NativeFnMeta> Functions;
};

const lf::Runtime& FLuauFlowQueryContext::GetRuntime() const
{
    return Runtime;
}

lf::ResolvedHandle LuauFlow::ResolveHandle(const ULuauFlowSubsystem& Subsystem, uint64 EntityId)
{
    const lf::Runtime* Runtime = Subsystem.GetRuntime();
    return Runtime ? Runtime->GetHandleRegistry().ResolveById(EntityId) : lf::ResolvedHandle{};
}

lf::ResolvedHandle FLuauFlowQueryContext::CheckHandle(lua_State* State, int Index) const
{
    return Runtime.CheckHandle(State, Index);
}

int FLuauFlowQueryContext::GetArgCount(lua_State* State) const
{
    return lua_gettop(State);
}

bool FLuauFlowQueryContext::GetNumber(lua_State* State, int Index, double& Out) const
{
    int bIsNumber = 0;
    const double Value = lua_tonumberx(State, Index, &bIsNumber);
    if (bIsNumber)
    {
        Out = Value;
    }
    return bIsNumber != 0;
}

void FLuauFlowQueryContext::PushNil(lua_State* State) const
{
    lua_pushnil(State);
}

void FLuauFlowQueryContext::PushBool(lua_State* State, bool Value) const
{
    lua_pushboolean(State, Value);
}

void FLuauFlowQueryContext::PushNumber(lua_State* State, double Value) const
{
    lua_pushnumber(State, Value);
}

void FLuauFlowQueryContext::PushVector(lua_State* State, float X, float Y, float Z) const
{
    lua_pushvector(State, X, Y, Z);
}

void FLuauFlowQueryContext::PushString(lua_State* State, std::string_view Value) const
{
    lua_pushlstring(State, Value.empty() ? "" : Value.data(), Value.size());
}

#if WITH_DEV_AUTOMATION_TESTS
int FLuauFlowQueryContext::BreakDebugStepForTest(lua_State* State) const
{
    return const_cast<lf::Runtime&>(Runtime).BreakDebugStep(State);
}
#endif

const lf::HandleRegistry& FLuauFlowQueryContext::GetHandleRegistry() const
{
    return Runtime.GetHandleRegistry();
}

const lf::NameTable& FLuauFlowQueryContext::GetNameTable() const
{
    return Runtime.GetNameTable();
}

uint64 FLuauFlowQueryContext::GetRuntimeId() const
{
    return Runtime.GetRuntimeId();
}

namespace
{
lf::RuntimePerformanceConfig ToNativePerformance(const FLuauFlowPerformanceConfig& Config)
{
    return {static_cast<lf::GCMode>(Config.GarbageCollection), Config.WatchdogClockInterval};
}

FLuauFlowWorldConfig ApplyPreset(const FLuauFlowWorldConfig& Config)
{
    const bool bCoreDeterministic = Config.ExecutionPreset == ELuauFlowExecutionPreset::CoreDeterministic;
    const bool bExternalSimulation = Config.ExecutionPreset == ELuauFlowExecutionPreset::ExternalSimulation;
    const bool bExternalDriver = bExternalSimulation || bCoreDeterministic;

    FLuauFlowWorldConfig Resolved = Config;
    Resolved.VMNodePolicy = bCoreDeterministic
        ? ELuauFlowVMNodePolicy::AllSimulationNodes : ELuauFlowVMNodePolicy::AuthorityOnly;
    Resolved.EntitySpawnPolicy = bExternalDriver
        ? ELuauFlowEntitySpawnPolicy::ExternalCommandOnly : ELuauFlowEntitySpawnPolicy::HostLifecycleAuto;
    Resolved.StepDriverMode = bExternalDriver
        ? ELuauFlowStepDriver::ExternalLogicFrame : ELuauFlowStepDriver::DefaultWorldTick;
    Resolved.bDeterministicExecution = bCoreDeterministic;
    Resolved.CompletionAuthority = bCoreDeterministic ? ELuauFlowCompletionAuthority::CoreDeterministicSim
        : bExternalSimulation ? ELuauFlowCompletionAuthority::ProjectSimulation : ELuauFlowCompletionAuthority::HostExecutor;
    Resolved.bEnableNativeCodegen = !bCoreDeterministic;
    Resolved.ScriptWatchdogMs = bCoreDeterministic || UE_BUILD_SHIPPING ? 0u : lf::RuntimeConfig{}.WatchdogMs;
    return Resolved;
}

void ApplyOverrides(FLuauFlowWorldConfig& Resolved, const FLuauFlowWorldConfig& Overrides)
{
    Resolved.VMNodePolicy = Overrides.VMNodePolicy.Get(Resolved.VMNodePolicy.GetValue());
    Resolved.EntitySpawnPolicy = Overrides.EntitySpawnPolicy.Get(Resolved.EntitySpawnPolicy.GetValue());
    Resolved.StepDriverMode = Overrides.StepDriverMode.Get(Resolved.StepDriverMode.GetValue());
    Resolved.bDeterministicExecution = Overrides.bDeterministicExecution.Get(Resolved.bDeterministicExecution.GetValue());
    Resolved.CompletionAuthority = Overrides.CompletionAuthority.Get(Resolved.CompletionAuthority.GetValue());
    Resolved.bEnableNativeCodegen = Overrides.bEnableNativeCodegen.Get(Resolved.bEnableNativeCodegen.GetValue());
    Resolved.ScriptWatchdogMs = Overrides.ScriptWatchdogMs.Get(Resolved.ScriptWatchdogMs.GetValue());
}

FLuauFlowWorldConfig ResolveWorldConfig(const FLuauFlowWorldConfig& Overrides, bool bUseConsole)
{
    using namespace LuauFlow::RuntimeConsole;
    FLuauFlowWorldConfig World = ApplyPreset(Overrides);
    ApplyOverrides(World, Overrides);
    const bool bDeterministic = World.bDeterministicExecution.GetValue();
    const auto Select = [](int32 Console, uint32 Fallback)
    {
        return Console >= 0 ? static_cast<uint32>(Console) : Fallback;
    };
    // Keep explicit incompatible deterministic master settings visible to ValidateConfig.
    uint32 Regular = World.ScriptWatchdogMs.GetValue();
    if (UE_BUILD_SHIPPING)
    {
        Regular = 0;
    }
    else if (bUseConsole && !bDeterministic && Regular)
    {
        Regular = Select(GetWatchdogMs(), Regular);
    }
    World.ScriptWatchdogMs = Regular;
    const bool bEnabled = Regular && !bDeterministic;
    const lf::RuntimeConfig Defaults;
    World.BootWatchdogMs = bEnabled ? Select(bUseConsole ? GetBootWatchdogMs() : -1,
        Overrides.BootWatchdogMs.Get(Defaults.BootWatchdogMs)) : 0u;
    World.HotReloadWatchdogMs = bEnabled ? Select(bUseConsole ? GetHotReloadWatchdogMs() : -1,
        Overrides.HotReloadWatchdogMs.Get(Defaults.HotReloadWatchdogMs)) : 0u;
    World.FirstStepWatchdogMs = bEnabled ? Select(bUseConsole ? GetFirstStepWatchdogMs() : -1,
        Overrides.FirstStepWatchdogMs.Get(Regular)) : 0u;
    return World;
}

void LogLoadTimings(const TCHAR* Phase, const FString& Entry, const lf::ModuleLoadTimings& T)
{
    if (LuauFlow::RuntimeConsole::LogWatchdogTimings())
    {
        UE_LOG(LogLuauFlow, Display, TEXT("Phase=%s Entry=%s Budget=%ums Elapsed=%.3fms Modules=%u ")
            TEXT("Read=%.3fms Compile=%.3fms Load=%.3fms Codegen=%.3fms Execute=%.3fms SlowestModule=%s SlowestModuleMs=%.3f"),
            Phase, *Entry, T.BudgetMs, T.ElapsedMs, T.ModuleCount, T.ReadMs, T.CompileMs, T.LoadMs, T.CodegenMs,
            T.ExecuteMs, UTF8_TO_TCHAR(T.SlowestModule.c_str()), T.SlowestModuleMs);
    }
}
}

lf::SchemaStatus FLuauFlowRuntimeBootContext::RegisterSchema(std::string_view Name, uint64 Hash,
    std::span<const std::string_view> Imports, bool bDeterministic, std::span<const lf::MessageMeta> Messages,
    std::span<const lf::FlagExtension> FlagExtensions)
{
    return Subsystem.Runtime ? Subsystem.Runtime->GetSchemaRegistry().Register(
        Name, Hash, Imports, bDeterministic, Messages, FlagExtensions) : lf::SchemaStatus::Frozen;
}

class ULuauFlowSubsystem::FVirtualDispatcher final : public lf::IBufferDispatcher
{
public:
    explicit FVirtualDispatcher(ULuauFlowSubsystem& InFlow) : Flow(InFlow) {}

    bool Dispatch(const lf::MessageView& Message, lf::Handle Target, const lf::ActionTicket* Ticket) override
    {
        const FLuauFlowHandle Handle = LuauFlow::ToUE(Target);
        if (const auto* Registered = Flow.ScriptBindings.Find(Handle.Raw))
        {
            const auto Executor = (*Registered)->GetExecutor();
            if (!Executor || Flow.VMState != ELuauFlowVMState::Running)
            {
                return false;
            }
            if (const auto Cancel = Message.ReadAs<lf::gen::Core::CancelAction>())
            {
                Executor->CancelAction(Handle, Cancel->Token);
                return true;
            }
            if (const auto Despawn = Message.ReadAs<lf::gen::Core::RequestDespawn>())
            {
                Executor->HandleRequestDespawn(Handle, Despawn->Reason);
                return true;
            }
            const FLuauFlowActionTicket Credential = Ticket ? LuauFlow::ToUE(*Ticket) : FLuauFlowActionTicket{};
            return Executor->SupportsIntent(Message.MessageId) &&
                Executor->ExecuteIntent(Handle, Message, Ticket ? &Credential : nullptr);
        }
        return Flow.UserVirtualDispatcher && Flow.UserVirtualDispatcher->Dispatch(Message, Target, Ticket);
    }

private:
    ULuauFlowSubsystem& Flow;
};

bool FLuauFlowRuntimeBootContext::RegisterHostDispatcher(lf::HostType HostType, lf::IBufferDispatcher* Dispatcher)
{
    if (HostType == lf::HostType::Virtual)
    {
        if (!Subsystem.Runtime || !Dispatcher || Subsystem.UserVirtualDispatcher)
        {
            return false;
        }
        Subsystem.UserVirtualDispatcher = Dispatcher;
        return true;
    }
    return Subsystem.Runtime && Subsystem.Runtime->RegisterHostDispatcher(HostType, Dispatcher);
}

bool FLuauFlowRuntimeBootContext::RegisterHostCleanup(ELuauFlowHostType HostType,
    FOnLuauFlowBeforeDestroyEntity Callback)
{
    // Virtual composes its own guard. Mass removal notifications are irreversible
    // and must retain their exclusive lifecycle callback.
    if (HostType != ELuauFlowHostType::Actor || !Callback.IsBound() ||
        Subsystem.HostCleanupCallbacks.Contains(HostType))
    {
        return false;
    }
    Subsystem.HostCleanupCallbacks.Add(HostType, MoveTemp(Callback));
    return true;
}

bool FLuauFlowRuntimeBootContext::RegisterBeforeDestroyEntity(ELuauFlowHostType HostType,
    FOnLuauFlowBeforeDestroyEntity Callback)
{
    if (HostType == ELuauFlowHostType::Virtual)
    {
        if (!Callback.IsBound() || Subsystem.UserBeforeDestroyVirtual.IsSet())
        {
            return false;
        }
        Subsystem.UserBeforeDestroyVirtual = MoveTemp(Callback);
        return true;
    }
    if (HostType == ELuauFlowHostType::Invalid || !Callback.IsBound() || Subsystem.BeforeDestroyCallbacks.Contains(HostType))
    {
        return false;
    }
    Subsystem.BeforeDestroyCallbacks.Add(HostType, MoveTemp(Callback));
    return true;
}

bool FLuauFlowRuntimeBootContext::RegisterRangeDispatcher(uint16 FirstId, uint16 LastId, lf::IBufferDispatcher* Dispatcher)
{
    return Subsystem.Runtime && Subsystem.Runtime->RegisterRangeDispatcher(FirstId, LastId, Dispatcher);
}

bool FLuauFlowRuntimeBootContext::RegisterQueryProvider(ILuauFlowQueryProvider* Provider)
{
    return Subsystem.RegisterQueryProvider(Provider);
}

bool FLuauFlowRuntimeBootContext::SetPolicy(const lf::RuntimePolicy& Policy)
{
    if (!Subsystem.Runtime || !Subsystem.Runtime->SetPolicy(Policy)) return false;
    Subsystem.ScriptLoad = Policy.Load;
    Subsystem.ModuleSizeLimit = Policy.Limits.MaxModuleBytes;
    return true;
}

uint32 FLuauFlowRuntimeBootContext::GetRuntimeKey() const { return Subsystem.GetRuntimeKey(); }

ULuauFlowSubsystem* ULuauFlowSubsystem::Find(UWorld* World, uint32 Key)
{
    auto* Root = World ? World->GetSubsystem<ULuauFlowSubsystem>() : nullptr;
    return Root ? Root->FindRuntime(Key) : nullptr;
}

ULuauFlowSubsystem* ULuauFlowSubsystem::FindRuntime(uint32 Key) const
{
    if (!IsInGameThread() || bDeinitializing) return nullptr;
    if (InstanceKey == Key) return const_cast<ULuauFlowSubsystem*>(this);
    if (InstanceKey != 0) return Find(GetWorld(), Key);
    auto* Instance = Instances.FindRef(Key).Get();
    return Instance && !Instance->bDeinitializing ? Instance : nullptr;
}

bool ULuauFlowSubsystem::IsCurrent(const FLuauFlowRuntimeEntityRef& Ref) const
{
    return IsInGameThread() && Runtime && Runtime->IsCurrent({Ref.RuntimeId, LuauFlow::FromUE(Ref.Entity)});
}

FLuauFlowInstanceSubscription ULuauFlowSubsystem::ObserveInstances(FOnLuauFlowInstance::FDelegate Added,
    FOnLuauFlowInstance::FDelegate Removing)
{
    check(IsInGameThread());
    if (InstanceKey || bDeinitializing || !Added.IsBound() || !Removing.IsBound()) return {};
    const FLuauFlowInstanceSubscription Subscription{OnInstanceAdded.Add(Added), OnInstanceRemoving.Add(Removing)};
    // A listener may create or remove other worlds. Never hold registry iterators across callbacks.
    const TArray<uint32> Snapshot = OrderedKeys;
    for (uint32 Key : Snapshot)
    {
        if (auto* Current = FindRuntime(Key))
            Added.ExecuteIfBound(*Current);
    }
    return Subscription;
}

void ULuauFlowSubsystem::ReportMissedBoot(const TCHAR* Capabilities) const
{
    if (VMState == ELuauFlowVMState::Running || VMState == ELuauFlowVMState::DebugPaused ||
        VMState == ELuauFlowVMState::Booting)
    {
        UE_LOG(LogLuauFlow, Warning, TEXT("RuntimeKey %u missed Boot configuration for %s. Restart this runtime to register these capabilities."),
            InstanceKey, Capabilities);
    }
}

ULuauFlowSubsystem* ULuauFlowSubsystem::CreateRuntime(uint32 Key)
{
    if (!IsInGameThread() || InstanceKey || !Key || Instances.Contains(Key) || bEditingRegistry ||
        bDeinitializing || GLuauFlowDriving || !HostsIdle()) return nullptr;
    TGuardValue<bool> Guard(bEditingRegistry, true);
    auto* Instance = NewObject<ULuauFlowSubsystem>(GetWorld(), NAME_None, RF_Transient);
    Instance->InstanceKey = Key;
    Instance->OrderedKeys[0] = Key;
    Instances.Add(Key, Instance);
    OrderedKeys.Add(Key);
    OrderedKeys.Sort();
    OnInstanceAdded.Broadcast(*Instance);
    return Instance;
}

bool ULuauFlowSubsystem::RestartRuntime(uint32 Key)
{
    auto* Instance = FindRuntime(Key);
    if (!Instance || GLuauFlowDriving || bEditingRegistry) return false;
    const auto Config = Instance->InitialConfig;
    return Instance->ResetRuntime() && Instance->BootWithConfig(Config);
}

bool ULuauFlowSubsystem::DestroyRuntime(uint32 Key)
{
    if (!IsInGameThread() || InstanceKey || bEditingRegistry || GLuauFlowDriving) return false;
    if (!Key) return ResetRuntime();
    auto* Instance = Instances.FindRef(Key).Get();
    if (!Instance || Instance->bHotReloading || Instance->bResettingRuntime || Instance->bInStep ||
        Instance->bNotifyingUnavailable || Instance->VMState == ELuauFlowVMState::Booting ||
        !Instance->DestroyingEntities.IsEmpty() || !Instance->HostsIdle()) return false;
    TGuardValue<bool> Guard(bEditingRegistry, true);
    Instance->Deinitialize();
    OnInstanceRemoving.Broadcast(*Instance);
    Instances.Remove(Key);
    OrderedKeys.RemoveSingle(Key);
    return true;
}

void ULuauFlowSubsystem::OrderTickDrivers()
{
    auto* Root = Find(GetWorld(), 0);
    if (!Root || Root->Instances.IsEmpty()) return;
    TArray<ULuauFlowSubsystem*, TInlineAllocator<4>> Earlier;
    for (uint32 Key : Root->GetRuntimeKeys())
    {
        auto* Instance = Root->FindRuntime(Key);
        if (!Instance || !Instance->DefaultStepDriver || Instance->ActiveDriver != Instance->DefaultStepDriver.Get()) continue;
        // A disabled, reset or destroyed intermediate tick must not break the remaining order.
        for (auto* Previous : Earlier)
            Instance->DefaultStepDriver->AddPrerequisite(Previous, *Previous->DefaultStepDriver);
        Earlier.Add(Instance);
    }
}

bool ULuauFlowSubsystem::RegisterQueryProvider(ILuauFlowQueryProvider* Provider)
{
    if (!Runtime || !Provider)
    {
        return false;
    }

    TUniquePtr<FQueryProviderAdapter> Adapter = MakeUnique<FQueryProviderAdapter>();
    if (!Adapter->Initialize(*Provider) || !Runtime || !Runtime->RegisterQueryProvider(Adapter.Get()))
    {
        return false;
    }

    QueryProviderAdapters.Add(MoveTemp(Adapter));
    return true;
}

void ULuauFlowSubsystem::GetRegisteredQueryTypes(TArray<FLuauFlowQueryType>& OutQueries) const
{
    check(IsInGameThread());
    OutQueries.Reset();
    for (const TUniquePtr<FQueryProviderAdapter>& Adapter : QueryProviderAdapters)
    {
        std::size_t Count = 0;
        const lf::NativeFnMeta* Queries = Adapter->GetFunctions(Count);
        for (std::size_t Index = 0; Index < Count; ++Index)
        {
            const auto& Query = Queries[Index];
            OutQueries.Add({UTF8_TO_TCHAR(Query.Name), UTF8_TO_TCHAR(Query.Signature), Query.Deterministic});
        }
    }
}

TArray<FLuauFlowNativeType> ULuauFlowSubsystem::GetBuiltinFunctionTypes()
{
    TArray<FLuauFlowNativeType> Types;
    for (const lf::BuiltinFnType& Function : lf::Runtime::GetBuiltinFnTypes())
    {
        Types.Add({static_cast<ELuauFlowNativeTypeGroup>(Function.Group), UTF8_TO_TCHAR(Function.Name),
            UTF8_TO_TCHAR(Function.Signature), Function.RequiresActionCatalog});
    }
    return Types;
}

bool FLuauFlowRuntimeBootContext::SetDeterministicSourceValidator(lf::DeterministicScriptValidatorFn Validator, void* UserData)
{
    return Subsystem.Runtime && Subsystem.Runtime->RegisterDeterministicScriptValidator(Validator, UserData);
}

const FLuauFlowWorldConfig& FLuauFlowRuntimeBootContext::GetWorldConfig() const
{
    return Subsystem.WorldConfig;
}

lf::NumericEvalStatus FLuauFlowRuntimeBootContext::RegisterNumericFormula(const FString& VirtualPath,
    uint32 Arity, lf::NumericFormulaHandle& OutHandle, uint32 SafepointBudget)
{
    OutHandle = {};
    if (!IsInGameThread() || !Subsystem.Runtime || Subsystem.GetVMState() != ELuauFlowVMState::Booting)
    {
        return lf::NumericEvalStatus::InvalidState;
    }
    if (!Subsystem.WorldConfig.bEnableNumericFormulaEval || Subsystem.GetWorld()->GetNetMode() == NM_Client)
    {
        return lf::NumericEvalStatus::Disabled;
    }
    const FTCHARToUTF8 Utf8Path(*VirtualPath, VirtualPath.Len());
    return Subsystem.Runtime->RegisterNumericFormula(
        {Utf8Path.Get(), static_cast<std::size_t>(Utf8Path.Length())}, Arity, OutHandle, SafepointBudget);
}

lf::NumericEvalStatus ULuauFlowSubsystem::EvaluateNumericFormula(lf::NumericFormulaHandle Handle,
    TConstArrayView<double> Inputs, double& OutResult)
{
    if (!IsInGameThread() || !Runtime)
    {
        return lf::NumericEvalStatus::InvalidState;
    }
    SCOPE_CYCLE_COUNTER(STAT_LuauFlow_NumericEval);
    return Runtime->EvaluateNumeric(Handle, {Inputs.GetData(), static_cast<std::size_t>(Inputs.Num())}, OutResult);
}

ULuauFlowSubsystem::ULuauFlowSubsystem() = default;
ULuauFlowSubsystem::~ULuauFlowSubsystem() = default;

bool ULuauFlowSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
    const UWorld* World = Cast<UWorld>(Outer);
    return World && (World->WorldType == EWorldType::Game || World->WorldType == EWorldType::PIE) &&
        Super::ShouldCreateSubsystem(Outer);
}

void ULuauFlowSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
    Super::Initialize(Collection);
    check(IsInGameThread());
    WorldConfig = ResolveConfig(GetDefault<ULuauFlowSettings>()->WorldConfig);
    FString Error;
    if (!ValidateConfig(Error))
    {
        FailBoot(Error);
    }
    else if (IsPassiveWorld())
    {
        VMState = ELuauFlowVMState::Passive;
    }
}

void ULuauFlowSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
    Super::OnWorldBeginPlay(InWorld);
    // Subsystem initialization gives host plugins time to register drivers and configurators.
    if (VMState == ELuauFlowVMState::Uninitialized)
    {
        BootWithConfig(GetDefault<ULuauFlowSettings>()->WorldConfig);
    }
}

void ULuauFlowSubsystem::Deinitialize()
{
    check(IsInGameThread());
    if (bDeinitializing)
    {
        return;
    }
    bDeinitializing = true;
    VMState = ELuauFlowVMState::Uninitialized;
    if (bInStep)
    {
        bPendingShutdown = true;
        return;
    }
    FinishDeinitialize();
}

void ULuauFlowSubsystem::FinishDeinitialize()
{
    bPendingShutdown = false;
    if (InstanceKey == 0)
    {
        TGuardValue<bool> Guard(bEditingRegistry, true);
        for (auto& Pair : Instances)
        {
            Pair.Value->Deinitialize();
            OnInstanceRemoving.Broadcast(*Pair.Value);
        }
        Instances.Reset();
        OnInstanceAdded.Clear();
        OnInstanceRemoving.Clear();
    }
    NotifyRuntimeUnavailable(ELuauFlowRuntimeUnavailableReason::WorldTeardown);
    if (Runtime)
    {
        Runtime->Shutdown();
    }
    ReleaseRuntime();
    ActionCatalog.Reset();
    ActionCatalogHash = 0;
    StepDrivers.Reset();
    // The tick task can still reference its unregistered tick function after ExecuteStep returns.
    PendingExternalFrames.Empty();
    VfsRoots.Empty();
    OnConfigureRuntimeDelegate.Clear();
    OnRuntimeStartedDelegate.Clear();
    OnRuntimeResetDelegate.Clear();
    OnCheckHostIdle.Clear();
    OnRuntimeUnavailableDelegate.Clear();
    OnBeforeStepDelegate.Clear();
    OnAfterStepDelegate.Clear();
    OnOutboundReadyDelegate.Clear();
    OnHotReloadCompleteDelegate.Clear();
    if (InstanceKey == 0) Super::Deinitialize();
}

bool ULuauFlowSubsystem::HostsIdle()
{
    if (bCheckingHosts) return false;
    TGuardValue<bool> Guard(bCheckingHosts, true);
    bool bIdle = true;
    OnCheckHostIdle.Broadcast(bIdle);
    return bIdle;
}

bool ULuauFlowSubsystem::ResetRuntime()
{
    check(IsInGameThread());
    if (bInStep || bHotReloading || bDeinitializing || bResettingRuntime || bNotifyingUnavailable ||
        VMState == ELuauFlowVMState::Booting || !DestroyingEntities.IsEmpty() || !HostsIdle())
    {
        return false;
    }
    VMState = ELuauFlowVMState::Uninitialized;
    ReleaseRuntime();
    ActionCatalog.Reset();
    ActionCatalogHash = 0;
    VfsRoots.Reset();
    return true;
}

void ULuauFlowSubsystem::ReleaseRuntime()
{
    TGuardValue<bool> Resetting(bResettingRuntime, true);
    NotifyRuntimeUnavailable(ELuauFlowRuntimeUnavailableReason::Reset);
    DeselectStepDriver();
    const bool bHadRuntime = Runtime.IsValid();
    Runtime.Reset();
    RuntimeId = 0;
    QueryProviderAdapters.Reset();
    BeforeDestroyCallbacks.Reset();
    HostCleanupCallbacks.Reset();
    UserBeforeDestroyVirtual.Reset();
    UserVirtualDispatcher = nullptr;
    VirtualDispatcher.Reset();
    PendingReloadModules.Reset();
    if (bHadRuntime)
    {
        OnRuntimeResetDelegate.Broadcast();
    }
}

void ULuauFlowSubsystem::NotifyRuntimeUnavailable(ELuauFlowRuntimeUnavailableReason Reason)
{
    const uint64 OldId = RuntimeId ? RuntimeId : (Runtime ? Runtime->GetRuntimeId() : 0);
    if (bNotifyingUnavailable || (OldId != 0 && LastUnavailableRuntimeId == OldId) ||
        (OldId == 0 && (Reason != ELuauFlowRuntimeUnavailableReason::BootFailed || bNotifiedBootFailureWithoutId)))
    {
        return;
    }
    TGuardValue<bool> Notifying(bNotifyingUnavailable, true);
    if (OldId != 0)
    {
        LastUnavailableRuntimeId = OldId;
    }
    else
    {
        bNotifiedBootFailureWithoutId = true;
    }
    while (!ScriptBindings.IsEmpty())
    {
        TStrongObjectPtr<ULuauFlowScriptBinding> Binding;
        {
            auto It = ScriptBindings.CreateIterator();
            Binding.Reset(It.Value().Get());
            It.RemoveCurrent();
        }
        Binding->RuntimeUnavailable(OldId, Reason);
    }
    PendingBindingStops.Reset();
    PausedDestroys.Reset();
    OnRuntimeUnavailableDelegate.Broadcast(OldId, Reason);
}

FLuauFlowWorldConfig ULuauFlowSubsystem::ResolveConfig(const FLuauFlowWorldConfig& Config)
{
    return ResolveWorldConfig(Config, false);
}

void ULuauFlowSubsystem::RegisterDefaultStepDriver()
{
    if (!DefaultStepDriver)
    {
        DefaultStepDriver = MakeUnique<FLuauFlowStepTickFunction>();
        StepDrivers.Add(DefaultStepDriver.Get());
    }
}

void ULuauFlowSubsystem::AddDefaultWorldTickPrerequisite(UObject& Owner, FTickFunction& Prerequisite)
{
    check(IsInGameThread());
    RegisterDefaultStepDriver();
    DefaultStepDriver->AddPrerequisite(&Owner, Prerequisite);
}

ILuauFlowStepDriver* ULuauFlowSubsystem::FindStepDriver(ELuauFlowStepDriver Mode) const
{
    for (ILuauFlowStepDriver* Driver : StepDrivers)
    {
        if (Driver->GetDriverMode() == Mode)
        {
            return Driver;
        }
    }
    return nullptr;
}

bool ULuauFlowSubsystem::RegisterStepDriverProvider(ILuauFlowStepDriver& Provider)
{
    check(IsInGameThread());
    const ELuauFlowStepDriver Mode = Provider.GetDriverMode();
    const uint64 DriverId = Provider.GetDriverId();
    if (bDeinitializing || VMState == ELuauFlowVMState::Booting ||
        (Mode != ELuauFlowStepDriver::MassPhase && Mode != ELuauFlowStepDriver::ExternalLogicFrame) ||
        DriverId == 0 || DriverId == FLuauFlowStepTickFunction::DriverId || FindStepDriver(Mode) ||
        StepDrivers.ContainsByPredicate([DriverId](const ILuauFlowStepDriver* Driver)
        {
            return Driver->GetDriverId() == DriverId;
        }))
    {
        return false;
    }

    StepDrivers.Add(&Provider);
    return true;
}

bool ULuauFlowSubsystem::UnregisterStepDriverProvider(ILuauFlowStepDriver& Provider)
{
    check(IsInGameThread());
    if (VMState == ELuauFlowVMState::Booting || &Provider == ActiveDriver || &Provider == DefaultStepDriver.Get() ||
        (Provider.GetDriverMode() == ELuauFlowStepDriver::MassPhase && !PendingExternalFrames.IsEmpty()))
    {
        return false;
    }
    return StepDrivers.RemoveSingle(&Provider) != 0;
}

void ULuauFlowSubsystem::DeselectStepDriver()
{
    if (ILuauFlowStepDriver* Driver = ActiveDriver)
    {
        ActiveDriver = nullptr;
        ActiveDriverId = 0;
        RuntimeId = 0;
        PendingExternalFrames.Reset();
        Driver->OnDeselected();
    }
}

bool ULuauFlowSubsystem::ValidateConfig(FString& OutError) const
{
    if (!ToNativePerformance(WorldConfig.PerformanceConfig).IsValid())
    {
        OutError = TEXT("Unsupported GC mode or WatchdogClockInterval");
        return false;
    }
    const ELuauFlowStepDriver StepDriverMode = WorldConfig.StepDriverMode.GetValue();
    if (WorldConfig.ExecutionPreset > ELuauFlowExecutionPreset::Custom ||
        WorldConfig.VMNodePolicy.GetValue() > ELuauFlowVMNodePolicy::AllSimulationNodes ||
        GetEntitySpawnPolicy() > ELuauFlowEntitySpawnPolicy::ExternalCommandOnly ||
        StepDriverMode > ELuauFlowStepDriver::ExternalLogicFrame ||
        GetCompletionAuthority() > ELuauFlowCompletionAuthority::CoreDeterministicSim)
    {
        OutError = TEXT("Invalid execution preset or policy value");
        return false;
    }

    if (WorldConfig.bEnableNumericFormulaEval &&
        (IsDeterministicExecution() || WorldConfig.NumericFormulaSafepointBudget == 0))
    {
        OutError = TEXT("Numeric formula evaluation requires non-deterministic execution and a positive safepoint budget");
        return false;
    }

    if (IsDeterministicExecution())
    {
        if (StepDriverMode != ELuauFlowStepDriver::ExternalLogicFrame || WorldConfig.FixedDtMs <= 0)
        {
            OutError = TEXT("Deterministic execution requires ExternalLogicFrame and FixedDtMs > 0");
            return false;
        }
        if (GetCompletionAuthority() == ELuauFlowCompletionAuthority::HostExecutor)
        {
            OutError = TEXT("Deterministic execution forbids HostExecutor completion authority");
            return false;
        }
        if (WorldConfig.bEnableNativeCodegen.GetValue() || WorldConfig.ScriptWatchdogMs.GetValue() != 0)
        {
            OutError = TEXT("Deterministic execution requires bEnableNativeCodegen=false and ScriptWatchdogMs=0");
            return false;
        }
        if (WorldConfig.bEnableCoreRealtime)
        {
            OutError = TEXT("Deterministic execution cannot enable the CoreRealtime protocol");
            return false;
        }
    }

    if (GetCompletionAuthority() == ELuauFlowCompletionAuthority::CoreDeterministicSim &&
        (!IsDeterministicExecution() || GetEntitySpawnPolicy() != ELuauFlowEntitySpawnPolicy::ExternalCommandOnly ||
            StepDriverMode != ELuauFlowStepDriver::ExternalLogicFrame))
    {
        OutError = TEXT("CoreDeterministicSim requires deterministic execution, ExternalCommandOnly and ExternalLogicFrame");
        return false;
    }
    if (WorldConfig.VMNodePolicy.GetValue() == ELuauFlowVMNodePolicy::AllSimulationNodes &&
        IsDeterministicExecution() && GetEntitySpawnPolicy() != ELuauFlowEntitySpawnPolicy::ExternalCommandOnly)
    {
        OutError = TEXT("AllSimulationNodes with deterministic execution requires ExternalCommandOnly");
        return false;
    }
    return true;
}

bool ULuauFlowSubsystem::FailBoot(const FString& Error)
{
    VMState = ELuauFlowVMState::Faulted;
    NotifyRuntimeUnavailable(ELuauFlowRuntimeUnavailableReason::BootFailed);
    ReleaseRuntime();
    ActionCatalog.Reset();
    ActionCatalogHash = 0;
    VfsRoots.Reset();
    UE_LOG(LogLuauFlow, Error, TEXT("[%s] %s"), *GetNameSafe(GetWorld()), *Error);
    return false;
}

bool ULuauFlowSubsystem::IsPassiveWorld() const
{
    return WorldConfig.VMNodePolicy.Get(ELuauFlowVMNodePolicy::AuthorityOnly) == ELuauFlowVMNodePolicy::AuthorityOnly &&
        GetWorld()->GetNetMode() == NM_Client;
}

bool ULuauFlowSubsystem::BootWithConfig(const FLuauFlowWorldConfig& Config)
{
    check(IsInGameThread());
    if (bDeinitializing || bInStep || bResettingRuntime || bNotifyingUnavailable ||
        !DestroyingEntities.IsEmpty() || VMState == ELuauFlowVMState::Booting ||
        VMState == ELuauFlowVMState::Running || VMState == ELuauFlowVMState::DebugPaused || !HostsIdle())
    {
        return false;
    }

    InitialConfig = Config;
    ScriptLoad = lf::ScriptLoadPolicy::Legacy;
    ModuleSizeLimit = 0;
    VMState = ELuauFlowVMState::Booting;
    ReleaseRuntime();
    if (bDeinitializing)
    {
        return false;
    }
    ActionCatalog.Reset();
    ActionCatalogHash = 0;
    VfsRoots.Reset();
    bHasFrame = false;
    WorldConfig = ResolveWorldConfig(Config, true);
    FString Error;
    if (!ValidateConfig(Error))
    {
        return FailBoot(Error);
    }
    if (IsPassiveWorld())
    {
        VMState = ELuauFlowVMState::Passive;
        return true;
    }

    RegisterDefaultStepDriver();

    const ELuauFlowStepDriver DriverMode = WorldConfig.StepDriverMode.GetValue();
    ILuauFlowStepDriver* SelectedDriver = FindStepDriver(DriverMode);
    if (!SelectedDriver)
    {
        return FailBoot(FString::Printf(TEXT("No step driver provider registered for %s"),
            *StaticEnum<ELuauFlowStepDriver>()->GetNameStringByValue(static_cast<int64>(DriverMode))));
    }

    Runtime = MakeUnique<lf::Runtime>();
    if (!ConfigureVfs(Error))
    {
        return FailBoot(Error);
    }

    lf::SchemaRegistry& Schemas = Runtime->GetSchemaRegistry();
    lf::gen::Core::RegisterSchema(Schemas);
    if (WorldConfig.bEnableCorePresentation)
    {
        lf::gen::CorePresentation::RegisterSchema(Schemas);
        ActionCatalogHash = lf::Fnv1a64Offset;
        if (!WorldConfig.ActionCatalog.IsNull())
        {
            const ULuauFlowActionCatalog* Asset = WorldConfig.ActionCatalog.LoadSynchronous();
            if (!Asset)
            {
                return FailBoot(FString::Printf(TEXT("Unable to load action catalog '%s'"),
                    *WorldConfig.ActionCatalog.ToString()));
            }
            ActionCatalog = MakeUnique<lf::ActionCatalog>();
            if (!Asset->ExportTo(*Runtime, *ActionCatalog, Error))
            {
                return FailBoot(Error);
            }
            ActionCatalogHash = ActionCatalog->ComputeHash();
        }
    }
    if (WorldConfig.bEnableCoreRealtime)
    {
        lf::gen::CoreRealtime::RegisterSchema(Schemas);
    }
    if (WorldConfig.bEnableCoreDeterminism)
    {
        lf::gen::CoreDeterminism::RegisterSchema(Schemas);
    }

    VirtualDispatcher = MakeUnique<FVirtualDispatcher>(*this);
    if (!Runtime->RegisterHostDispatcher(lf::HostType::Virtual, VirtualDispatcher.Get()))
    {
        return FailBoot(TEXT("Could not register the Virtual binding dispatcher"));
    }
    BeforeDestroyCallbacks.Add(ELuauFlowHostType::Virtual,
        FOnLuauFlowBeforeDestroyEntity::CreateUObject(this, &ULuauFlowSubsystem::BeforeDestroyVirtual));
    FLuauFlowRuntimeBootContext BootContext(*this);
    OnConfigureRuntimeDelegate.Broadcast(BootContext);
    if (bDeinitializing)
    {
        return false;
    }
    if (!BootContext.ConfigurationError.IsEmpty())
    {
        return FailBoot(BootContext.ConfigurationError);
    }
    if (IsDeterministicExecution())
    {
        for (std::size_t Index = 0; Index < Schemas.GetModuleCount(); ++Index)
        {
            const lf::SchemaModuleView Module = Schemas.GetModule(Index);
            if (!Module.bDeterministic)
            {
                const FUTF8ToTCHAR ModuleName(Module.Name.data(), static_cast<int32>(Module.Name.size()));
                return FailBoot(FString::Printf(TEXT("Deterministic execution cannot enable protocol '%s'"), ModuleName.Get()));
            }
        }
    }

    lf::RuntimeConfig NativeConfig;
    const FTCHARToUTF8 EntryModule(*WorldConfig.EntryModule);
    NativeConfig.EntryModule = EntryModule.Get();
    NativeConfig.Alloc = &Allocate;
    NativeConfig.ReadScriptEx = &ReadScript;
    NativeConfig.Log = &Log;
    NativeConfig.OnOutboundReady = &OnOutboundReady;
    NativeConfig.UserData = this;
    NativeConfig.EnableNativeCodegen = WorldConfig.bEnableNativeCodegen.GetValue();
    NativeConfig.BytecodeOnly = !BytecodeDirectory.IsEmpty();
    NativeConfig.EnableDebugger = WITH_EDITOR && !NativeConfig.BytecodeOnly;
    NativeConfig.DeterministicExecution = IsDeterministicExecution();
    NativeConfig.EnableNumericEval = WorldConfig.bEnableNumericFormulaEval && GetWorld()->GetNetMode() != NM_Client;
    NativeConfig.NumericFormulaSafepointBudget = WorldConfig.NumericFormulaSafepointBudget;
    NativeConfig.EnableCoreDeterministicSim = GetCompletionAuthority() == ELuauFlowCompletionAuthority::CoreDeterministicSim;
    NativeConfig.MatchSeed = WorldConfig.MatchSeed;
    NativeConfig.MaxDeterministicInstructions = WorldConfig.MaxDeterministicInstructions;
    NativeConfig.ActionCatalog = ActionCatalog.Get();
    NativeConfig.InitialInboundBytes = WorldConfig.InitialInboundBytes;
    NativeConfig.InitialOutboundBytes = WorldConfig.InitialOutboundBytes;
    NativeConfig.MaxBufferBytes = WorldConfig.MaxBufferBytes;
    NativeConfig.PerformanceConfig = ToNativePerformance(WorldConfig.PerformanceConfig);
    const auto& Queues = WorldConfig.QueueConfig;
    NativeConfig.QueueConfig = {Queues.ControlCapacity, Queues.bEnableWorkerStaging,
        Queues.StagingShardCount, Queues.StagingRecordsPerShard};
    NativeConfig.MaxVMMemoryMB = WorldConfig.MaxVMMemoryMB;
    const int32 GCStepOverrideKB = LuauFlow::RuntimeConsole::GetGCStepKB();
    NativeConfig.GCStepBudgetKB = GCStepOverrideKB < 0 ? WorldConfig.GCStepBudgetKB : static_cast<uint32>(GCStepOverrideKB);
    NativeConfig.WatchdogMs = WorldConfig.ScriptWatchdogMs.GetValue();
    NativeConfig.BootWatchdogMs = WorldConfig.BootWatchdogMs.GetValue();
    NativeConfig.HotReloadWatchdogMs = WorldConfig.HotReloadWatchdogMs.GetValue();
    NativeConfig.FirstStepWatchdogMs = WorldConfig.FirstStepWatchdogMs.GetValue();

    if (!Runtime->Boot(NativeConfig))
    {
        return FailBoot(TEXT("Native runtime rejected Boot. See the preceding LuauFlow diagnostic."));
    }

    LogLoadTimings(TEXT("Boot"), WorldConfig.EntryModule, Runtime->GetBootTimings());
    RuntimeId = Runtime->GetRuntimeId();
    ActiveDriver = SelectedDriver;
    ActiveDriverId = SelectedDriver->GetDriverId();
    LastManualGCRequest = LuauFlow::RuntimeConsole::GetManualGCRequest();
    ActiveDriver->OnSelected(this, FLuauFlowStepDriverToken(RuntimeId, ActiveDriverId));
    OrderTickDrivers();
    if (bDeinitializing)
    {
        return false;
    }
    VMState = ELuauFlowVMState::Running;
    if (!BytecodeDirectory.IsEmpty())
    {
        UE_LOG(LogLuauFlow, Display, TEXT("[%s] Bytecode-only boot succeeded from %s (entry %s, deterministic: %s)"),
            *GetNameSafe(GetWorld()), *BytecodeDirectory, *WorldConfig.EntryModule,
            IsDeterministicExecution() ? TEXT("yes") : TEXT("no"));
    }
    OnRuntimeStartedDelegate.Broadcast();
    return VMState == ELuauFlowVMState::Running;
}

bool ULuauFlowSubsystem::ShouldRunVM() const
{
    return GetWorld() && !bDeinitializing && !IsPassiveWorld();
}

ELuauFlowCompletionAuthority ULuauFlowSubsystem::GetCompletionAuthority() const
{
    return WorldConfig.CompletionAuthority.Get(ELuauFlowCompletionAuthority::HostExecutor);
}

ELuauFlowEntitySpawnPolicy ULuauFlowSubsystem::GetEntitySpawnPolicy() const
{
    return WorldConfig.EntitySpawnPolicy.Get(ELuauFlowEntitySpawnPolicy::HostLifecycleAuto);
}

bool ULuauFlowSubsystem::IsDeterministicExecution() const
{
    return WorldConfig.bDeterministicExecution.Get(false);
}

const lf::Runtime* ULuauFlowSubsystem::GetRuntime() const
{
    check(IsInGameThread());
    return Runtime.Get();
}

bool ULuauFlowSubsystem::IsVisualLogEnabled()
{
    return LuauFlow::RuntimeConsole::IsVisualLogEnabled();
}

bool ULuauFlowSubsystem::IsValidToken(const FLuauFlowStepDriverToken& Token) const
{
    return ActiveDriver && Token.RuntimeId == RuntimeId && Token.DriverId == ActiveDriverId;
}

bool ULuauFlowSubsystem::CanStep() const
{
    return VMState == ELuauFlowVMState::Running && !bInStep && !bHotReloading && DestroyingEntities.IsEmpty() &&
        LuauFlow::RuntimeConsole::IsStepEnabled();
}

bool ULuauFlowSubsystem::RequestHotReload(const TArray<FString>& ChangedModules)
{
    check(IsInGameThread());
    if (VMState != ELuauFlowVMState::Running || IsDeterministicExecution() || !BytecodeDirectory.IsEmpty() ||
        ChangedModules.IsEmpty())
    {
        return false;
    }
    for (const FString& Module : ChangedModules)
    {
        PendingReloadModules.AddUnique(Module);
    }
    return true;
}

FLuauFlowHotReloadResult ULuauFlowSubsystem::ExecuteHotReloadNow(const TArray<FString>& ChangedModules)
{
    check(IsInGameThread());
    if (bInStep || bHotReloading || !DestroyingEntities.IsEmpty() ||
        VMState != ELuauFlowVMState::Running || !BytecodeDirectory.IsEmpty())
    {
        FLuauFlowHotReloadResult Result;
        Result.Diagnostics.Add(TEXT("Hot reload requires an idle, running LuauFlow subsystem."));
        return Result;
    }
    return ExecuteHotReload(ChangedModules);
}

FLuauFlowHotReloadResult ULuauFlowSubsystem::ExecuteHotReload(TConstArrayView<FString> ChangedModules)
{
    TGuardValue<bool> Reloading(bHotReloading, true);
    std::vector<std::string> Paths;
    if (ChangedModules.IsEmpty())
    {
        Paths = Runtime->GetLoadedProjectModules();
    }
    else
    {
        Paths.reserve(ChangedModules.Num());
        for (const FString& Module : ChangedModules)
        {
            Paths.emplace_back(TCHAR_TO_UTF8(*Module));
        }
    }
    const std::vector<std::string_view> Modules(Paths.begin(), Paths.end());
    lf::HotReloadResult Native;
    Runtime->HotReload(Modules, Native);
    if (Native.Status == lf::HotReloadStatus::Ok && Runtime->GetHotReloadTimings().ModuleCount)
    {
        LogLoadTimings(TEXT("HotReload"), WorldConfig.EntryModule, Runtime->GetHotReloadTimings());
    }
    FLuauFlowHotReloadResult Result;
    Result.Status = Native.Status;
    Result.MigratedEntities = static_cast<int32>(Native.MigratedEntities);
    Result.ElapsedMs = Native.ElapsedMs;
    for (const std::string& Path : Native.ReloadedModules)
    {
        Result.ReloadedModules.Emplace(UTF8_TO_TCHAR(Path.c_str()));
    }
    for (const std::string& Diagnostic : Native.Diagnostics)
    {
        Result.Diagnostics.Emplace(UTF8_TO_TCHAR(Diagnostic.c_str()));
    }
    return Result;
}

FString ULuauFlowSubsystem::ResolveName(lf::NameId Id) const
{
    check(IsInGameThread());
    const auto Name = Runtime ? Runtime->GetNameTable().GetName(Id) : std::string_view{};
    if (Name.empty())
    {
        return {};
    }
    return FString(FUtf8StringView(reinterpret_cast<const UTF8CHAR*>(Name.data()), static_cast<int32>(Name.size())));
}

FLuauFlowHandle ULuauFlowSubsystem::ResolveHandleById(uint64 EntityId) const
{
    check(IsInGameThread());
    return Runtime ? LuauFlow::ToUE(Runtime->GetHandleRegistry().ResolveById(EntityId).Handle) : FLuauFlowHandle{};
}

lf::BufferSlice ULuauFlowSubsystem::GetInboundView() const
{
    check(IsInGameThread());
    return Runtime ? Runtime->GetInboundView() : lf::BufferSlice{};
}

bool ULuauFlowSubsystem::GetEntityDebugSnapshots(TConstArrayView<uint64> EntityIds,
    TArray<FLuauFlowEntityDebugSnapshot>& OutSnapshots) const
{
    check(IsInGameThread());
    OutSnapshots.Reset();
    std::vector<lf::EntityDebugSnapshot> Snapshots;
    if (!Runtime || !Runtime->GetEntityDebugSnapshots({EntityIds.GetData(), static_cast<SIZE_T>(EntityIds.Num())}, Snapshots))
    {
        return false;
    }
    OutSnapshots.Reserve(static_cast<int32>(Snapshots.size()));
    for (const auto& Snapshot : Snapshots)
    {
        auto& Item = OutSnapshots.AddDefaulted_GetRef();
        Item.EntityId = Snapshot.EntityId;
        Item.ActivePath = Snapshot.ActivePath;
        Item.ActionToken = Snapshot.ActionToken;
        Item.HostEpoch = Snapshot.HostEpoch;
        Item.bFaulted = Snapshot.Faulted;
        Item.Error = UTF8_TO_TCHAR(Snapshot.Error.c_str());
        if (WorldConfig.bEnableCorePresentation)
        {
            Item.Presentation = Snapshot.Presentation ? LuauFlow::ToUE(*Snapshot.Presentation) : FLuauFlowSyncedState{};
        }
    }
    return true;
}

bool ULuauFlowSubsystem::GetEntityDebugPosition(uint64 EntityId, FVector& OutPosition) const
{
    check(IsInGameThread());
    if (!Runtime)
    {
        return false;
    }
    if (const auto* Sim = Runtime->GetDeterministicSim())
    {
        lf::FixedVec3 Position;
        if (Sim->GetPosition(EntityId, Position))
        {
            constexpr double Scale = lf::Fixed::Scale;
            OutPosition = FVector(Position.X.Raw / Scale, Position.Y.Raw / Scale, Position.Z.Raw / Scale);
            return true;
        }
    }
    const auto Host = Runtime->GetHandleRegistry().ResolveById(EntityId).Handle.GetHostType();
    const char* Query = Host == lf::HostType::Mass ? "massPosition" : "getPosition";
    lf::Vec3f Position;
    if (Runtime->ReadDebugPosition(Query, EntityId, Position))
    {
        OutPosition = LuauFlow::ToUE(Position);
        return !OutPosition.ContainsNaN();
    }
    return false;
}

uint64 ULuauFlowSubsystem::GetDebugGhostDrops() const
{
    check(IsInGameThread());
    return Runtime ? Runtime->GetDebugGhostDrops() : 0;
}

bool ULuauFlowSubsystem::IsFrameNewer(uint32 LogicalFrameIndex) const
{
    return !bHasFrame || static_cast<int32>(LogicalFrameIndex - LastExecutedFrameIndex) > 0;
}

bool ULuauFlowSubsystem::IsValidDeltaTime(double LogicDeltaTime) const
{
    return FMath::IsFinite(LogicDeltaTime) && LogicDeltaTime >= 0.0 &&
        (!IsDeterministicExecution() || FMath::IsNearlyEqual(LogicDeltaTime, WorldConfig.FixedDtMs / 1000.0, 1.e-9));
}

bool ULuauFlowSubsystem::ExecuteStep(const FLuauFlowStepDriverToken& Token, uint32 LogicalFrameIndex,
    double LogicDeltaTime)
{
    check(IsInGameThread());
    return CanStep() && IsValidToken(Token) && PendingExternalFrames.IsEmpty() &&
        IsFrameNewer(LogicalFrameIndex) && IsValidDeltaTime(LogicDeltaTime) &&
        AdvanceFrame(LogicalFrameIndex, LogicDeltaTime);
}

bool ULuauFlowSubsystem::SubmitExternalFrame(const FLuauFlowStepDriverToken& Token, uint32 LogicalFrameIndex,
    double LogicDeltaTime)
{
    check(IsInGameThread());
    if (!CanStep() || !IsValidToken(Token) || WorldConfig.StepDriverMode.GetValue() != ELuauFlowStepDriver::ExternalLogicFrame ||
        !FindStepDriver(ELuauFlowStepDriver::MassPhase) || !IsValidDeltaTime(LogicDeltaTime))
    {
        return false;
    }
    const bool bNewer = PendingExternalFrames.IsEmpty() ? IsFrameNewer(LogicalFrameIndex) :
        static_cast<int32>(LogicalFrameIndex - PendingExternalFrames.Last().LogicalFrameIndex) > 0;
    if (!bNewer)
    {
        return false;
    }
    PendingExternalFrames.PushLast({LogicalFrameIndex, LogicDeltaTime});
    return true;
}

void ULuauFlowSubsystem::DrainAuthorizedExternalFramesForMassPhase(FMassStepConsumerKey Key,
    TArray<FLuauFlowPendingExternalFrame>& OutFrames)
{
    check(IsInGameThread());
    OutFrames.Reset();
    if (CanStep() && Key.Provider == FindStepDriver(ELuauFlowStepDriver::MassPhase) && !PendingExternalFrames.IsEmpty())
    {
        // One frame per Mass processing scope; the authorized frame stays queued until accepted.
        OutFrames.Add(PendingExternalFrames.First());
    }
}

bool ULuauFlowSubsystem::ExecuteAuthorizedExternalFrameForMassPhase(FMassStepConsumerKey Key,
    const FLuauFlowPendingExternalFrame& Frame)
{
    check(IsInGameThread());
    if (!CanStep() || Key.Provider != FindStepDriver(ELuauFlowStepDriver::MassPhase) || PendingExternalFrames.IsEmpty())
    {
        return false;
    }
    const FLuauFlowPendingExternalFrame Pending = PendingExternalFrames.First();
    if (Pending.LogicalFrameIndex != Frame.LogicalFrameIndex || Pending.LogicDeltaTime != Frame.LogicDeltaTime)
    {
        return false;
    }
    const bool bAccepted = AdvanceFrame(Pending.LogicalFrameIndex, Pending.LogicDeltaTime);
    if (bAccepted && !PendingExternalFrames.IsEmpty())
    {
        PendingExternalFrames.PopFirst();
    }
    return bAccepted;
}

bool ULuauFlowSubsystem::AdvanceFrame(uint32 LogicalFrameIndex, double LogicDeltaTime)
{
    SCOPE_CYCLE_COUNTER(STAT_LuauFlow_Step);
    TRACE_CPUPROFILER_EVENT_SCOPE(LuauFlow_Step);
    if (GLuauFlowDriving) return false;
    TGuardValue<bool> Driving(GLuauFlowDriving, true);
    TGuardValue<bool> Stepping(bInStep, true);
    OnBeforeStepDelegate.Broadcast();
    if (VMState != ELuauFlowVMState::Running)
    {
        return FinishStep(lf::StepStatus::Faulted);
    }
    TOptional<FLuauFlowHotReloadResult> ReloadResult;
    if (!PendingReloadModules.IsEmpty())
    {
        TArray<FString> Requested = MoveTemp(PendingReloadModules);
        ReloadResult = ExecuteHotReload(Requested);
    }
#if ENABLE_VISUAL_LOG && !UE_BUILD_SHIPPING
    if (!IsDeterministicExecution())
    {
        Runtime->SetDebugOutputEnabled(IsVisualLogEnabled() && FVisualLogger::IsRecording());
    }
#endif
    const double DeltaTime = IsDeterministicExecution() ? WorldConfig.FixedDtMs / 1000.0 : LogicDeltaTime;
    const lf::StepStatus Status = Runtime->BeginStep(DeltaTime, LogicalFrameIndex).Status;
    if (Status == lf::StepStatus::Ok || Status == lf::StepStatus::DebugPaused)
    {
        bHasFrame = true;
        LastExecutedFrameIndex = LogicalFrameIndex;
    }
    else if (Status == lf::StepStatus::InvalidArgument)
    {
        UE_LOG(LogLuauFlow, Warning, TEXT("Native runtime refused logical frame %u"), LogicalFrameIndex);
    }
    const bool bFinished = FinishStep(Status);
    if (ReloadResult.IsSet())
    {
        OnHotReloadCompleteDelegate.Broadcast(ReloadResult.GetValue());
    }
    return bFinished;
}

bool ULuauFlowSubsystem::ResumeDebugStep()
{
    return ResumeDebugStepInternal(ELuauFlowDebugResume::Continue);
}

bool ULuauFlowSubsystem::ResumeDebugStepInternal(ELuauFlowDebugResume Mode)
{
    check(IsInGameThread());
    if (VMState != ELuauFlowVMState::DebugPaused || bInStep || !DestroyingEntities.IsEmpty())
    {
        return false;
    }
    if (GLuauFlowDriving) return false;
    TGuardValue<bool> Driving(GLuauFlowDriving, true);
    TGuardValue<bool> Stepping(bInStep, true);
    OnBeforeStepDelegate.Broadcast();
    if (VMState != ELuauFlowVMState::DebugPaused)
    {
        return FinishStep(lf::StepStatus::Faulted);
    }
    VMState = ELuauFlowVMState::Running;
    return FinishStep(Runtime->ResumeDebugStep(static_cast<lf::DebugResumeMode>(Mode)).Status);
}

bool ULuauFlowSubsystem::FinishStep(lf::StepStatus Status)
{
    if (Status == lf::StepStatus::Ok)
    {
        {
            SCOPE_CYCLE_COUNTER(STAT_LuauFlow_Dispatch);
            TRACE_CPUPROFILER_EVENT_SCOPE(LuauFlow_Dispatch);
            Runtime->DispatchOutbound();
        }

        const uint64 PreviousGCNanoseconds = Runtime->GetStats().GCNanoseconds;
        Runtime->EndStep();
        INC_FLOAT_STAT_BY(STAT_LuauFlow_GC, (Runtime->GetStats().GCNanoseconds - PreviousGCNanoseconds) / 1.e6);
    }
    if (bPendingShutdown)
    {
        FinishDeinitialize();
        return false;
    }
    if (Status == lf::StepStatus::Ok)
    {
        const uint32 CurrentGCRequest = LuauFlow::RuntimeConsole::GetManualGCRequest();
        if (LastManualGCRequest != CurrentGCRequest && Runtime->GetState() == lf::RuntimeState::Running)
        {
            TRACE_CPUPROFILER_EVENT_SCOPE(LuauFlow_ManualGC);
            LastManualGCRequest = CurrentGCRequest;
            Runtime->CollectGarbage();
        }
    }
    RefreshVMState();
    FlushPendingBindingStops();
    if (VMState == ELuauFlowVMState::Running && !PausedDestroys.IsEmpty())
    {
        // Keep later requests visible to reentrant callbacks until each guard runs.
        for (int32 Index = 0; Index < PausedDestroys.Num(); ++Index)
        {
            const auto Request = PausedDestroys[Index];
            PausedDestroys[Index].Key = {};
            DestroyEntity(Request.Key, Request.Value);
        }
        PausedDestroys.Reset();
    }
    OnAfterStepDelegate.Broadcast();
    if (bPendingShutdown)
    {
        FinishDeinitialize();
        return false;
    }
    return VMState == ELuauFlowVMState::DebugPaused ||
        (Status == lf::StepStatus::Ok && VMState == ELuauFlowVMState::Running);
}

void ULuauFlowSubsystem::RefreshVMState()
{
    if (VMState == ELuauFlowVMState::Faulted || !Runtime)
    {
        return;
    }
    switch (Runtime->GetState())
    {
    case lf::RuntimeState::Running:
        VMState = ELuauFlowVMState::Running;
        break;
    case lf::RuntimeState::DebugPaused:
        VMState = ELuauFlowVMState::DebugPaused;
        break;
    case lf::RuntimeState::Faulted:
        VMState = ELuauFlowVMState::Faulted;
        PendingExternalFrames.Reset();
        if (ActiveDriver == DefaultStepDriver.Get())
        {
            DefaultStepDriver->SetTickFunctionEnable(false);
        }
        NotifyRuntimeUnavailable(ELuauFlowRuntimeUnavailableReason::Faulted);
        break;
    default:
        break;
    }
}

lf::RuntimeNativeMemoryStats ULuauFlowSubsystem::GetNativeMemoryStats() const
{
    check(IsInGameThread());
    return Runtime ? Runtime->GetNativeMemoryStats() : lf::RuntimeNativeMemoryStats{};
}

lf::InboundStaging* ULuauFlowSubsystem::GetInboundStaging()
{
    check(IsInGameThread());
    return VMState == ELuauFlowVMState::Running ? &Runtime->GetInboundStaging() : nullptr;
}

uint32 ULuauFlowSubsystem::GetActiveActionToken(FLuauFlowHandle Handle) const
{
    check(IsInGameThread());
    return Runtime ? Runtime->GetActiveActionToken(LuauFlow::FromUE(Handle)) : 0;
}

bool ULuauFlowSubsystem::DrainStagingForMigration()
{
    check(IsInGameThread());
    const bool bDrained = Runtime && Runtime->DrainStagingForMigration();
    RefreshVMState();
    return bDrained;
}

void ULuauFlowSubsystem::FaultRuntime(const FString& Reason)
{
    check(IsInGameThread());
    if (Runtime)
    {
        Runtime->FaultExternal(TCHAR_TO_UTF8(*Reason));
        RefreshVMState();
    }
}

lf::BufferStatus ULuauFlowSubsystem::SubmitActionDone(const FLuauFlowActionTicket& Ticket, lf::gen::Core::ActionResult Result)
{
    check(IsInGameThread());
    if (VMState != ELuauFlowVMState::Running)
    {
        return lf::BufferStatus::Busy;
    }
    const lf::BufferStatus Status = Runtime->SubmitActionDone(LuauFlow::FromUE(Ticket), Result);
    RefreshVMState();
    return Status;
}

FLuauFlowHandle ULuauFlowSubsystem::CreateEntity(ELuauFlowHostType HostType, lf::NameId Script, uint32 SpawnFlags,
    uint64 HostUserData, uint32 Seed)
{
    check(IsInGameThread());
    if (VMState != ELuauFlowVMState::Running)
    {
        return {};
    }
    const lf::Handle Handle = Runtime->CreateEntity(static_cast<lf::HostType>(HostType), Script, SpawnFlags, HostUserData, Seed);
    RefreshVMState();
    return LuauFlow::ToUE(Handle);
}

bool ULuauFlowSubsystem::IsDestroyPending(uint64 EntityId) const
{
    check(IsInGameThread());
    return DestroyingEntities.Contains(EntityId) || PausedDestroys.ContainsByPredicate([EntityId](const auto& Request)
    {
        return Request.Key.GetEntityId() == EntityId;
    });
}

bool ULuauFlowSubsystem::DestroyEntity(FLuauFlowHandle Handle, uint8 Reason)
{
    check(IsInGameThread());
    const lf::Handle NativeHandle = LuauFlow::FromUE(Handle);
    if (IsDestroyPending(Handle.GetEntityId()))
    {
        return false;
    }

    const auto* Guard = BeforeDestroyCallbacks.Find(Handle.GetHostType());
    const auto* Cleanup = HostCleanupCallbacks.Find(Handle.GetHostType());
    const bool bPaused = VMState == ELuauFlowVMState::DebugPaused;
    if (bPaused)
    {
        if (!Cleanup || !Cleanup->IsBound() || !Runtime->GetHandleRegistry().IsValidExact(NativeHandle))
        {
            return false;
        }
        if (Guard && Guard->IsBound())
        {
            // A veto on resume must leave the executor and visual intact.
            PausedDestroys.Emplace(Handle, Reason);
            return true;
        }
    }
    else if (VMState != ELuauFlowVMState::Running || !Runtime->CanDestroyEntity(NativeHandle))
    {
        return false;
    }

    // Copy a delegate before invoking it. A callback may destroy another entity or tear down the world.
    const uint64 PreviousRuntimeId = GetRuntimeId();
    const auto PreviousState = VMState;
    auto Invoke = [&](const FOnLuauFlowBeforeDestroyEntity& Registered)
    {
        const FOnLuauFlowBeforeDestroyEntity Callback = Registered;
        DestroyingEntities.Add(Handle.GetEntityId());
        const bool bAllowed = Callback.Execute(Handle);
        DestroyingEntities.Remove(Handle.GetEntityId());
        return bAllowed && VMState == PreviousState && PreviousRuntimeId == GetRuntimeId() &&
            (bPaused || Runtime->CanDestroyEntity(NativeHandle));
    };

    // A dead project guard no longer vetoes. Required host cleanup must still be bound.
    if (Guard && (Guard->IsBound() ? !Invoke(*Guard) : Handle.GetHostType() != ELuauFlowHostType::Actor))
    {
        return false;
    }
    if (Cleanup && (!Cleanup->IsBound() || !Invoke(*Cleanup)))
    {
        return false;
    }
    if (bPaused)
    {
        PausedDestroys.Emplace(Handle, Reason);
        return true;
    }
    const bool bDestroyed = Runtime->DestroyEntity(NativeHandle, Reason);
    if (bDestroyed)
    {
        TObjectPtr<ULuauFlowScriptBinding> Binding;
        if (ScriptBindings.RemoveAndCopyValue(Handle.Raw, Binding))
        {
            PendingBindingStops.Remove(Handle.Raw);
            Binding->ClearIdentity();
        }
    }
    RefreshVMState();
    return bDestroyed;
}

ULuauFlowScriptBinding* ULuauFlowSubsystem::FindScriptBinding(FLuauFlowHandle Handle) const
{
    check(IsInGameThread());
    const auto* Binding = ScriptBindings.Find(Handle.Raw);
    return VMState == ELuauFlowVMState::Running && Binding && (*Binding)->IsActive() ? Binding->Get() : nullptr;
}

bool ULuauFlowSubsystem::BeforeDestroyVirtual(FLuauFlowHandle Handle)
{
    if (const auto* Binding = ScriptBindings.Find(Handle.Raw))
    {
        if ((*Binding)->bStopping)
        {
            return false;
        }
        (*Binding)->Revoke();
        return true;
    }
    const auto Callback = UserBeforeDestroyVirtual;
    return !Callback || !Callback->IsBound() || Callback->Execute(Handle);
}

void ULuauFlowSubsystem::FlushPendingBindingStops()
{
    if (VMState != ELuauFlowVMState::Running || PendingBindingStops.IsEmpty())
    {
        return;
    }
    const auto Pending = MoveTemp(PendingBindingStops);
    for (const uint64 Raw : Pending)
    {
        if (const auto* Binding = ScriptBindings.Find(Raw))
        {
            DestroyEntity(FLuauFlowHandle{Raw}, (*Binding)->StopReason);
        }
    }
}

bool ULuauFlowSubsystem::Rebind(FLuauFlowHandle Handle, ELuauFlowHostType NewHost, uint64 NewUserData,
    lf::gen::Core::MigrationHandoffPolicy Policy, FLuauFlowHandle& OutNewHandle, uint16& OutNewEpoch,
    FLuauFlowActionTicket& OutNewTicket, bool& bOutIssuedNewTicket)
{
    check(IsInGameThread());
    OutNewHandle = {};
    OutNewEpoch = 0;
    OutNewTicket = {};
    bOutIssuedNewTicket = false;
    if (VMState != ELuauFlowVMState::Running || IsDestroyPending(Handle.GetEntityId()) ||
        ScriptBindings.Contains(Handle.Raw))
    {
        return false;
    }

    // A previous Cancel/Reemit may have revoked the ticket while its token remains
    // in the slot. Never reissue that token merely because a later host asks to continue.
    using FPolicy = lf::gen::Core::MigrationHandoffPolicy;
    if (Policy == FPolicy::ContinueExisting && !Runtime->GetDeterministicSim())
    {
        const auto* Slot = Runtime->GetHandleRegistry().FindInFlight(LuauFlow::FromUE(Handle));
        if (Slot && Slot->ActiveHandle.IsZero() && Runtime->GetActiveActionToken(LuauFlow::FromUE(Handle)) != 0 &&
            !Slot->bCompleted)
        {
            Policy = FPolicy::Reemit;
        }
    }

    lf::Handle NewHandle;
    lf::ActionTicket NewTicket;
    const bool bRebound = Runtime->Rebind(LuauFlow::FromUE(Handle), static_cast<lf::HostType>(NewHost),
        NewUserData, Policy, NewHandle, OutNewEpoch, NewTicket, bOutIssuedNewTicket);
    OutNewHandle = LuauFlow::ToUE(NewHandle);
    OutNewTicket = LuauFlow::ToUE(NewTicket);
    RefreshVMState();
    return bRebound;
}

lf::BufferStatus ULuauFlowSubsystem::WriteInboundRaw(uint16 MessageId, FLuauFlowHandle Target, const void* Payload,
    uint16 Size, lf::ProducerKey Producer)
{
    check(IsInGameThread());
    if (VMState != ELuauFlowVMState::Running)
    {
        return lf::BufferStatus::Busy;
    }
    const lf::BufferStatus Status = Runtime->WriteInboundRaw(MessageId, LuauFlow::FromUE(Target), Payload, Size, Producer);
    RefreshVMState();
    return Status;
}

lf::NameId ULuauFlowSubsystem::InternName(const FString& Name)
{
    check(IsInGameThread());
    if (VMState != ELuauFlowVMState::Running)
    {
        return 0;
    }
    const FTCHARToUTF8 Utf8(*Name, Name.Len());
    return Runtime->InternName({Utf8.Get(), static_cast<std::size_t>(Utf8.Length())});
}

void* ULuauFlowSubsystem::Allocate(void*, void* Ptr, std::size_t, std::size_t NewSize)
{
    LLM_SCOPE_BYTAG(LuauFlow);
    if (NewSize == 0)
    {
        FMemory::Free(Ptr);
        return nullptr;
    }
    return FMemory::Realloc(Ptr, NewSize);
}

void ULuauFlowSubsystem::Log(void* Context, lf::LogLevel Level, const char* Message)
{
    const FUTF8ToTCHAR Text(Message);
    switch (Level)
    {
    case lf::LogLevel::Debug:
        UE_LOG(LogLuauFlow, Verbose, TEXT("%s"), Text.Get());
        break;
    case lf::LogLevel::Info:
        UE_LOG(LogLuauFlow, Log, TEXT("%s"), Text.Get());
        break;
    case lf::LogLevel::Warning:
        UE_LOG(LogLuauFlow, Warning, TEXT("%s"), Text.Get());
        break;
    case lf::LogLevel::Error:
        if (static_cast<const ULuauFlowSubsystem*>(Context)->bHotReloading)
        {
            UE_LOG(LogLuauFlow, Warning, TEXT("%s"), Text.Get());
        }
        else
        {
            UE_LOG(LogLuauFlow, Error, TEXT("%s"), Text.Get());
        }
        break;
    case lf::LogLevel::Fatal:
        UE_LOG(LogLuauFlow, Fatal, TEXT("%s"), Text.Get());
        break;
    }
}

void ULuauFlowSubsystem::OnOutboundReady(void* Context, const std::uint8_t* Data, std::uint32_t Size,
    std::uint32_t MessageCount, std::uint32_t FrameIndex)
{
    auto& Subsystem = *static_cast<ULuauFlowSubsystem*>(Context);
#if !NO_LOGGING
    const int32 BufferLogLevel = LuauFlow::RuntimeConsole::GetBufferLogLevel();
    if (BufferLogLevel > 0)
    {
        UE_LOG(LogLuauFlow, Log, TEXT("Outbound frame %u: %u messages, %u bytes"), FrameIndex, MessageCount, Size);
        if (BufferLogLevel >= 2)
        {
            std::size_t Offset = sizeof(lf::FrameHeader);
            for (uint32 Index = 0; Index < MessageCount; ++Index)
            {
                const lf::MessageHeader Message = lf::ReadUnaligned<lf::MessageHeader>(Data + Offset);
                UE_LOG(LogLuauFlow, Log, TEXT("  [%u] message 0x%04x, %u bytes"), Index, Message.MessageId, Message.PayloadSize);
                Offset += sizeof(Message) + Message.PayloadSize;
            }
        }
    }
#endif
    Subsystem.OnOutboundReadyDelegate.Broadcast(Data, Size, MessageCount, FrameIndex);
}
