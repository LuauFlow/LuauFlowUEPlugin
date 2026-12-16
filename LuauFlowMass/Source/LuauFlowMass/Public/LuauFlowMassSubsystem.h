// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#pragma once

#include "LuauFlowMassAccessRegistry.h"
#include "LuauFlowMassIntentExecutor.h"
#include "LuauFlowMassTypes.h"
#include "LuauFlowStepDriver.h"
#include "Subsystems/WorldSubsystem.h"
#include "luauflow/buffer.hpp"
#include "LuauFlowMassSubsystem.generated.h"

class ULuauFlowSubsystem;

class FLuauFlowMassDispatcher;
class FLuauFlowMassQueryProvider;
struct FMassProcessingPhaseManager;
struct FTickFunction;
class UMassEntitySubsystem;
enum class EMassProcessingPhase : uint8;

struct LUAUFLOWMASS_API FMassLogicalEntityBinding
{
    TSharedPtr<ILuauFlowMassIntentExecutor> CachedExecutor;
    FMassEntityHandle OptionalVisualEntity;
    FLuauFlowHandle LogicalHandle;
    uint16 HostEpoch = 0;
    bool bDespawnRequested = false;
};

UCLASS()
class LUAUFLOWMASS_API ULuauFlowMassSubsystem : public UWorldSubsystem
{
    GENERATED_BODY()

public:
    ULuauFlowMassSubsystem();
    ~ULuauFlowMassSubsystem() override;
    bool ShouldCreateSubsystem(UObject* Outer) const override;
    void Initialize(FSubsystemCollectionBase& Collection) override;
    void OnWorldEndPlay(UWorld& InWorld) override;
    void Deinitialize() override;
    static ULuauFlowMassSubsystem* Find(const UWorld* World, uint32 Key);
    uint32 GetRuntimeKey() const { return InstanceKey; }
private:
    friend class FLuauFlowMassInstanceIsolation;
    void ObserveRuntimes();
    void AttachInstance();
    void AddInstance(ULuauFlowSubsystem& RuntimeContext);
    void RemoveInstance(ULuauFlowSubsystem& RuntimeContext);
    UPROPERTY(Transient)
    TMap<uint32, TObjectPtr<ULuauFlowMassSubsystem>> Instances;
    uint32 InstanceKey = 0;
public:

    // Register executors and query access before the Mass processing graph is configured.
    bool RegisterExecutor(FName ExecutorId, TSharedPtr<ILuauFlowMassIntentExecutor> Executor);
    bool RegisterMassQueryFragment(const UScriptStruct& FragmentType, EMassFragmentAccessScope Scope);
    const FLuauFlowMassAccessRegistry& GetAccessRegistry() const { return AccessOwner ? AccessOwner->AccessRegistry : AccessRegistry; }
    // Stop and retire the old Mass graph before registering access for its replacement.
    bool UnfreezeFragmentAccessForRebuild();

    // Authoritative ExternalCommandOnly lifecycle. The visual entity can be independently attached or recycled.
    FLuauFlowHandle CreateLogicalEntity(const FString& ScriptModule, uint32 SpawnFlags, FName ExecutorId,
        uint32 Seed = 0);
    bool BindVisualEntity(FLuauFlowHandle Handle, FMassEntityHandle VisualEntity);
    bool UnbindVisualEntity(FLuauFlowHandle Handle, FMassEntityHandle VisualEntity);
    bool DestroyLogicalEntity(FLuauFlowHandle Handle, uint8 Reason);
    const FMassLogicalEntityBinding* FindBinding(FLuauFlowHandle Handle) const;

    // Prepare an unbound shell for an explicit handoff. A direct executor may use already declared access.
    TSharedPtr<ILuauFlowMassIntentExecutor> PrepareMigrationTarget(FMassEntityHandle Entity, FName ExecutorId,
        TSharedPtr<ILuauFlowMassIntentExecutor> DirectExecutor) const;
    // Commit host-side records after Runtime Rebind. Both operations require the migration tag.
    // Removing a binding preserves the native entity and leaves the migration tag on its shell.
    bool RemoveMigratedBinding(FLuauFlowHandle PreviousHandle, FMassEntityHandle Entity);
    bool InstallMigratedBinding(FLuauFlowHandle NewHandle, uint16 NewEpoch, FMassEntityHandle Entity,
        TSharedPtr<ILuauFlowMassIntentExecutor> Executor);

