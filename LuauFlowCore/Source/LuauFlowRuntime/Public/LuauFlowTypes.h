// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#pragma once

#include "CoreMinimal.h"
#include "Misc/Optional.h"
#include "UObject/SoftObjectPtr.h"
#include "LuauFlowTypes.generated.h"

class ULuauFlowActionCatalog;
class ULuauFlowSubsystem;

struct FLuauFlowQueryType
{
    FString Name;
    FString Signature; // Luau function type, including parameter names when provided.
    bool bDeterministic = false;
};

enum class ELuauFlowNativeTypeGroup : uint8 { Global, Native, Deterministic };

struct FLuauFlowNativeType
{
    ELuauFlowNativeTypeGroup Group;
    FString Name;
    FString Signature;
    bool bOptional = false;
};

UENUM(BlueprintType)
enum class ELuauFlowHostType : uint8
{
    Invalid = 0,
    Actor = 1,
    Mass = 2,
    Virtual = 3,
    Custom = 128
};

USTRUCT(BlueprintType)
struct LUAUFLOWRUNTIME_API FLuauFlowHandle
{
    GENERATED_BODY()

    UPROPERTY()
    uint64 Raw = 0;

    constexpr ELuauFlowHostType GetHostType() const { return static_cast<ELuauFlowHostType>(Raw >> 56); }
    constexpr uint64 GetEntityId() const { return Raw & 0xFFFFFFFFFFFFull; }
    constexpr bool IsValid() const { return GetHostType() != ELuauFlowHostType::Invalid; }
    constexpr bool IsZero() const { return Raw == 0; }
    constexpr bool operator==(const FLuauFlowHandle& Other) const { return Raw == Other.Raw; }
};

static_assert(sizeof(FLuauFlowHandle) == 8);

struct FLuauFlowActionTicket
{
    FLuauFlowActionTicket() = default;
    constexpr FLuauFlowActionTicket(uint64 InRuntimeId, FLuauFlowHandle InHandle, uint32 InToken, uint16 InStartEpoch)
        : RuntimeId(InRuntimeId), Handle(InHandle), Token(InToken), StartEpoch(InStartEpoch)
    {
    }

    constexpr uint64 GetRuntimeId() const { return RuntimeId; }
    constexpr FLuauFlowHandle GetHandle() const { return Handle; }
    constexpr uint32 GetToken() const { return Token; }
    constexpr uint16 GetStartEpoch() const { return StartEpoch; }

private:
    uint64 RuntimeId = 0;
    FLuauFlowHandle Handle;
    uint32 Token = 0;
    uint16 StartEpoch = 0;
};

class FLuauFlowStepDriverToken final
{
public:
    FLuauFlowStepDriverToken() = default;
    FLuauFlowStepDriverToken(const FLuauFlowStepDriverToken&) = delete;
    FLuauFlowStepDriverToken& operator=(const FLuauFlowStepDriverToken&) = delete;

    FLuauFlowStepDriverToken(FLuauFlowStepDriverToken&& Other) noexcept
    {
        *this = MoveTemp(Other);
    }

    FLuauFlowStepDriverToken& operator=(FLuauFlowStepDriverToken&& Other) noexcept
    {
        if (this != &Other)
        {
            RuntimeId = Other.RuntimeId;
            DriverId = Other.DriverId;
            Other.RuntimeId = 0;
            Other.DriverId = 0;
        }
        return *this;
    }

private:
    friend class ULuauFlowSubsystem;

    FLuauFlowStepDriverToken(uint64 InRuntimeId, uint64 InDriverId)
        : RuntimeId(InRuntimeId), DriverId(InDriverId)
    {
    }

    uint64 RuntimeId = 0;
    uint64 DriverId = 0;
};

UENUM()
enum class ELuauFlowExecutionPreset : uint8
{
    UEDefaultReplication,
    ExternalSimulation,
    CoreDeterministic,
    Custom
};

UENUM()
enum class ELuauFlowVMNodePolicy : uint8
{
    AuthorityOnly,
    AllSimulationNodes
};

UENUM()
enum class ELuauFlowEntitySpawnPolicy : uint8
{
    HostLifecycleAuto,
    ExternalCommandOnly
};

UENUM()
enum class ELuauFlowStepDriver : uint8
{
    DefaultWorldTick,
    MassPhase,
    ExternalLogicFrame
};

UENUM()
enum class ELuauFlowCompletionAuthority : uint8
{
    HostExecutor,
    ProjectSimulation,
    CoreDeterministicSim
};

UENUM()
enum class ELuauFlowVMState : uint8
{
    Uninitialized,
    Passive,
    Booting,
    Running,
    DebugPaused,
    Faulted
};

UENUM()
enum class ELuauFlowGCMode : uint8
{
    Adaptive,
    Fixed
};

USTRUCT()
struct LUAUFLOWRUNTIME_API FLuauFlowPerformanceConfig
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, Category = "Performance")
    ELuauFlowGCMode GarbageCollection = ELuauFlowGCMode::Adaptive;

    /** Non-deterministic regular frames only. Valid intervals are 1, 8, 16, 32 and 64. */
    UPROPERTY(EditAnywhere, Category = "Performance")
    uint32 WatchdogClockInterval = 1;
};

