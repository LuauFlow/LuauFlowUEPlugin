// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#include "LuauFlowComponent.h"

#include "Animation/AnimInstance.h"
#include "Animation/AnimMontage.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "LuauFlowActionSet.h"
#include "LuauFlowActorSubsystem.h"
#include "LuauFlowRuntimeModule.h"
#include "LuauFlowSubsystem.h"
#include "Net/UnrealNetwork.h"
#include "luauflow/generated/CoreRealtime.buffer.gen.hpp"

#include UE_INLINE_GENERATED_CPP_BY_NAME(LuauFlowComponent)

namespace
{
template <typename T>
lf::BufferStatus PostInbound(ULuauFlowSubsystem& Flow, FLuauFlowHandle Handle, const T& Payload, lf::ProducerKey Producer)
{
    return Flow.WriteInboundRaw(T::MessageId, Handle, &Payload, T::WireSize, Producer);
}

ULuauFlowActorSubsystem* GetActorSubsystem(const ULuauFlowComponent& Component)
{
    const UWorld* World = Component.GetWorld();
    return ULuauFlowActorSubsystem::Find(World, Component.GetBindingRuntimeKey());
}

ULuauFlowSubsystem* GetFlowSubsystem(const ULuauFlowComponent& Component)
{
    return ULuauFlowSubsystem::Find(Component.GetWorld(), Component.GetBindingRuntimeKey());
}
}

bool ULuauFlowComponent::ResolveOwnerBinding(const AActor* Actor, ULuauFlowComponent*& Out)
{
    Out = nullptr;
    if (!Actor) return true;
    TInlineComponentArray<ULuauFlowComponent*> Components;
    Actor->GetComponents(Components);
    ULuauFlowComponent* Configured = nullptr;
    bool bConflict = false;
    for (auto* Current : Components)
    {
        if (Current->GetHandle().IsValid())
        {
            if (Out) { Out = nullptr; return false; }
            Out = Current;
        }
        else if (!Configured) Configured = Current;
        else if (Configured->GetBindingRuntimeKey() != Current->GetBindingRuntimeKey()) bConflict = true;
    }
    if (Out) return true;
    if (bConflict) return false;
    Out = Configured;
    return true;
}

ULuauFlowComponent::ULuauFlowComponent()
{
    SetIsReplicatedByDefault(true);
}

void ULuauFlowComponent::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
    Super::GetLifetimeReplicatedProps(OutLifetimeProps);
    DOREPLIFETIME(ULuauFlowComponent, bEnableSyncedStatePresentation);
    DOREPLIFETIME_CONDITION_NOTIFY(ULuauFlowComponent, SyncedState, COND_None, REPNOTIFY_Always);
    DOREPLIFETIME_CONDITION(ULuauFlowComponent, ReplicatedLookAtActor, COND_Custom);
}

void ULuauFlowComponent::PreReplication(IRepChangedPropertyTracker& ChangedPropertyTracker)
{
    Super::PreReplication(ChangedPropertyTracker);
    DOREPLIFETIME_ACTIVE_OVERRIDE(ULuauFlowComponent, SyncedState, bEnableSyncedStatePresentation);
    DOREPLIFETIME_ACTIVE_OVERRIDE(ULuauFlowComponent, ReplicatedLookAtActor, bEnableSyncedStatePresentation);
}

void ULuauFlowComponent::BeginPlay()
{
    Super::BeginPlay();
    if (bEnableSyncedStatePresentation)
    {
        PresentationMesh = GetOwner() ? GetOwner()->FindComponentByClass<USkeletalMeshComponent>() : nullptr;
    }

    const ULuauFlowSubsystem* Flow = GetFlowSubsystem(*this);
    if (!Flow || !Flow->ShouldRunVM())
    {
        // Initial replication may arrive before the mesh has initialized its animation instance.
        if (bEnableSyncedStatePresentation && bHasAppliedInitialRep && LastAppliedActionId != 0 && !PlayingMontage.IsValid())
        {
            PlayReplicatedAction(LastAppliedActionId);
        }
        return;
    }
    if (Flow->GetEntitySpawnPolicy() == ELuauFlowEntitySpawnPolicy::HostLifecycleAuto &&
        bAutoRegisterOnBeginPlay && !Handle.IsValid())
    {
        RebindToNewEntity();
    }
}

