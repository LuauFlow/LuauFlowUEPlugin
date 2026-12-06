// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#include "LuauFlowMassActorBridgeSubsystem.h"

#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "LuauFlowMassSubsystem.h"
#include "LuauFlowMigrationTarget.h"
#include "LuauFlowSubsystem.h"
#include "LuauFlowUEConvert.h"
#include "MassEntityManager.h"
#include "MassEntitySubsystem.h"
#include "Misc/ScopeExit.h"
#include "Templates/UnrealTemplate.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(LuauFlowMassActorBridgeSubsystem)

namespace
{
using FBridgeHandoffPolicy = lf::gen::Core::MigrationHandoffPolicy;

FMassEntityManager* BridgeEntityManager(UWorld& World)
{
    UMassEntitySubsystem* Entities = World.GetSubsystem<UMassEntitySubsystem>();
    if (!Entities || !Entities->GetInitializationState().bInitializeCalled)
    {
        return nullptr;
    }
    FMassEntityManager& Manager = Entities->GetMutableEntityManager();
    return Manager.IsProcessing() ? nullptr : &Manager;
}

const FMassLogicalEntityBinding* FindBridgeSourceBinding(const ULuauFlowSubsystem& Flow,
    const ULuauFlowMassSubsystem& Mass, const FMassEntityManager& Manager, FMassEntityHandle Entity)
{
    if (!Manager.IsEntityActive(Entity) || Manager.DoesEntityHaveElement<FMassLuauFlowMigratingTag>(Entity) ||
        !Manager.DoesEntityHaveElement<FMassLuauFlowTag>(Entity))
    {
        return nullptr;
    }
    const auto* Fragment = Manager.GetFragmentDataPtr<FMassLuauFlowFragment>(Entity);
    if (!Fragment || Fragment->Handle.GetHostType() != ELuauFlowHostType::Mass ||
        (Fragment->Flags & FMassLuauFlowFragment::PendingDespawn))
    {
        return nullptr;
    }
    const auto Resolved = LuauFlow::ResolveHandle(Flow, Fragment->Handle.GetEntityId());
    const FMassLogicalEntityBinding* Binding = Mass.FindBinding(Fragment->Handle);
    return Binding && Binding->CachedExecutor && !Binding->bDespawnRequested &&
        Binding->OptionalVisualEntity == Entity && Resolved.Handle.Raw == Fragment->Handle.Raw &&
        Fragment->HostEpoch == Resolved.HostEpoch && Binding->HostEpoch == Resolved.HostEpoch
        ? Binding : nullptr;
}

ILuauFlowMigrationTarget* FindBridgeActorTarget(UWorld& World, AActor* Actor)
{
    return IsValid(Actor) && Actor->GetWorld() == &World && !Actor->IsActorBeingDestroyed()
        ? Actor->FindComponentByInterface<ILuauFlowMigrationTarget>() : nullptr;
}

bool HasUnfinishedAction(const ULuauFlowSubsystem& Flow, FLuauFlowHandle Handle, uint16 Epoch)
{
    const lf::Runtime* Runtime = Flow.GetRuntime();
    const lf::Handle NativeHandle = LuauFlow::FromUE(Handle);
    const auto* Slot = Runtime ? Runtime->GetHandleRegistry().FindInFlight(NativeHandle) : nullptr;
    return Slot && Slot->ActiveHandle == NativeHandle && Slot->ActiveEpoch == Epoch && !Slot->bCompleted;
}
}

