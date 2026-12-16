// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#pragma once

#include "LuauFlowActorInterfaces.h"
#include "Subsystems/WorldSubsystem.h"
#include "LuauFlowActorSubsystem.generated.h"

class AActor;
class FLuauFlowActorDispatcher;
class FLuauFlowRuntimeBootContext;
class ULuauFlowSubsystem;

DECLARE_MULTICAST_DELEGATE_TwoParams(FOnLuauFlowActorCancelAction, FLuauFlowHandle, uint32);

struct FLuauFlowActorEntityRecord
{
    FLuauFlowHandle Handle;
    uint16 HostEpoch = 0;
    TSharedPtr<ILuauFlowActorIntentExecutor> Executor;
    TWeakObjectPtr<ULuauFlowComponent> VisualComponent;
    bool bUnbinding = false;
    bool bHasSyncedState = false;
    FLuauFlowSyncedState LastSyncedState;
    TWeakObjectPtr<AActor> LastLookAtActor;
};

UCLASS()
class LUAUFLOWACTOR_API ULuauFlowActorSubsystem : public UWorldSubsystem
{
    GENERATED_BODY()

public:
    ULuauFlowActorSubsystem();
    ~ULuauFlowActorSubsystem() override;
    bool ShouldCreateSubsystem(UObject* Outer) const override;
    void Initialize(FSubsystemCollectionBase& Collection) override;
    void Deinitialize() override;
    ULuauFlowActorSubsystem* EnsureInstance(ULuauFlowSubsystem& RuntimeContext);
    static ULuauFlowActorSubsystem* Find(const UWorld* World, uint32 Key);
    uint32 GetRuntimeKey() const { return InstanceKey; }
private:
    friend class FLuauFlowActorInstanceIsolation;
    void ObserveRuntimes();
    void AttachInstance();
    static bool CanOwnComponent(const ULuauFlowComponent& Component, uint32 Key);
    void AddInstance(ULuauFlowSubsystem& RuntimeContext);
    void RemoveInstance(ULuauFlowSubsystem& RuntimeContext);
    UPROPERTY(Transient)
    TMap<uint32, TObjectPtr<ULuauFlowActorSubsystem>> Instances;
    uint32 InstanceKey = 0;
public:

    bool RegisterExecutorFactory(FName ExecutorId, FLuauFlowActorExecutorFactory Factory);

    // Register before Boot. Metadata is copied here. Callback code and user data must outlive the registration.
    bool RegisterQueryProvider(ILuauFlowQueryProvider* Provider);

    FLuauFlowHandle BindComponentToNewEntity(ULuauFlowComponent& Component, uint32 Seed = 0);
    FLuauFlowHandle CreateLogicalEntity(const FString& ScriptModule, uint32 SpawnFlags,
        TSharedPtr<ILuauFlowActorIntentExecutor> Executor = nullptr, uint32 Seed = 0);
    bool AttachVisualComponent(FLuauFlowHandle Handle, ULuauFlowComponent& Component);
    bool DetachVisualComponent(FLuauFlowHandle Handle, ULuauFlowComponent& Component);
    bool DestroyLogicalEntity(FLuauFlowHandle Handle, uint8 Reason);

    AActor* ResolveActorByEntityId(uint64 EntityId) const;
    ULuauFlowComponent* ResolveComponentByEntityId(uint64 EntityId) const;
    FLuauFlowHandle ResolveHandleForActor(const AActor* Actor) const;
    lf::gen::Core::MigrationHandoffPolicy GetMigrationHandoffPolicy(FLuauFlowHandle Handle, uint32 ActiveToken) const;

    // Broadcast synchronously in Outbound dispatch order, including for entities without an Actor executor.
    FOnLuauFlowActorCancelAction OnCancelActionDelegate;

private:
    friend class FLuauFlowActorDispatcher;
    friend class ULuauFlowComponent;
    class FActorQueryProvider;
    class FRegisteredQueryProvider;

    void ConfigureRuntime(FLuauFlowRuntimeBootContext& BootContext);
    bool BeforeDestroyEntity(FLuauFlowHandle Handle);
    void ClearRecords();
    FLuauFlowHandle CreateEntityRecord(const FString& ScriptModule, uint32 SpawnFlags,
        TSharedPtr<ILuauFlowActorIntentExecutor> Executor, uint32 Seed);
    TSharedPtr<ILuauFlowActorIntentExecutor> ResolveExecutor(ULuauFlowComponent& Component) const;
    const FLuauFlowActorEntityRecord* FindLiveRecord(FLuauFlowHandle Handle) const;
    bool RegisterMigratedComponent(FLuauFlowHandle Handle, uint16 Epoch, ULuauFlowComponent& Component,
        const FLuauFlowSyncedState* OptionalState);
    void DetachMigratingComponent(FLuauFlowHandle Handle, const ULuauFlowComponent& Component);
    void UpdateSyncedState(FLuauFlowActorEntityRecord& Record, const FLuauFlowSyncedState& State);
    void RemoveLookAtObserver(const FLuauFlowActorEntityRecord& Record);
    void RefreshLookAtReferences(uint64 TargetId);

    TMap<uint64, FLuauFlowActorEntityRecord> Entities;
    TMultiMap<uint64, uint64> LookAtObservers;
    TMap<FName, FLuauFlowActorExecutorFactory> ExecutorFactories;
    TArray<TUniquePtr<FRegisteredQueryProvider>> QueryProviders;
    TUniquePtr<FLuauFlowActorDispatcher> Dispatcher;
    UPROPERTY(Transient)
    TObjectPtr<ULuauFlowSubsystem> FlowSubsystem;
    FDelegateHandle ConfigureRuntimeHandle;
    FDelegateHandle UnavailableHandle;
    // Set only by this adapter's successful Boot callback for the active generation.
    bool bHostConfigured = false;
    bool bClearingRecords = false;
};