    // Acquire on the game thread. Give each concurrent producer an exclusive shard.
    lf::InboundStaging* GetInboundStaging() const;

    // The project owns the external clock and its tick. Install this prerequisite before ticking.
    static void AddPhasePrerequisite(FTickFunction& Tick, UObject& PhaseOwner,
        const FMassProcessingPhaseManager& PhaseManager, EMassProcessingPhase Phase);
    // Install before ticking. The phase tick must live as long as its owner.
    void AddDefaultWorldTickPrerequisite(UObject& PhaseOwner, const FMassProcessingPhaseManager& PhaseManager,
        EMassProcessingPhase Phase);
    bool ExecuteExternalBarrierFrame(const FLuauFlowStepDriverToken& Token, uint32 FrameIndex, double LogicDeltaTime);

private:
    friend class FLuauFlowMassDispatcher;
    friend class FLuauFlowMassQueryProvider;
    friend class UMassLuauFlowStepProcessor;
    friend class UMassLuauFlowSpawnObserver;
    friend class UMassLuauFlowDespawnObserver;

    class FPhaseDriver;
    void ConfigureRuntime(class FLuauFlowRuntimeBootContext& BootContext);
    bool SupportsStaging(const ILuauFlowMassIntentExecutor& Executor) const;
    void ClearBindings();
    void RegisterPendingPhaseDriver();
    bool bPhaseDriverPending = true;
    void BindExistingEntities();
    void BindObservedEntity(FMassEntityHandle Entity);
    void DrainPendingLifecycle();
    void PrepareFrame();
    void FinishFrame();
    bool BeforeDestroyEntity(FLuauFlowHandle Handle);
    void Unbind(FMassLogicalEntityBinding Binding);
    FLuauFlowHandle CreateBinding(const FString& ScriptModule, uint32 SpawnFlags, FName ExecutorId,
        FMassEntityHandle VisualEntity, uint32 Seed);
    bool Attach(FMassLogicalEntityBinding& Binding, FMassEntityHandle VisualEntity);
    FMassLogicalEntityBinding* FindBindingMutable(FLuauFlowHandle Handle);
    void ObserveSpawn(FMassEntityHandle Entity, FMassLuauFlowFragment& Fragment,
        const FMassLuauFlowConfigSharedFragment& Config);
    void ObserveDespawn(FMassEntityHandle Entity, FMassLuauFlowFragment& Fragment);
    FMassEntityManager* TryGetEntityManager() const;
    void RefreshPositionSnapshot(const FMassEntityManager& Manager);

    UPROPERTY(Transient)
    TObjectPtr<ULuauFlowSubsystem> Flow;
    UPROPERTY(Transient)
    TObjectPtr<UMassEntitySubsystem> Entities;

    TUniquePtr<FPhaseDriver> PhaseDriver;
    TUniquePtr<FLuauFlowMassDispatcher> Dispatcher;
    TUniquePtr<FLuauFlowMassQueryProvider> QueryProvider;
    UPROPERTY(Transient)
    TObjectPtr<ULuauFlowMassSubsystem> AccessOwner;
    FLuauFlowMassAccessRegistry AccessRegistry;
    TMap<FName, TSharedPtr<ILuauFlowMassIntentExecutor>> Executors;
    TMap<uint64, FMassLogicalEntityBinding> Bindings;
    TArray<FMassEntityHandle> PendingSpawns;
    TArray<FLuauFlowHandle> PendingDespawns;
    TMap<uint64, FVector> PositionSnapshot;
    FMassExecutionContext* PhaseContext = nullptr;
    FLuauFlowHandle ObservedDespawn;
    bool bInOutOfPhaseStep = false;
    // Observing a running instance does not install its Boot-only callbacks.
    bool bHostConfigured = false;
    bool bClearingBindings = false;
};
