// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#pragma once

#include "Containers/Deque.h"
#include "LuauFlowDispatcher.h"
#include "LuauFlowPresentationTypes.h"
#include "LuauFlowScriptBinding.h"
#include "LuauFlowStepDriver.h"
#include "Subsystems/WorldSubsystem.h"
#include "luauflow/runtime.hpp"
#include "LuauFlowDebuggerTypes.h"
#include "LuauFlowSubsystem.generated.h"

class FLuauFlowStepTickFunction;
class ULuauFlowSubsystem;
struct FTickFunction;

using FLuauFlowRuntimeKey = uint32;
using FLuauFlowRuntimePolicy = lf::RuntimePolicy;
using FLuauFlowRuntimeLimits = lf::RuntimeLimits;
struct FLuauFlowRuntimeEntityRef
{
    uint64 RuntimeId = 0;
    FLuauFlowHandle Entity;
};
DECLARE_MULTICAST_DELEGATE_OneParam(FOnLuauFlowInstance, ULuauFlowSubsystem&);
struct FLuauFlowInstanceSubscription
{
    FDelegateHandle Added;
    FDelegateHandle Removing;
};

// Runs on the game thread before the native handle is destroyed. Return false to reject destruction.
DECLARE_DELEGATE_RetVal_OneParam(bool, FOnLuauFlowBeforeDestroyEntity, FLuauFlowHandle);

// Borrowed only for the duration of the boot configuration callback.
class LUAUFLOWRUNTIME_API FLuauFlowRuntimeBootContext final
{
public:
    FLuauFlowRuntimeBootContext(const FLuauFlowRuntimeBootContext&) = delete;
    FLuauFlowRuntimeBootContext& operator=(const FLuauFlowRuntimeBootContext&) = delete;

    lf::SchemaStatus RegisterSchema(std::string_view Name, uint64 Hash, std::span<const std::string_view> Imports,
        bool bDeterministic, std::span<const lf::MessageMeta> Messages, std::span<const lf::FlagExtension> FlagExtensions);
    bool RegisterScriptRoot(const FString& Alias, const FString& Directory);
    bool SetPolicy(const lf::RuntimePolicy& Policy);
    uint32 GetRuntimeKey() const;
    lf::NumericEvalStatus RegisterNumericFormula(const FString& VirtualPath, uint32 Arity,
        lf::NumericFormulaHandle& OutHandle, uint32 SafepointBudget = 0);
    bool RegisterHostDispatcher(lf::HostType HostType, lf::IBufferDispatcher* Dispatcher);
    bool RegisterBeforeDestroyEntity(ELuauFlowHostType HostType, FOnLuauFlowBeforeDestroyEntity Callback);
    // The Actor host installs cleanup separately so a project guard can veto before unbinding.
    bool RegisterHostCleanup(ELuauFlowHostType HostType, FOnLuauFlowBeforeDestroyEntity Callback);
    bool RegisterRangeDispatcher(uint16 FirstId, uint16 LastId, lf::IBufferDispatcher* Dispatcher);
    bool RegisterQueryProvider(ILuauFlowQueryProvider* Provider);
    bool SetDeterministicSourceValidator(lf::DeterministicScriptValidatorFn Validator, void* UserData);
    const FLuauFlowWorldConfig& GetWorldConfig() const;
    void RejectConfiguration(const FString& Reason)
    {
        if (ConfigurationError.IsEmpty()) { ConfigurationError = Reason; }
    }

private:
    friend class ULuauFlowSubsystem;
    explicit FLuauFlowRuntimeBootContext(ULuauFlowSubsystem& InSubsystem) : Subsystem(InSubsystem) {}

    ULuauFlowSubsystem& Subsystem;
    FString ConfigurationError;
};

DECLARE_MULTICAST_DELEGATE_OneParam(FOnLuauFlowConfigureRuntime, FLuauFlowRuntimeBootContext&);
DECLARE_MULTICAST_DELEGATE(FOnLuauFlowRuntimeLifecycle);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnLuauFlowCheckIdle, bool&);
DECLARE_MULTICAST_DELEGATE_TwoParams(FOnLuauFlowRuntimeUnavailable, uint64, ELuauFlowRuntimeUnavailableReason);
DECLARE_MULTICAST_DELEGATE(FOnLuauFlowStepBoundary);
// Data is a borrowed, validated Outbound frame. It is reset after the delegate returns.
DECLARE_MULTICAST_DELEGATE_FourParams(FOnLuauFlowOutboundReady, const uint8*, uint32, uint32, uint32);

struct FLuauFlowHotReloadResult
{
    lf::HotReloadStatus Status = lf::HotReloadStatus::InvalidState;
    TArray<FString> ReloadedModules;
    int32 MigratedEntities = 0;
    double ElapsedMs = 0;
    TArray<FString> Diagnostics;
};

