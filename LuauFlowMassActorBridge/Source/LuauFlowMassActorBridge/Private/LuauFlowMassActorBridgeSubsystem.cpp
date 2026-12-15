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

#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#endif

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

template<typename TTarget>
bool CanHandoff(FBridgeHandoffPolicy Policy, uint32 Token, bool bHostAction, TTarget& Target)
{
    return Policy <= FBridgeHandoffPolicy::Reemit && (!bHostAction ||
        Policy != FBridgeHandoffPolicy::ContinueExisting || Target.CanAcceptContinuedTicket(Token));
}

bool NeedsCancellation(const lf::InFlightActionSlot* Slot, uint32 Token)
{
    // Rebind drains staging again after the project policy callback. A completion
    // arriving between the two drains takes precedence over Cancel and Reemit.
    return Slot && Slot->ActiveToken == Token && !Slot->bCompleted && !Slot->bCancelledByScript;
}

bool ShouldCancelAfterRebind(const ULuauFlowSubsystem& Flow, FLuauFlowHandle Handle, uint32 Token)
{
    const lf::Runtime* Runtime = Flow.GetRuntime();
    return Runtime && NeedsCancellation(Runtime->GetHandleRegistry().FindInFlight(LuauFlow::FromUE(Handle)), Token);
}

bool HasHostActionToContinue(const ULuauFlowSubsystem& Flow, FLuauFlowHandle Handle)
{
    const lf::Runtime* Runtime = Flow.GetRuntime();
    return Runtime && Runtime->HasHostActionToContinue(LuauFlow::FromUE(Handle));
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
    auto* Manager = BridgeEntityManager(World);
    const auto* SourceFragment = Manager && Manager->IsEntityActive(MassEntity)
        ? Manager->GetFragmentDataPtr<FMassLuauFlowFragment>(MassEntity) : nullptr;
    if (!SourceFragment) return false;
    const uint32 RuntimeKey = SourceFragment->RuntimeKey;
    auto* Flow = ULuauFlowSubsystem::Find(&World, RuntimeKey);
    auto* Mass = ULuauFlowMassSubsystem::Find(&World, RuntimeKey);
    if (!Flow || SourceFragment->RuntimeId != Flow->GetRuntimeId()) return false;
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
    if (!Target || Target->GetMigrationRuntimeKey() != RuntimeKey || !Target->PrepareForMigrationTarget(PreviousHandle) ||
        FindBridgeActorTarget(World, TargetActor.Get()) != Target || Target->GetMigrationRuntimeKey() != RuntimeKey)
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
    const bool bHostAction = Token != 0 && HasHostActionToContinue(*Flow, PreviousHandle);
    if (!CanHandoff(Policy, Token, bHostAction, *Target) ||
        FindBridgeActorTarget(World, TargetActor.Get()) != Target || Target->GetMigrationRuntimeKey() != RuntimeKey ||
        !Target->CanCommitMigrationTarget() || Flow->GetRuntimeId() != RuntimeId ||
        BridgeEntityManager(World) != Manager || FindBridgeSourceBinding(*Flow, *Mass, *Manager, MassEntity) != Binding ||
        Binding->LogicalHandle != PreviousHandle || Binding->HostEpoch != PreviousEpoch)
    {
        return false;
    }
    const bool bCancelOldAction = bHostAction && Policy != FBridgeHandoffPolicy::ContinueExisting;

    // Commit before stopping the old task. Its ticket may still be needed if Rebind fails.
    // Project cancellation and ticket handoff callbacks may request teardown synchronously.
    // The old generation owns both sides until the last binding operation returns.
    const auto CommitFence = Flow->OnCheckHostIdle.AddLambda([](bool& bIdle) { bIdle = false; });
    ON_SCOPE_EXIT { Flow->OnCheckHostIdle.Remove(CommitFence); };
    FLuauFlowMigrationResult Result;
    bRebound = Flow->Rebind(PreviousHandle, ELuauFlowHostType::Actor, 0, Policy, Result.NewHandle, Result.NewEpoch,
        Result.NewTicket, Result.bIssuedNewTicket);
    if (!bRebound)
    {
        return false;
    }

    Manager->AddTagToEntity(MassEntity, FMassLuauFlowMigratingTag::StaticStruct());
    if (bCancelOldAction && ShouldCancelAfterRebind(*Flow, Result.NewHandle, Token))
    {
        FLuauFlowMassDispatchContext Context{*Manager, Manager->Defer(), nullptr, *Mass, *Flow};
        Executor->CancelAction(Context, PreviousHandle, MassEntity, Token);
    }

    if (Flow->GetRuntimeId() != RuntimeId || Flow->GetVMState() != ELuauFlowVMState::Running) return false;
    if (!Mass->RemoveMigratedBinding(PreviousHandle, MassEntity) ||
        FindBridgeActorTarget(World, TargetActor.Get()) != Target || Target->GetMigrationRuntimeKey() != RuntimeKey)
    {
        Flow->FaultRuntime(TEXT("Mass-to-Actor migration host binding failed after Rebind"));
        return false;
    }
    Target->BindMigratedHandle(Result.NewHandle, Result.NewEpoch, Snapshot.IsSet() ? &Snapshot.GetValue() : nullptr);
    FLuauFlowHandle Installed;
    uint16 InstalledEpoch = 0;
    if (Flow->GetVMState() != ELuauFlowVMState::Running || Flow->GetRuntimeId() != RuntimeId ||
        FindBridgeActorTarget(World, TargetActor.Get()) != Target || Target->GetMigrationRuntimeKey() != RuntimeKey ||
        !Target->GetMigrationSourceHandle(Installed, InstalledEpoch) || Installed != Result.NewHandle ||
        InstalledEpoch != Result.NewEpoch)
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
    auto* Manager = BridgeEntityManager(World);
    const TWeakObjectPtr<AActor> WeakSourceActor = SourceActor;
    auto* Source = FindBridgeActorTarget(World, WeakSourceActor.Get());
    if (!Source || !Manager || !Manager->IsEntityActive(TargetMassEntity)) return false;
    const uint32 RuntimeKey = Source->GetMigrationRuntimeKey();
    const auto* Config = Manager->GetConstSharedFragmentDataPtr<FMassLuauFlowConfigSharedFragment>(TargetMassEntity);
    if ((Config ? Config->RuntimeKey : 0u) != RuntimeKey) return false;
    auto* Flow = ULuauFlowSubsystem::Find(&World, RuntimeKey);
    auto* Mass = ULuauFlowMassSubsystem::Find(&World, RuntimeKey);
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
    const bool bHostAction = Token != 0 && HasHostActionToContinue(*Flow, PreviousHandle);
    if (!CanHandoff(Policy, Token, bHostAction, *Executor) || Flow->GetRuntimeId() != RuntimeId ||
        FindBridgeActorTarget(World, WeakSourceActor.Get()) != Source || Source->GetMigrationRuntimeKey() != RuntimeKey ||
        !Source->GetMigrationSourceHandle(CurrentHandle, CurrentEpoch) || CurrentHandle != PreviousHandle ||
        CurrentEpoch != PreviousEpoch || BridgeEntityManager(World) != Manager || !Manager->IsEntityActive(TargetMassEntity))
        return false;
    const auto* CurrentConfig = Manager->GetConstSharedFragmentDataPtr<FMassLuauFlowConfigSharedFragment>(TargetMassEntity);
    if ((CurrentConfig ? CurrentConfig->RuntimeKey : 0u) != RuntimeKey)
    {
        return false;
    }
    const bool bCancelOldAction = bHostAction && Policy != FBridgeHandoffPolicy::ContinueExisting;

    // Project cancellation and ticket handoff callbacks may request teardown synchronously.
    // The old generation owns both sides until the last binding operation returns.
    const auto CommitFence = Flow->OnCheckHostIdle.AddLambda([](bool& bIdle) { bIdle = false; });
    ON_SCOPE_EXIT { Flow->OnCheckHostIdle.Remove(CommitFence); };
    FLuauFlowMigrationResult Result;
    if (!Flow->Rebind(PreviousHandle, ELuauFlowHostType::Mass, TargetMassEntity.AsNumber(), Policy, Result.NewHandle,
        Result.NewEpoch, Result.NewTicket, Result.bIssuedNewTicket))
    {
        return false;
    }

    Manager->AddTagToEntity(TargetMassEntity, FMassLuauFlowMigratingTag::StaticStruct());
    if (bCancelOldAction && ShouldCancelAfterRebind(*Flow, Result.NewHandle, Token))
    {
        Source->CancelActiveForMigration(Token);
    }
    if (Flow->GetRuntimeId() != RuntimeId || Flow->GetVMState() != ELuauFlowVMState::Running) return false;
    if (FindBridgeActorTarget(World, WeakSourceActor.Get()) != Source || Source->GetMigrationRuntimeKey() != RuntimeKey)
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

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuauFlowCompletedHandoff, "LuauFlow.Mass.BridgeCompletedHandoff",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FLuauFlowCompletedHandoff::RunTest(const FString&)
{
    struct FRejectingTarget
    {
        int32 Calls = 0;
        bool CanAcceptContinuedTicket(uint32) { ++Calls; return false; }
    } Target;
    constexpr auto Continue = FBridgeHandoffPolicy::ContinueExisting;
    TestTrue(TEXT("Pending receipt needs no host ticket"), CanHandoff(Continue, 7, false, Target));
    TestTrue(TEXT("Reemit needs no host ticket"), CanHandoff(FBridgeHandoffPolicy::Reemit, 7, true, Target));
    TestEqual(TEXT("No capability query without a transfer"), Target.Calls, 0);
    TestFalse(TEXT("Unfinished transfer still requires acceptance"), CanHandoff(Continue, 7, true, Target));
    TestEqual(TEXT("Exactly one query"), Target.Calls, 1);
    lf::InFlightActionSlot Slot;
    Slot.ActiveToken = 7;
    TestTrue(TEXT("Cancel an unfinished old task"), NeedsCancellation(&Slot, 7));
    Slot.bCompleted = true;
    TestFalse(TEXT("Late staging completion wins"), NeedsCancellation(&Slot, 7));
    return true;
}
#endif