void ULuauFlowComponent::EndPlay(EEndPlayReason::Type EndPlayReason)
{
    UnbindEntity();
    Super::EndPlay(EndPlayReason);
}

void ULuauFlowComponent::OnComponentDestroyed(bool bDestroyingHierarchy)
{
    if (Handle.IsValid())
    {
        UnbindEntity();
    }
    Super::OnComponentDestroyed(bDestroyingHierarchy);
}

void ULuauFlowComponent::BindIntentExecutor(TSharedPtr<ILuauFlowActorIntentExecutor> InExecutor)
{
    check(IsInGameThread());
    if (!Handle.IsValid())
    {
        BoundExecutor = MoveTemp(InExecutor);
    }
}

FLuauFlowHandle ULuauFlowComponent::RebindToNewEntity(uint32 Seed)
{
    ULuauFlowActorSubsystem* Actors = GetActorSubsystem(*this);
    return Actors ? Actors->BindComponentToNewEntity(*this, Seed) : FLuauFlowHandle{};
}

bool ULuauFlowComponent::AttachToLogicalEntity(FLuauFlowHandle LogicalHandle)
{
    ULuauFlowActorSubsystem* Actors = GetActorSubsystem(*this);
    return Actors && Actors->AttachVisualComponent(LogicalHandle, *this);
}

void ULuauFlowComponent::UnbindEntity(uint8 Reason)
{
    check(IsInGameThread());
    ULuauFlowActorSubsystem* Actors = GetActorSubsystem(*this);
    const ULuauFlowSubsystem* Flow = GetFlowSubsystem(*this);
    if (!Handle.IsValid() || bDetachedForMigration || !Actors || !Flow)
    {
        ClearBinding();
    }
    else if (Flow->GetEntitySpawnPolicy() == ELuauFlowEntitySpawnPolicy::ExternalCommandOnly)
    {
        if (!Actors->DetachVisualComponent(Handle, *this))
        {
            ClearBinding();
        }
    }
    else
    {
        Actors->DestroyLogicalEntity(Handle, Reason);
    }
}

void ULuauFlowComponent::ResetForPoolReuse()
{
    UnbindEntity();
    if (!Handle.IsValid())
    {
        bDetachedForMigration = false;
        PresentationMesh.Reset();
    }
}

void ULuauFlowComponent::ClearBinding()
{
    Handle = {};
    HostEpoch = 0;
    BoundExecutor.Reset();
    SyncedState = {};
    ReplicatedLookAtActor.Reset();
    NotifyBecameIrrelevant();
}

ULuauFlowSubsystem* ULuauFlowComponent::GetEventRuntime() const
{
    check(IsInGameThread());
    ULuauFlowSubsystem* Flow = GetFlowSubsystem(*this);
    return Flow && Flow->GetVMState() == ELuauFlowVMState::Running && Handle.IsValid() ? Flow : nullptr;
}

lf::BufferStatus ULuauFlowComponent::PostSignal(FName SignalName, int32 Param, AActor* Other, lf::ProducerKey Producer)
{
    ULuauFlowSubsystem* Flow = GetEventRuntime();
    if (!Flow)
    {
        return lf::BufferStatus::Busy;
    }
    const lf::NameId Name = SignalName.IsNone() ? 0 : Flow->InternName(SignalName.ToString());
    if (Name == 0)
    {
        return lf::BufferStatus::InvalidArgument;
    }
    const ULuauFlowActorSubsystem* Actors = GetActorSubsystem(*this);
    const lf::Handle OtherHandle = Actors ? LuauFlow::FromUE(Actors->ResolveHandleForActor(Other)) : lf::Handle{};
    return PostInbound(*Flow, Handle, lf::gen::Core::Signal{Name, Param, OtherHandle}, Producer);
}