struct FLuauFlowEntityDebugSnapshot
{
    uint64 EntityId = 0;
    lf::NameId ActivePath = 0;
    uint32 ActionToken = 0;
    uint16 HostEpoch = 0;
    bool bFaulted = false;
    FString Error;
    TOptional<FLuauFlowSyncedState> Presentation;
};

DECLARE_MULTICAST_DELEGATE_OneParam(FOnLuauFlowHotReloadComplete, const FLuauFlowHotReloadResult&);

UCLASS()
class LUAUFLOWRUNTIME_API ULuauFlowSubsystem : public UWorldSubsystem
{
    GENERATED_BODY()

public:
    ULuauFlowSubsystem();
    ~ULuauFlowSubsystem() override;

    bool ShouldCreateSubsystem(UObject* Outer) const override;
    void Initialize(FSubsystemCollectionBase& Collection) override;
    void OnWorldBeginPlay(UWorld& InWorld) override;
    void Deinitialize() override;

    // Only the world-owned default endpoint registers with the engine's subsystem collection.
    // Additional contexts use the same driver/dispatcher API and never receive engine initialization.
    uint32 GetRuntimeKey() const { return InstanceKey; }
    static ULuauFlowSubsystem* Find(UWorld* World, uint32 Key);
    ULuauFlowSubsystem* FindRuntime(uint32 Key) const;
    ULuauFlowSubsystem* CreateRuntime(uint32 Key);
    bool DestroyRuntime(uint32 Key);
    bool RestartRuntime(uint32 Key);
    TConstArrayView<uint32> GetRuntimeKeys() const { return OrderedKeys; }
    bool IsCurrent(const FLuauFlowRuntimeEntityRef& Ref) const;
    // Subscribe on the registry owner before replaying a stable, ordered key snapshot (including key 0).
    FLuauFlowInstanceSubscription ObserveInstances(FOnLuauFlowInstance::FDelegate Added,
        FOnLuauFlowInstance::FDelegate Removing);
    void ReportMissedBoot(const TCHAR* Capabilities) const;
    FOnLuauFlowInstance OnInstanceAdded;
    FOnLuauFlowInstance OnInstanceRemoving;
    static FLuauFlowWorldConfig ResolveConfig(const FLuauFlowWorldConfig& Config);
    bool BootWithConfig(const FLuauFlowWorldConfig& Config);
    // Call at a game-thread boundary after host producers have quiesced.
    bool ResetRuntime();

    ELuauFlowVMState GetVMState() const { return VMState; }
    bool ShouldRunVM() const;
    ELuauFlowCompletionAuthority GetCompletionAuthority() const;
    ELuauFlowEntitySpawnPolicy GetEntitySpawnPolicy() const;
    const FLuauFlowWorldConfig& GetWorldConfig() const { return WorldConfig; }
    ELuauFlowStepDriver GetStepDriverMode() const { return WorldConfig.StepDriverMode.GetValue(); }
    bool IsDeterministicExecution() const;
    lf::NumericEvalStatus EvaluateNumericFormula(lf::NumericFormulaHandle Handle, TConstArrayView<double> Inputs,
        double& OutResult);
    uint64 GetActionCatalogHash() const { return ActionCatalogHash; }
    const TMap<FString, FString>& GetScriptRoots() const { return VfsRoots; }
    static TArray<FLuauFlowNativeType> GetBuiltinFunctionTypes();
    void GetRegisteredQueryTypes(TArray<FLuauFlowQueryType>& OutQueries) const;
    bool RequestHotReload(const TArray<FString>& ChangedModules);
    FLuauFlowHotReloadResult ExecuteHotReloadNow(const TArray<FString>& ChangedModules);
    FString ResolveName(lf::NameId Id) const;
    FLuauFlowHandle ResolveHandleById(uint64 EntityId) const;
    // Borrow the sealed Inbound frame during OnOutboundReadyDelegate. The view expires at EndStep.
    lf::BufferSlice GetInboundView() const;
    bool GetEntityDebugSnapshots(TConstArrayView<uint64> EntityIds, TArray<FLuauFlowEntityDebugSnapshot>& OutSnapshots) const;
    bool GetEntityDebugPosition(uint64 EntityId, FVector& OutPosition) const;
    uint64 GetDebugGhostDrops() const;