bool ULuauFlowMassActorBridgeSubsystem::DoesSupportWorldType(EWorldType::Type WorldType) const
{
    return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

bool ULuauFlowMassActorBridgeSubsystem::MigrateMassToActor(FMassEntityHandle MassEntity, AActor* TargetActor,
    const FLuauFlowSyncedState* OptionalState, FLuauFlowMigrationResult& OutResult)
{
    return MigrateMassToActorInternal(MassEntity, [TargetActor] { return TargetActor; }, false, OptionalState, OutResult);
}

bool ULuauFlowMassActorBridgeSubsystem::MigrateMassToActor(FMassEntityHandle MassEntity,
    TFunctionRef<AActor*()> SpawnTargetActor, const FLuauFlowSyncedState* OptionalState,
    FLuauFlowMigrationResult& OutResult)
{
    return MigrateMassToActorInternal(MassEntity, SpawnTargetActor, true, OptionalState, OutResult);
}

bool ULuauFlowMassActorBridgeSubsystem::MigrateMassToActorInternal(FMassEntityHandle MassEntity,
    TFunctionRef<AActor*()> ResolveTargetActor, bool bOwnsTargetUntilCommit,
    const FLuauFlowSyncedState* OptionalState, FLuauFlowMigrationResult& OutResult)
{
    TOptional<FLuauFlowSyncedState> Snapshot;
    if (OptionalState)
    {
        Snapshot = *OptionalState;
    }
    OutResult = {};
    if (!IsInGameThread() || bMigrating || !GetWorld())
    {
        return false;
    }
    TGuardValue<bool> MigrationGuard(bMigrating, true);

    UWorld& World = *GetWorld();
    auto* Flow = World.GetSubsystem<ULuauFlowSubsystem>();
    auto* Mass = World.GetSubsystem<ULuauFlowMassSubsystem>();
    auto* Manager = BridgeEntityManager(World);
    const auto* Binding = Flow && Mass && Manager && Flow->GetVMState() == ELuauFlowVMState::Running
        ? FindBridgeSourceBinding(*Flow, *Mass, *Manager, MassEntity) : nullptr;
    if (!Binding)
    {
        return false;
    }
    const FLuauFlowHandle PreviousHandle = Binding->LogicalHandle;
    const uint16 PreviousEpoch = Binding->HostEpoch;
    const uint64 RuntimeId = Flow->GetRuntime()->GetRuntimeId();

    const TWeakObjectPtr<AActor> TargetActor = ResolveTargetActor();
    bool bRebound = false;
    ON_SCOPE_EXIT
    {
        if (!bRebound && bOwnsTargetUntilCommit)
        {
            if (AActor* Actor = TargetActor.Get(); Actor && Actor->GetWorld() == &World)
            {
                Actor->Destroy();
            }
        }
    };
    ILuauFlowMigrationTarget* Target = FindBridgeActorTarget(World, TargetActor.Get());
    if (!Target || !Target->PrepareForMigrationTarget(PreviousHandle) ||
        FindBridgeActorTarget(World, TargetActor.Get()) != Target)
    {
        return false;
    }

    Manager = BridgeEntityManager(World);
    const lf::Runtime* Runtime = Flow->GetRuntime();
    Binding = Manager && Runtime && Runtime->GetRuntimeId() == RuntimeId
        ? FindBridgeSourceBinding(*Flow, *Mass, *Manager, MassEntity) : nullptr;
    if (!Binding || Binding->LogicalHandle != PreviousHandle || Binding->HostEpoch != PreviousEpoch ||
        !Flow->DrainStagingForMigration())
    {
        return false;
    }
    const auto Executor = Binding->CachedExecutor;
    const uint32 Token = Flow->GetActiveActionToken(PreviousHandle);
    const auto Policy = Token != 0 ? Executor->GetMigrationHandoffPolicy(*Manager, PreviousHandle, MassEntity, Token)
                                   : FBridgeHandoffPolicy::Cancel;
    if (Policy > FBridgeHandoffPolicy::Reemit ||
        (Token != 0 && Policy == FBridgeHandoffPolicy::ContinueExisting && !Target->CanAcceptContinuedTicket(Token)))
    {
        return false;
    }
    const bool bCancelOldAction = Token != 0 && Policy != FBridgeHandoffPolicy::ContinueExisting &&
        HasUnfinishedAction(*Flow, PreviousHandle, PreviousEpoch);

    // Commit before stopping the old task. Its ticket may still be needed if Rebind fails.
    FLuauFlowMigrationResult Result;
    bRebound = Flow->Rebind(PreviousHandle, ELuauFlowHostType::Actor, 0, Policy, Result.NewHandle, Result.NewEpoch,
        Result.NewTicket, Result.bIssuedNewTicket);
    if (!bRebound)
    {
        return false;
    }

    Manager->AddTagToEntity(MassEntity, FMassLuauFlowMigratingTag::StaticStruct());
    if (bCancelOldAction)
    {
        FLuauFlowMassDispatchContext Context{*Manager, Manager->Defer(), nullptr, *Mass, *Flow};
        Executor->CancelAction(Context, PreviousHandle, MassEntity, Token);
    }

    if (!Mass->RemoveMigratedBinding(PreviousHandle, MassEntity) ||
        FindBridgeActorTarget(World, TargetActor.Get()) != Target)
    {
        Flow->FaultRuntime(TEXT("Mass-to-Actor migration host binding failed after Rebind"));
        return false;
    }
    Target->BindMigratedHandle(Result.NewHandle, Result.NewEpoch, Snapshot.IsSet() ? &Snapshot.GetValue() : nullptr);
    if (Flow->GetVMState() != ELuauFlowVMState::Running)
    {
        return false;
    }
    if (Result.bIssuedNewTicket)
    {
        Target->NotifyMigrationTicketIssued(Result.NewTicket);
    }
    if (Snapshot.IsSet())
    {
        Result.bHasPreviousState = true;
        Result.PreviousState = Snapshot.GetValue();
    }
    OutResult = Result;
    return true;
}

bool ULuauFlowMassActorBridgeSubsystem::MigrateActorToMass(AActor* SourceActor, FMassEntityHandle TargetMassEntity,
    FName TargetExecutorId, TSharedPtr<ILuauFlowMassIntentExecutor> OptionalDirectExecutor,
    const FLuauFlowSyncedState* OptionalState, FLuauFlowMigrationResult& OutResult)
{
    TOptional<FLuauFlowSyncedState> Snapshot;
    if (OptionalState)
    {
        Snapshot = *OptionalState;
    }
    OutResult = {};
    if (!IsInGameThread() || bMigrating || !GetWorld())
    {
        return false;
    }
    TGuardValue<bool> MigrationGuard(bMigrating, true);

    UWorld& World = *GetWorld();
    auto* Flow = World.GetSubsystem<ULuauFlowSubsystem>();
    auto* Mass = World.GetSubsystem<ULuauFlowMassSubsystem>();
    auto* Manager = BridgeEntityManager(World);
    const TWeakObjectPtr<AActor> WeakSourceActor = SourceActor;
    auto* Source = FindBridgeActorTarget(World, WeakSourceActor.Get());
    FLuauFlowHandle PreviousHandle;
    uint16 PreviousEpoch = 0;
    if (!Flow || !Mass || !Manager || Flow->GetVMState() != ELuauFlowVMState::Running ||
        !Source || !Source->GetMigrationSourceHandle(PreviousHandle, PreviousEpoch) ||
        PreviousHandle.GetHostType() != ELuauFlowHostType::Actor)
    {
        return false;
    }
    const uint64 RuntimeId = Flow->GetRuntime()->GetRuntimeId();
    const auto Executor = Mass->PrepareMigrationTarget(TargetMassEntity, TargetExecutorId, MoveTemp(OptionalDirectExecutor));
    FLuauFlowHandle CurrentHandle;
    uint16 CurrentEpoch = 0;
    Manager = BridgeEntityManager(World);
    const lf::Runtime* Runtime = Flow->GetRuntime();
    if (!Executor || !Manager || !Runtime || Runtime->GetRuntimeId() != RuntimeId ||
        FindBridgeActorTarget(World, WeakSourceActor.Get()) != Source ||
        !Source->GetMigrationSourceHandle(CurrentHandle, CurrentEpoch) || CurrentHandle != PreviousHandle ||
        CurrentEpoch != PreviousEpoch)
    {
        return false;
    }

    // A direct executor's access declaration runs during preparation. Check the shell again before committing.
    const auto* TargetFragment = Manager->IsEntityActive(TargetMassEntity)
        ? Manager->GetFragmentDataPtr<FMassLuauFlowFragment>(TargetMassEntity) : nullptr;
    constexpr uint8 BusyFlags = FMassLuauFlowFragment::Spawned | FMassLuauFlowFragment::PendingDespawn;
    const auto Resolved = LuauFlow::ResolveHandle(*Flow, PreviousHandle.GetEntityId());
    const FLuauFlowHandle ExpectedMassHandle = LuauFlow::ToUE(Resolved.Handle.WithHostType(lf::HostType::Mass));
    if (!TargetFragment || TargetFragment->Handle.IsValid() || (TargetFragment->Flags & BusyFlags) != 0 ||
        !Manager->DoesEntityHaveElement<FMassLuauFlowTag>(TargetMassEntity) ||
        Resolved.Handle.Raw != PreviousHandle.Raw || Resolved.HostEpoch != PreviousEpoch ||
        Mass->FindBinding(ExpectedMassHandle) || !Flow->DrainStagingForMigration())
    {
        return false;
    }
    const uint32 Token = Flow->GetActiveActionToken(PreviousHandle);
    const auto Policy = Token != 0 ? Source->QueryMigrationHandoffPolicy(Token) : FBridgeHandoffPolicy::Cancel;
    if (Policy > FBridgeHandoffPolicy::Reemit ||
        (Token != 0 && Policy == FBridgeHandoffPolicy::ContinueExisting && !Executor->CanAcceptContinuedTicket(Token)))
    {
        return false;
    }
    const bool bCancelOldAction = Token != 0 && Policy != FBridgeHandoffPolicy::ContinueExisting &&
        HasUnfinishedAction(*Flow, PreviousHandle, PreviousEpoch);

    FLuauFlowMigrationResult Result;
    if (!Flow->Rebind(PreviousHandle, ELuauFlowHostType::Mass, TargetMassEntity.AsNumber(), Policy, Result.NewHandle,
        Result.NewEpoch, Result.NewTicket, Result.bIssuedNewTicket))
    {
        return false;
    }

    Manager->AddTagToEntity(TargetMassEntity, FMassLuauFlowMigratingTag::StaticStruct());
    if (bCancelOldAction)
    {
        Source->CancelActiveForMigration(Token);
    }
    if (FindBridgeActorTarget(World, WeakSourceActor.Get()) != Source)
    {
        Flow->FaultRuntime(TEXT("Source Actor became unavailable during migration"));
        return false;
    }
    if (!Mass->InstallMigratedBinding(Result.NewHandle, Result.NewEpoch, TargetMassEntity, Executor))
    {
        Flow->FaultRuntime(TEXT("Actor-to-Mass migration host binding failed after Rebind"));
        return false;
    }
    FLuauFlowHandle DetachedHandle;
    Source->DetachForMigration(DetachedHandle, Result.bHasPreviousState, Result.PreviousState);
    if (DetachedHandle != PreviousHandle)
    {
        Flow->FaultRuntime(TEXT("Actor-to-Mass migration detached an unexpected source handle"));
        return false;
    }
    Manager->RemoveTagFromEntity(TargetMassEntity, FMassLuauFlowMigratingTag::StaticStruct());
    if (Result.bIssuedNewTicket)
    {
        Executor->OnMigrationTicketIssued(*Manager, TargetMassEntity, Result.NewTicket);
    }
    if (!Result.bHasPreviousState && Snapshot.IsSet())
    {
        Result.bHasPreviousState = true;
        Result.PreviousState = Snapshot.GetValue();
    }
    OutResult = Result;
    return true;
}