lf::BufferStatus ULuauFlowComponent::PostPerceived(AActor* Other, uint8 Sense, bool bGained, lf::ProducerKey Producer)
{
    if (ULuauFlowSubsystem* Flow = GetEventRuntime())
    {
        const ULuauFlowActorSubsystem* Actors = GetActorSubsystem(*this);
        const lf::Handle OtherHandle = Actors ? LuauFlow::FromUE(Actors->ResolveHandleForActor(Other)) : lf::Handle{};
        return PostInbound(*Flow, Handle, lf::gen::Core::Perceived{OtherHandle, Sense, static_cast<uint8>(bGained)}, Producer);
    }
    return lf::BufferStatus::Busy;
}

lf::BufferStatus ULuauFlowComponent::PostDamaged(AActor* Instigator, float Amount, FName DamageType,
    lf::ProducerKey Producer)
{
    if (ULuauFlowSubsystem* Flow = GetEventRuntime())
    {
        const ULuauFlowActorSubsystem* Actors = GetActorSubsystem(*this);
        const lf::Handle Source = Actors ? LuauFlow::FromUE(Actors->ResolveHandleForActor(Instigator)) : lf::Handle{};
        const lf::NameId Type = DamageType.IsNone() ? 0 : Flow->InternName(DamageType.ToString());
        return PostInbound(*Flow, Handle, lf::gen::CoreRealtime::Damaged{Source, Amount, Type}, Producer);
    }
    return lf::BufferStatus::Busy;
}

lf::BufferStatus ULuauFlowComponent::PostInputCommand(FName Command, const FVector& Axis, bool bPressed,
    lf::ProducerKey Producer)
{
    ULuauFlowSubsystem* Flow = GetEventRuntime();
    if (!Flow)
    {
        return lf::BufferStatus::Busy;
    }
    const lf::NameId Name = Command.IsNone() ? 0 : Flow->InternName(Command.ToString());
    if (Name == 0)
    {
        return lf::BufferStatus::InvalidArgument;
    }
    return PostInbound(*Flow, Handle,
        lf::gen::CoreRealtime::InputCommand{Name, LuauFlow::FromUE(Axis), static_cast<uint8>(bPressed)}, Producer);
}

lf::BufferStatus ULuauFlowComponent::SubmitActionDone(const FLuauFlowActionTicket& Ticket,
    lf::gen::Core::ActionResult Result)
{
    check(IsInGameThread());
    ULuauFlowSubsystem* Flow = GetFlowSubsystem(*this);
    return Flow ? Flow->SubmitActionDone(Ticket, Result) : lf::BufferStatus::Busy;
}

bool ULuauFlowComponent::CanCommitMigrationTarget() const
{
    const ULuauFlowActorSubsystem* Actors = GetActorSubsystem(*this);
    return Actors && Actors->bHostConfigured && !Handle.IsValid() && BoundExecutor && IsRegistered() && !IsBeingDestroyed() &&
        IsValid(GetOwner()) && !GetOwner()->IsActorBeingDestroyed() &&
        ULuauFlowActorSubsystem::CanOwnComponent(*this, GetBindingRuntimeKey());
}

bool ULuauFlowComponent::PrepareForMigrationTarget(FLuauFlowHandle IncomingHandle)
{
    check(IsInGameThread());
    ULuauFlowActorSubsystem* Actors = GetActorSubsystem(*this);
    const uint64 EntityId = IncomingHandle.GetEntityId();
    const auto CanReceive = [this, Actors, EntityId]
    {
        const AActor* Owner = GetOwner();
        return IsValid(this) && IsRegistered() && !IsBeingDestroyed() && IsValid(Owner) &&
            !Owner->IsActorBeingDestroyed() && !Handle.IsValid() && Actors && Actors->bHostConfigured && !Actors->bClearingRecords &&
            Actors->CanOwnComponent(*this, Actors->GetRuntimeKey()) &&
            Actors->GetWorld() == GetWorld() && Actors->FlowSubsystem &&
            Actors->FlowSubsystem->GetVMState() == ELuauFlowVMState::Running &&
            !Actors->Entities.Contains(EntityId) &&
            !Actors->FlowSubsystem->IsDestroyPending(EntityId);
    };
    if (!IncomingHandle.IsValid() || !CanReceive())
    {
        return false;
    }

    auto Executor = Actors->ResolveExecutor(*this);
    if (!Executor || !CanReceive())
    {
        return false;
    }
    BoundExecutor = MoveTemp(Executor);
    return true;
}