    // Providers must unregister before destruction and remain registered while selected.
    bool RegisterStepDriverProvider(ILuauFlowStepDriver& Provider);
    bool UnregisterStepDriverProvider(ILuauFlowStepDriver& Provider);
    bool ExecuteStep(const FLuauFlowStepDriverToken& Token, uint32 LogicalFrameIndex, double LogicDeltaTime);
    bool SubmitExternalFrame(const FLuauFlowStepDriverToken& Token, uint32 LogicalFrameIndex, double LogicDeltaTime);
    bool ResumeDebugStep();
#if WITH_EDITOR
    bool AttachDebugger();
    void DetachDebugger();
    bool SetDebugBreakpoints(const FString& Source, TArray<FLuauFlowDebugBreakpoint>& Breakpoints);
    bool RequestDebugPause();
    bool ResumeDebugStep(ELuauFlowDebugResume Mode);
    ELuauFlowDebugStop GetDebugStopReason() const;
    void GetDebugStack(TArray<FLuauFlowDebugFrame>& OutFrames) const;
    bool GetDebugVariables(int32 FrameId, bool bUpvalues, TArray<FLuauFlowDebugVariable>& OutVariables);
    bool GetDebugTable(int32 TableId, TArray<FLuauFlowDebugVariable>& OutVariables);
#endif
    void AddDefaultWorldTickPrerequisite(UObject& Owner, FTickFunction& Prerequisite);

    lf::BufferStatus SubmitActionDone(const FLuauFlowActionTicket& Ticket, lf::gen::Core::ActionResult Result);
    // Borrow for the current boot only. Quiesce Mass producers before runtime teardown.
    lf::InboundStaging* GetInboundStaging();
    lf::RuntimeNativeMemoryStats GetNativeMemoryStats() const;
    uint32 GetActiveActionToken(FLuauFlowHandle Handle) const;
    bool DrainStagingForMigration();
    void FaultRuntime(const FString& Reason);
    FLuauFlowHandle CreateEntity(ELuauFlowHostType HostType, lf::NameId Script, uint32 SpawnFlags,
        uint64 HostUserData, uint32 Seed = 0);
    // During a debug pause hosts with a cleanup callback can queue a request. A project
    // guard still gets the final decision after resume, before any binding is released.
    bool DestroyEntity(FLuauFlowHandle Handle, uint8 Reason);
    bool IsDestroyPending(uint64 EntityId) const;
    bool Rebind(FLuauFlowHandle Handle, ELuauFlowHostType NewHost, uint64 NewUserData,
        lf::gen::Core::MigrationHandoffPolicy Policy, FLuauFlowHandle& OutNewHandle, uint16& OutNewEpoch,
        FLuauFlowActionTicket& OutNewTicket, bool& bOutIssuedNewTicket);
    lf::BufferStatus WriteInboundRaw(uint16 MessageId, FLuauFlowHandle Target, const void* Payload,
        uint16 Size, lf::ProducerKey Producer = {});
    lf::NameId InternName(const FString& Name);

    const lf::Runtime* GetRuntime() const;
    uint64 GetRuntimeId() const { return RuntimeId; }
    ULuauFlowScriptBinding* FindScriptBinding(FLuauFlowHandle Handle) const;
    static bool IsVisualLogEnabled();

    // Register schemas, dispatchers, query providers and other native capabilities before Boot.
    FOnLuauFlowConfigureRuntime OnConfigureRuntimeDelegate;
    FOnLuauFlowRuntimeLifecycle OnRuntimeStartedDelegate;
    FOnLuauFlowRuntimeLifecycle OnRuntimeResetDelegate;
    // A boot rejected before the native runtime assigns an ID reports zero.
    // A host can veto an explicit registry mutation until its producer fence has completed.
    FOnLuauFlowCheckIdle OnCheckHostIdle;
    FOnLuauFlowRuntimeUnavailable OnRuntimeUnavailableDelegate;
    // Wraps a fresh step or debugger resume. AfterStep runs after the Outbound borrow has ended.
    FOnLuauFlowStepBoundary OnBeforeStepDelegate;
    FOnLuauFlowStepBoundary OnAfterStepDelegate;
    FOnLuauFlowOutboundReady OnOutboundReadyDelegate;
    FOnLuauFlowHotReloadComplete OnHotReloadCompleteDelegate;

private:
    UPROPERTY(Transient)
    TMap<uint32, TObjectPtr<ULuauFlowSubsystem>> Instances;
    TArray<uint32> OrderedKeys{0u};
    lf::ScriptLoadPolicy ScriptLoad = lf::ScriptLoadPolicy::Legacy;
    uint64 ModuleSizeLimit = 0;
    uint32 InstanceKey = 0;
    bool bEditingRegistry = false;
    FLuauFlowWorldConfig InitialConfig;
    bool HostsIdle();
    bool bCheckingHosts = false;
    void OrderTickDrivers();
    friend class FLuauFlowRuntimeBootContext;
    friend class ULuauFlowScriptBinding;
    friend class UMassLuauFlowStepProcessor;
#if WITH_DEV_AUTOMATION_TESTS
    friend class FLuauFlowExternalFrameQueueTest;
    friend class FLuauFlowStepDriverSelectionTest;
#endif