USTRUCT()
struct LUAUFLOWRUNTIME_API FLuauFlowQueueConfig
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, Category = "Queues", meta = (ClampMin = "1"))
    uint32 ControlCapacity = 65536;

    UPROPERTY(EditAnywhere, Category = "Queues")
    bool bEnableWorkerStaging = true;

    UPROPERTY(EditAnywhere, Category = "Queues", meta = (ClampMin = "1", EditCondition = "bEnableWorkerStaging"))
    uint32 StagingShardCount = 32;

    UPROPERTY(EditAnywhere, Category = "Queues", meta = (ClampMin = "1", EditCondition = "bEnableWorkerStaging"))
    uint32 StagingRecordsPerShard = 2048;

    static FLuauFlowQueueConfig ObjectOnly(uint32 Controls = 65536)
    {
        FLuauFlowQueueConfig Config;
        Config.ControlCapacity = Controls;
        Config.bEnableWorkerStaging = false;
        Config.StagingShardCount = Config.StagingRecordsPerShard = 0;
        return Config;
    }
};

USTRUCT()
struct LUAUFLOWRUNTIME_API FLuauFlowWorldConfig
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, Category = "Execution")
    ELuauFlowExecutionPreset ExecutionPreset = ELuauFlowExecutionPreset::UEDefaultReplication;

    // An unset option inherits the preset. An explicitly set false/zero is an override.
    UPROPERTY(EditAnywhere, Category = "Execution")
    TOptional<ELuauFlowVMNodePolicy> VMNodePolicy;

    UPROPERTY(EditAnywhere, Category = "Execution")
    TOptional<ELuauFlowEntitySpawnPolicy> EntitySpawnPolicy;

    UPROPERTY(EditAnywhere, Category = "Execution")
    TOptional<ELuauFlowStepDriver> StepDriverMode;

    UPROPERTY(EditAnywhere, Category = "Execution")
    TOptional<bool> bDeterministicExecution;

    UPROPERTY(EditAnywhere, Category = "Execution")
    TOptional<ELuauFlowCompletionAuthority> CompletionAuthority;

    UPROPERTY(EditAnywhere, Category = "Execution", meta = (ClampMin = "0"))
    int32 FixedDtMs = 0;

    UPROPERTY(EditAnywhere, Category = "Execution")
    uint64 MatchSeed = 0;

    UPROPERTY(EditAnywhere, Category = "VM")
    uint64 MaxDeterministicInstructions = 0;

    UPROPERTY(EditAnywhere, Category = "VM")
    TOptional<bool> bEnableNativeCodegen;

    UPROPERTY(EditAnywhere, Category = "VM")
    TOptional<uint32> ScriptWatchdogMs;

    UPROPERTY(EditAnywhere, Category = "VM")
    TOptional<uint32> BootWatchdogMs;

    UPROPERTY(EditAnywhere, Category = "VM")
    TOptional<uint32> HotReloadWatchdogMs;

    /** Unset inherits the resolved regular frame budget. Zero disables only the first frame limit. */
    UPROPERTY(EditAnywhere, Category = "VM")
    TOptional<uint32> FirstStepWatchdogMs;

    UPROPERTY(EditAnywhere, Category = "VM")
    bool bEnableNumericFormulaEval = false;

    UPROPERTY(EditAnywhere, Category = "VM", meta = (ClampMin = "1"))
    uint32 NumericFormulaSafepointBudget = 1024;

    UPROPERTY(EditAnywhere, Category = "VM")
    uint32 MaxVMMemoryMB = 256;

    UPROPERTY(EditAnywhere, Category = "VM")
    uint32 GCStepBudgetKB = 64;

    UPROPERTY(EditAnywhere, Category = "Buffers")
    uint32 InitialInboundBytes = 64 * 1024;

    UPROPERTY(EditAnywhere, Category = "Buffers")
    uint32 InitialOutboundBytes = 64 * 1024;

    UPROPERTY(EditAnywhere, Category = "Buffers")
    uint32 MaxBufferBytes = 16 * 1024 * 1024;

    UPROPERTY(EditAnywhere, Category = "Buffers")
    FLuauFlowQueueConfig QueueConfig;

    UPROPERTY(EditAnywhere, Category = "Scripts")
    FLuauFlowPerformanceConfig PerformanceConfig;

    UPROPERTY(EditAnywhere, Category = "Scripts")
    FString EntryModule = TEXT("@luauflow/boot");

    // Alias keys may include @. Relative directories are relative to the project.
    UPROPERTY(EditAnywhere, Category = "Scripts")
    TMap<FString, FString> ScriptRoots;

    UPROPERTY(EditAnywhere, Category = "Scripts")
    bool bBytecodeOnly = false;

#if WITH_EDITOR
    // Lets Editor tooling boot from a separate staging tree. Cooked builds always use project Content.
    FString EditorBytecodeDirectory;
#endif

    UPROPERTY(EditAnywhere, Category = "Protocols")
    bool bEnableCorePresentation = false;

    UPROPERTY(EditAnywhere, Category = "Protocols")
    bool bEnableCoreRealtime = false;

    UPROPERTY(EditAnywhere, Category = "Protocols")
    bool bEnableCoreDeterminism = false;

    UPROPERTY(EditAnywhere, Category = "Protocols")
    TSoftObjectPtr<ULuauFlowActionCatalog> ActionCatalog;
};