bool ULuauFlowComponent::GetMigrationSourceHandle(FLuauFlowHandle& OutHandle, uint16& OutHostEpoch) const
{
    check(IsInGameThread());
    OutHandle = {};
    OutHostEpoch = 0;
    const ULuauFlowActorSubsystem* Actors = GetActorSubsystem(*this);
    const FLuauFlowActorEntityRecord* Record = Actors && !Actors->bClearingRecords &&
            Actors->CanOwnComponent(*this, Actors->GetRuntimeKey()) && GetEventRuntime()
        ? Actors->FindLiveRecord(Handle) : nullptr;
    if (!Record || Record->VisualComponent.Get() != this || Record->HostEpoch != HostEpoch)
    {
        return false;
    }
    OutHandle = Record->Handle;
    OutHostEpoch = Record->HostEpoch;
    return true;
}

void ULuauFlowComponent::BindMigratedHandle(FLuauFlowHandle ExistingHandle, uint16 NewHostEpoch,
    const FLuauFlowSyncedState* OptionalState)
{
    check(IsInGameThread());
    ULuauFlowActorSubsystem* Actors = GetActorSubsystem(*this);
    if (Actors && Actors->RegisterMigratedComponent(ExistingHandle, NewHostEpoch, *this, OptionalState))
    {
        return;
    }
    if (ULuauFlowSubsystem* Flow = GetFlowSubsystem(*this))
    {
        const auto Resolved = LuauFlow::ResolveHandle(*Flow, ExistingHandle.GetEntityId());
        if (Resolved.Handle.Raw == ExistingHandle.Raw && Resolved.HostEpoch == NewHostEpoch)
        {
            Flow->FaultRuntime(TEXT("Could not install migrated Actor binding"));
        }
    }
}

void ULuauFlowComponent::DetachForMigration(FLuauFlowHandle& OutHandle, bool& bOutHasState,
    FLuauFlowSyncedState& OutState)
{
    check(IsInGameThread());
    OutHandle = Handle;
    bOutHasState = Handle.IsValid() && bEnableSyncedStatePresentation;
    OutState = bOutHasState ? SyncedState : FLuauFlowSyncedState{};
    bDetachedForMigration = true;
    if (ULuauFlowActorSubsystem* Actors = GetActorSubsystem(*this))
    {
        Actors->DetachMigratingComponent(Handle, *this);
    }
    ClearBinding();
}

lf::gen::Core::MigrationHandoffPolicy ULuauFlowComponent::QueryMigrationHandoffPolicy(uint32 ActiveToken) const
{
    check(IsInGameThread());
    const auto Executor = BoundExecutor;
    return Executor && Handle.IsValid() && ActiveToken != 0
        ? Executor->GetMigrationHandoffPolicy(Handle, const_cast<ULuauFlowComponent*>(this), ActiveToken)
        : lf::gen::Core::MigrationHandoffPolicy::Cancel;
}

bool ULuauFlowComponent::CanAcceptContinuedTicket(uint32 ActiveToken) const
{
    check(IsInGameThread());
    const auto Executor = BoundExecutor;
    return Executor && Executor->CanAcceptContinuedTicket(ActiveToken);
}

void ULuauFlowComponent::CancelActiveForMigration(uint32 ActiveToken)
{
    check(IsInGameThread());
    if (const auto Executor = BoundExecutor; Executor && Handle.IsValid() && ActiveToken != 0)
    {
        Executor->CancelAction(Handle, this, ActiveToken);
    }
}