    class FQueryProviderAdapter;
    class FVirtualDispatcher;

    void DrainAuthorizedExternalFramesForMassPhase(FMassStepConsumerKey Key,
        TArray<FLuauFlowPendingExternalFrame>& OutFrames);
    bool ExecuteAuthorizedExternalFrameForMassPhase(FMassStepConsumerKey Key,
        const FLuauFlowPendingExternalFrame& Frame);

    void RegisterDefaultStepDriver();
    void DeselectStepDriver();
    ILuauFlowStepDriver* FindStepDriver(ELuauFlowStepDriver Mode) const;
    bool ValidateConfig(FString& OutError) const;
    bool FailBoot(const FString& Error);
    bool IsPassiveWorld() const;
    bool IsValidToken(const FLuauFlowStepDriverToken& Token) const;
    bool CanStep() const;
    bool IsFrameNewer(uint32 LogicalFrameIndex) const;
    bool IsValidDeltaTime(double LogicDeltaTime) const;
    bool AdvanceFrame(uint32 LogicalFrameIndex, double LogicDeltaTime);
    bool ResumeDebugStepInternal(ELuauFlowDebugResume Mode);
    FLuauFlowHotReloadResult ExecuteHotReload(TConstArrayView<FString> ChangedModules);
    bool FinishStep(lf::StepStatus Status);
    void FinishDeinitialize();
    void RefreshVMState();
    void NotifyRuntimeUnavailable(ELuauFlowRuntimeUnavailableReason Reason);
    bool BeforeDestroyVirtual(FLuauFlowHandle Handle);
    void FlushPendingBindingStops();

    bool ConfigureVfs(FString& OutError);
    bool RegisterScriptRoot(const FString& Alias, const FString& Directory);
    bool RegisterQueryProvider(ILuauFlowQueryProvider* Provider);
    void ReleaseRuntime();
    static lf::ScriptReadResult ReadScript(void* Context, const char* VirtualPath, std::uint8_t** OutData,
        std::size_t* OutSize, bool* bOutBytecode, lf::VfsFreeFn* OutFree);
    static void FreeScript(void* Context, std::uint8_t* Data);
    static void* Allocate(void* Context, void* Ptr, std::size_t OldSize, std::size_t NewSize);
    static void Log(void* Context, lf::LogLevel Level, const char* Message);
    static void OnOutboundReady(void* Context, const std::uint8_t* Data, std::uint32_t Size,
        std::uint32_t MessageCount, std::uint32_t FrameIndex);

    TUniquePtr<lf::ActionCatalog> ActionCatalog;
    TArray<TUniquePtr<FQueryProviderAdapter>> QueryProviderAdapters;
    TUniquePtr<lf::Runtime> Runtime;
    TUniquePtr<FLuauFlowStepTickFunction> DefaultStepDriver;
    TArray<ILuauFlowStepDriver*, TInlineAllocator<3>> StepDrivers;
    ILuauFlowStepDriver* ActiveDriver = nullptr;
    uint64 ActiveDriverId = 0;
    uint64 RuntimeId = 0;
    uint64 LastUnavailableRuntimeId = 0;
    uint64 ActionCatalogHash = 0;

    FLuauFlowWorldConfig WorldConfig;
    TMap<FString, FString> VfsRoots;
    FString BytecodeDirectory;
    TArray<FString> PendingReloadModules;
    TDeque<FLuauFlowPendingExternalFrame> PendingExternalFrames;
    TMap<ELuauFlowHostType, FOnLuauFlowBeforeDestroyEntity> BeforeDestroyCallbacks;
    TMap<ELuauFlowHostType, FOnLuauFlowBeforeDestroyEntity> HostCleanupCallbacks;
    TUniquePtr<FVirtualDispatcher> VirtualDispatcher;
    TOptional<FOnLuauFlowBeforeDestroyEntity> UserBeforeDestroyVirtual;
    lf::IBufferDispatcher* UserVirtualDispatcher = nullptr;

    UPROPERTY(Transient)
    TMap<uint64, TObjectPtr<ULuauFlowScriptBinding>> ScriptBindings;

    TSet<uint64> PendingBindingStops;
    TSet<uint64> DestroyingEntities;
    TArray<TPair<FLuauFlowHandle, uint8>> PausedDestroys;
    ELuauFlowVMState VMState = ELuauFlowVMState::Uninitialized;
    uint32 LastExecutedFrameIndex = 0;
    uint32 LastManualGCRequest = 0;
    bool bHasFrame = false;
    bool bInStep = false;
    bool bHotReloading = false;
    bool bDeinitializing = false;
    bool bPendingShutdown = false;
    bool bResettingRuntime = false;
    bool bNotifyingUnavailable = false;
    bool bNotifiedBootFailureWithoutId = false;
};
