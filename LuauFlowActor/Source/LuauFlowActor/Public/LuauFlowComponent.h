// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#pragma once

#include "Components/ActorComponent.h"
#include "LuauFlowActorInterfaces.h"
#include "LuauFlowMigrationTarget.h"
#include "luauflow/buffer.hpp"
#include "LuauFlowComponent.generated.h"

class UAnimInstance;
class UAnimMontage;
class USkeletalMeshComponent;
class ULuauFlowActionSet;
class ULuauFlowSubsystem;

UCLASS(ClassGroup = (LuauFlow), meta = (BlueprintSpawnableComponent))
class LUAUFLOWACTOR_API ULuauFlowComponent : public UActorComponent, public ILuauFlowMigrationTarget
{
    GENERATED_BODY()

public:
    ULuauFlowComponent();
    // Prefer the unique live binding. Unbound siblings cannot override an active host.
    static bool ResolveOwnerBinding(const AActor* Actor, ULuauFlowComponent*& Out);

    UPROPERTY(EditAnywhere, Category = "LuauFlow")
    uint32 RuntimeKey = 0;
    uint32 GetBindingRuntimeKey() const { return Handle.IsValid() ? BoundRuntimeKey : RuntimeKey; }
    uint32 GetMigrationRuntimeKey() const override { return GetBindingRuntimeKey(); }

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "LuauFlow")
    FString ScriptModule;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "LuauFlow")
    FName ExecutorId;

    UPROPERTY(EditAnywhere, Category = "LuauFlow")
    uint32 DefaultSpawnFlags = 0;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "LuauFlow")
    bool bAutoRegisterOnBeginPlay = true;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, ReplicatedUsing = OnRep_EnableSyncedStatePresentation,
        Category = "LuauFlow|Presentation")
    bool bEnableSyncedStatePresentation = false;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "LuauFlow|Presentation")
    TObjectPtr<ULuauFlowActionSet> ActionSet;

    UPROPERTY(ReplicatedUsing = OnRep_SyncedState)
    FLuauFlowSyncedState SyncedState;

    UPROPERTY(Replicated)
    TWeakObjectPtr<AActor> ReplicatedLookAtActor;

    void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;
    void PreReplication(IRepChangedPropertyTracker& ChangedPropertyTracker) override;

    FLuauFlowHandle GetHandle() const { return Handle; }
    uint16 GetHostEpoch() const { return HostEpoch; }

    // Set an executor on an unbound component. Factories are consulted when there is no explicit executor.
    void BindIntentExecutor(TSharedPtr<ILuauFlowActorIntentExecutor> InExecutor);
    FLuauFlowHandle RebindToNewEntity(uint32 Seed = 0);
    bool AttachToLogicalEntity(FLuauFlowHandle LogicalHandle);
    void UnbindEntity(uint8 Reason = 0);
    void ResetForPoolReuse();

    // In deterministic execution, intern event names during script load and supply a producer key.
    lf::BufferStatus PostSignal(FName SignalName, int32 Param = 0, AActor* Other = nullptr, lf::ProducerKey Producer = {});
    lf::BufferStatus PostPerceived(AActor* Other, uint8 Sense, bool bGained, lf::ProducerKey Producer = {});
    lf::BufferStatus PostDamaged(AActor* Instigator, float Amount, FName DamageType, lf::ProducerKey Producer = {});
    lf::BufferStatus PostInputCommand(FName Command, const FVector& Axis, bool bPressed, lf::ProducerKey Producer = {});
    lf::BufferStatus SubmitActionDone(const FLuauFlowActionTicket& Ticket, lf::gen::Core::ActionResult Result);

    void ApplyReplicatedSyncedState(const FLuauFlowSyncedState& NewState);
    // Call when a project retains the visual shell across a relevancy loss.
    void NotifyBecameIrrelevant();

    bool CanCommitMigrationTarget() const override;
    bool PrepareForMigrationTarget(FLuauFlowHandle IncomingHandle) override;
    bool GetMigrationSourceHandle(FLuauFlowHandle& OutHandle, uint16& OutHostEpoch) const override;
    void BindMigratedHandle(FLuauFlowHandle ExistingHandle, uint16 NewHostEpoch,
        const FLuauFlowSyncedState* OptionalState) override;
    void DetachForMigration(FLuauFlowHandle& OutHandle, bool& bOutHasState,
        FLuauFlowSyncedState& OutState) override;
    lf::gen::Core::MigrationHandoffPolicy QueryMigrationHandoffPolicy(uint32 ActiveToken) const override;
    bool CanAcceptContinuedTicket(uint32 ActiveToken) const override;
    void CancelActiveForMigration(uint32 ActiveToken) override;
    void NotifyMigrationTicketIssued(const FLuauFlowActionTicket& NewTicket) override;

protected:
    void BeginPlay() override;
    void EndPlay(EEndPlayReason::Type EndPlayReason) override;
    void OnComponentDestroyed(bool bDestroyingHierarchy) override;
    virtual void PlayReplicatedAction(uint8 ActionId);
    virtual void StopReplicatedAction();

private:
    friend class ULuauFlowActorSubsystem;

    UFUNCTION()
    void OnRep_SyncedState();

    UFUNCTION()
    void OnRep_EnableSyncedStatePresentation();

    ULuauFlowSubsystem* GetEventRuntime() const;
    void ClearBinding();

    FLuauFlowHandle Handle;
    uint16 HostEpoch = 0;
    TSharedPtr<ILuauFlowActorIntentExecutor> BoundExecutor;
    uint32 BoundRuntimeKey = 0;
    bool bDetachedForMigration = false;
    bool bHasAppliedInitialRep = false;
    uint8 LastAppliedActionId = 0;
    uint8 LastAppliedActionCounter = 0;
    TWeakObjectPtr<USkeletalMeshComponent> PresentationMesh;
    TWeakObjectPtr<UAnimInstance> PlayingAnimInstance;
    TWeakObjectPtr<UAnimMontage> PlayingMontage;
};