void ULuauFlowComponent::NotifyMigrationTicketIssued(const FLuauFlowActionTicket& NewTicket)
{
    check(IsInGameThread());
    const ULuauFlowSubsystem* Flow = GetEventRuntime();
    if (const auto Executor = BoundExecutor; Executor && Flow && NewTicket.GetToken() != 0 &&
        NewTicket.GetRuntimeId() == Flow->GetRuntimeId() && NewTicket.GetHandle() == Handle &&
        NewTicket.GetStartEpoch() == HostEpoch)
    {
        Executor->NotifyMigrationTicketIssued(this, NewTicket);
    }
}

void ULuauFlowComponent::OnRep_SyncedState()
{
    ApplyReplicatedSyncedState(SyncedState);
}

void ULuauFlowComponent::OnRep_EnableSyncedStatePresentation()
{
    if (bEnableSyncedStatePresentation)
    {
        ApplyReplicatedSyncedState(SyncedState);
    }
    else
    {
        NotifyBecameIrrelevant();
    }
}

void ULuauFlowComponent::ApplyReplicatedSyncedState(const FLuauFlowSyncedState& NewState)
{
    check(IsInGameThread());
    SyncedState = NewState;
    if (!bEnableSyncedStatePresentation)
    {
        return;
    }

    const uint8 ActionId = SyncedState.ActionId;
    const uint8 Counter = SyncedState.ActionCounter;
    if (!bHasAppliedInitialRep)
    {
        bHasAppliedInitialRep = true;
        LastAppliedActionId = ActionId;
        LastAppliedActionCounter = Counter;
        if (ActionId != 0)
        {
            PlayReplicatedAction(ActionId);
        }
    }
    else if (ActionId == 0)
    {
        if (LastAppliedActionId != 0)
        {
            StopReplicatedAction();
        }
        LastAppliedActionId = 0;
        LastAppliedActionCounter = Counter;
    }
    else if (ActionId != LastAppliedActionId || Counter != LastAppliedActionCounter)
    {
        LastAppliedActionId = ActionId;
        LastAppliedActionCounter = Counter;
        PlayReplicatedAction(ActionId);
    }
}

void ULuauFlowComponent::NotifyBecameIrrelevant()
{
    check(IsInGameThread());
    if (LastAppliedActionId != 0)
    {
        StopReplicatedAction();
    }
    bHasAppliedInitialRep = false;
    LastAppliedActionId = 0;
    LastAppliedActionCounter = 0;
}

void ULuauFlowComponent::PlayReplicatedAction(uint8 ActionId)
{
    StopReplicatedAction();
    UAnimMontage* Montage = ActionSet ? ActionSet->FindMontage(ActionId) : nullptr;
    if (!Montage)
    {
        UE_LOG(LogLuauFlow, Verbose, TEXT("LuauFlowActor has no local montage for action %u on %s"), ActionId, *GetName());
        return;
    }

    if (!PresentationMesh.IsValid())
    {
        PresentationMesh = GetOwner() ? GetOwner()->FindComponentByClass<USkeletalMeshComponent>() : nullptr;
    }
    USkeletalMeshComponent* Mesh = PresentationMesh.Get();
    UAnimInstance* AnimInstance = Mesh ? Mesh->GetAnimInstance() : nullptr;
    if (AnimInstance && AnimInstance->Montage_Play(Montage, ActionSet->PlayRate,
            EMontagePlayReturnType::MontageLength, 0.0f, false) > 0.0f)
    {
        PlayingAnimInstance = AnimInstance;
        PlayingMontage = Montage;
    }
}

void ULuauFlowComponent::StopReplicatedAction()
{
    if (UAnimInstance* AnimInstance = PlayingAnimInstance.Get())
    {
        if (UAnimMontage* Montage = PlayingMontage.Get())
        {
            AnimInstance->Montage_Stop(ActionSet ? ActionSet->BlendOutTime : 0.15f, Montage);
        }
    }
    PlayingAnimInstance.Reset();
    PlayingMontage.Reset();
}
