// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#include "LuauFlowMassStandardExecutor.h"

#include "Engine/World.h"
#include "LuauFlowMassStandardTypes.h"
#include "LuauFlowMassStandardProcessors.h"
#include "LuauFlowMassSubsystem.h"
#include "LuauFlowRuntimeModule.h"
#include "LuauFlowSubsystem.h"
#include "Mass/EntityFragments.h"
#include "MassCommandBuffer.h"
#include "MassEntityView.h"
#include "MassMovementFragments.h"
#include "MassNavigationFragments.h"
#include "luauflow/generated/CorePresentation.buffer.gen.hpp"
#include "luauflow/generated/CoreRealtime.buffer.gen.hpp"

uint32 FLuauFlowMassStandardMoveExecutor::GetRequiredStagingShards() const
{
    return UMassLuauFlowGatherProcessor::FirstReceiptShard + UMassLuauFlowGatherProcessor::ReceiptShardCount;
}

namespace
{
namespace Core = lf::gen::Core;
namespace Presentation = lf::gen::CorePresentation;
namespace Realtime = lf::gen::CoreRealtime;

bool HasHostCompletion(const ULuauFlowSubsystem& Flow)
{
    return Flow.GetCompletionAuthority() == ELuauFlowCompletionAuthority::HostExecutor;
}

void SetMovementAction(FMassMoveTargetFragment& Target, EMassMovementAction Action, const UWorld& World)
{
    if (World.IsNetMode(NM_Client))
    {
        // A project running a VM on clients can still drive its local visual shell.
        const uint16 ActionId = static_cast<uint16>(Target.GetCurrentActionID() + 1);
        Target.CreateReplicatedAction(Action, ActionId, World.GetTimeSeconds(), World.GetTimeSeconds());
    }
    else
    {
        Target.CreateNewAction(Action, World);
    }
}

void StopMovement(const FMassEntityView& Entity, const UWorld& World)
{
    if (auto* Target = Entity.GetFragmentDataPtr<FMassMoveTargetFragment>())
    {
        SetMovementAction(*Target, EMassMovementAction::Stand, World);
        Target->Center = Entity.GetFragmentData<FTransformFragment>().GetTransform().GetLocation();
        Target->DistanceToGoal = 0.0f;
        Target->EntityDistanceToGoal = 0.0f;
        Target->DesiredSpeed.Set(0.0f);
        Entity.GetFragmentData<FMassDesiredMovementFragment>().DesiredVelocity = FVector::ZeroVector;
        Entity.GetFragmentData<FMassVelocityFragment>().Value = FVector::ZeroVector;
    }
}

bool StartMovement(const FMassEntityView& Entity, const UWorld& World, const FVector& Goal,
    float AcceptRadius, uint8 SpeedMode, uint32 Token, const FLuauFlowActionTicket* Ticket)
{
    auto* Move = Entity.GetFragmentDataPtr<FMassLuauFlowStandardMoveFragment>();
    if (!Move || !Entity.HasTag<FMassLuauFlowStandardMoveTag>() || Goal.ContainsNaN() || !FMath::IsFinite(AcceptRadius))
    {
        return false;
    }

    const auto& Params = Entity.GetConstSharedFragmentData<FMassMovementParameters>();
    const auto& Settings = Entity.GetConstSharedFragmentData<FMassLuauFlowStandardMoveSettings>();
    const float Speed = Settings.SpeedByMode.IsValidIndex(SpeedMode) ? Settings.SpeedByMode[SpeedMode] : Params.DefaultDesiredSpeed;
    auto& Target = Entity.GetFragmentData<FMassMoveTargetFragment>();
    const FVector Delta = Goal - Entity.GetFragmentData<FTransformFragment>().GetTransform().GetLocation();
    const double Distance = Delta.Size();
    const float Radius = FMath::Max(AcceptRadius, 0.0f);
    if (!FMath::IsFinite(Speed) || !FMath::IsFinite(Distance) || Distance > MAX_flt)
    {
        return false;
    }
    const FMassInt16Real DesiredSpeed(FMath::Clamp(Speed, 0.0f, static_cast<float>(MAX_int16)));
    if (DesiredSpeed.Get() == 0.0f && Distance > Radius)
    {
        return false;
    }

    SetMovementAction(Target, EMassMovementAction::Move, World);
    Target.Center = Goal;
    Target.Forward = Delta.GetSafeNormal();
    Target.SlackRadius = Radius;
    Target.DistanceToGoal = static_cast<float>(Distance);
    Target.EntityDistanceToGoal = FMassMoveTargetFragment::UnsetDistance;
    Target.DesiredSpeed = DesiredSpeed;
    Target.IntentAtGoal = EMassMovementAction::Stand;
    Move->ActiveMoveTicket = Ticket ? *Ticket : FLuauFlowActionTicket{};
    Move->ActiveMoveToken = Token;
    return true;
}

uint8 ResolveActionId(const ULuauFlowMassActionTable& Table, const ULuauFlowSubsystem& Flow, lf::NameId NameId)
{
    if (!Table.ActionCatalog || !Flow.GetRuntime())
    {
        return 0;
    }

    const std::string_view Name = Flow.GetRuntime()->GetNameTable().GetName(NameId);
    for (const FLuauFlowActionCatalogEntry& Entry : Table.ActionCatalog->Entries)
    {
        const FTCHARToUTF8 ActionName(*Entry.ActionName, Entry.ActionName.Len());
        if (Name == std::string_view(ActionName.Get(), ActionName.Length()))
        {
            return Entry.ActionId;
        }
    }
    return 0;
}

bool ExecutePresentation(const FMassEntityView& Entity, ULuauFlowSubsystem& Flow, const UWorld& World,
    const lf::MessageView& Message, const FLuauFlowActionTicket* Ticket)
{
    auto* State = Entity.GetFragmentDataPtr<FMassLuauFlowSyncedStateFragment>();
    if (!State || !Entity.HasTag<FMassLuauFlowPresentationTag>())
    {
        return false;
    }

    if (const auto Synced = Message.ReadAs<Presentation::SetSyncedState>())
    {
        lf::Handle LookAt;
        Message.ReadField(offsetof(Presentation::SetSyncedState, LookAt), LookAt);
        FLuauFlowSyncedState Latest;
        Latest.StateFlags = static_cast<uint32>(Synced->StateFlags);
        Latest.Stance = Synced->Stance;
        Latest.ActionId = Synced->ActionId;
        Latest.ActionCounter = Synced->ActionCounter;
        Latest.LookAt = LuauFlow::ToUE(LuauFlow::ResolveHandle(Flow, LookAt.GetEntityId()).Handle);
        State->ApplyState(Latest, static_cast<float>(World.GetTimeSeconds()));
        return true;
    }

    const auto Play = Message.ReadAs<Presentation::PlayAction>();
    if (!Play)
    {
        return false;
    }
    const auto& Settings = Entity.GetConstSharedFragmentData<FMassLuauFlowPresentationSettings>();
    const ULuauFlowMassActionTable* Table = Settings.ActionTable;
    const uint8 ActionId = Table ? ResolveActionId(*Table, Flow, Play->Action) : 0;
    const FLuauFlowMassActionTableEntry* Entry = Table ? Table->FindAction(ActionId) : nullptr;
    if (!Entry || !FMath::IsFinite(Entry->Duration) || Entry->Duration < 0.0f)
    {
        UE_LOG(LogLuauFlow, Warning, TEXT("LuauFlow Mass has no valid VAT action for NameId %u"), static_cast<uint32>(Play->Action));
        return !HasHostCompletion(Flow);
    }

    auto& Action = Entity.GetFragmentData<FMassLuauFlowActionStateFragment>();
    Action.CurrentActionId = ActionId;
    Action.PlayRate = FMath::Max(static_cast<float>(Play->PlayRateMilli) / 1000.0f, 0.001f);
    Action.ActionRemainingTime = Entry->Duration / Action.PlayRate;
    Action.ActiveActionTicket = Ticket ? *Ticket : FLuauFlowActionTicket{};
    Action.ActiveActionToken = Play->Token;
    return true;
}
}

FName FLuauFlowMassStandardMoveExecutor::GetExecutorId()
{
    static const FName Id(TEXT("LuauFlowMassStandard"));
    return Id;
}

void FLuauFlowMassStandardMoveExecutor::RegisterFragmentAccess(FLuauFlowMassAccessRegistry& Registry) const
{
    for (const UScriptStruct* Fragment : {
        FMassLuauFlowStandardMoveFragment::StaticStruct(), FMassMoveTargetFragment::StaticStruct(),
        FMassVelocityFragment::StaticStruct(), FMassDesiredMovementFragment::StaticStruct(),
        FMassLuauFlowSyncedStateFragment::StaticStruct(), FMassLuauFlowActionStateFragment::StaticStruct(),
        FMassLuauFlowFragment::StaticStruct()})
    {
        Registry.Register({Fragment, EMassFragmentAccess::ReadWrite, EMassFragmentAccessScope::Direct});
    }
    Registry.Register({FTransformFragment::StaticStruct(), EMassFragmentAccess::ReadOnly, EMassFragmentAccessScope::Direct});
    Registry.Register({FTransformFragment::StaticStruct(), EMassFragmentAccess::ReadOnly, EMassFragmentAccessScope::Indirect});
}

bool FLuauFlowMassStandardMoveExecutor::SupportsIntent(uint16 MessageId) const
{
    return MessageId == Realtime::Id::MoveTo || MessageId == Realtime::Id::MoveToEntity ||
        MessageId == Realtime::Id::StopMove || MessageId == Presentation::Id::SetSyncedState ||
        MessageId == Presentation::Id::PlayAction;
}

bool FLuauFlowMassStandardMoveExecutor::ExecuteIntent(FLuauFlowMassDispatchContext& Context,
    FLuauFlowHandle, FMassEntityHandle VisualEntity, const lf::MessageView& Message, const FLuauFlowActionTicket* Ticket)
{
    if (!Context.EntityManager.IsEntityActive(VisualEntity))
    {
        const bool bPresentationIntent = Message.MessageId == Presentation::Id::SetSyncedState ||
            Message.MessageId == Presentation::Id::PlayAction;
        if (bPresentationIntent && !HasHostCompletion(Context.Runtime))
        {
            UE_LOG(LogLuauFlow, Verbose, TEXT("Skipping LuauFlow Mass presentation intent 0x%04x without an active local visual entity"),
                static_cast<uint32>(Message.MessageId));
            return true;
        }
        return false;
    }
    const FMassEntityView Entity(Context.EntityManager, VisualEntity);
    const auto* Binding = Entity.GetFragmentDataPtr<FMassLuauFlowFragment>();
    const UWorld* World = Context.EntityManager.GetWorld();
    if (!Binding || !World || (Binding->Flags & FMassLuauFlowFragment::PendingDespawn) != 0)
    {
        return false;
    }

    const FLuauFlowActionTicket* HostTicket = HasHostCompletion(Context.Runtime) ? Ticket : nullptr;
    if (HostTicket)
    {
        // A project executor may delegate here without forwarding the staging requirement.
        const auto* Staging = Context.Runtime.GetInboundStaging();
        if (!Staging || Staging->GetShardCount() < GetRequiredStagingShards()) return false;
    }
    if (const auto Move = Message.ReadAs<Realtime::MoveTo>())
    {
        lf::Vec3f Goal;
        Message.ReadField(offsetof(Realtime::MoveTo, Goal), Goal);
        return StartMovement(Entity, *World, LuauFlow::ToUE(Goal), Move->AcceptRadius, Move->SpeedMode, Move->Token, HostTicket);
    }

    if (const auto Move = Message.ReadAs<Realtime::MoveToEntity>())
    {
        lf::Handle Goal;
        Message.ReadField(offsetof(Realtime::MoveToEntity, GoalEntity), Goal);
        const auto Resolved = LuauFlow::ResolveHandle(Context.Runtime, Goal.GetEntityId());
        const auto* Target = Context.Bindings.FindBinding(LuauFlow::ToUE(Resolved.Handle));
        if (!Target || Target->bDespawnRequested || !Context.EntityManager.IsEntityActive(Target->OptionalVisualEntity))
        {
            return false;
        }
        const auto* Transform = Context.EntityManager.GetFragmentDataPtr<FTransformFragment>(Target->OptionalVisualEntity);
        return Transform && StartMovement(Entity, *World, Transform->GetTransform().GetLocation(),
            Move->AcceptRadius, Move->SpeedMode, Move->Token, HostTicket);
    }

    if (Message.ReadAs<Realtime::StopMove>())
    {
        auto* Move = Entity.GetFragmentDataPtr<FMassLuauFlowStandardMoveFragment>();
        if (!Move || !Entity.HasTag<FMassLuauFlowStandardMoveTag>())
        {
            return false;
        }
        if (Move->ActiveMoveToken != 0 && Move->ActiveMoveTicket.GetToken() == Move->ActiveMoveToken &&
            HasHostCompletion(Context.Runtime))
        {
            Context.Runtime.SubmitActionDone(Move->ActiveMoveTicket, Core::ActionResult::Cancelled);
        }
        *Move = {};
        StopMovement(Entity, *World);
        return true;
    }

    return ExecutePresentation(Entity, Context.Runtime, *World, Message, HostTicket);
}

void FLuauFlowMassStandardMoveExecutor::CancelAction(FLuauFlowMassDispatchContext& Context,
    FLuauFlowHandle, FMassEntityHandle VisualEntity, uint32 Token)
{
    if (Token == 0 || !Context.EntityManager.IsEntityActive(VisualEntity))
    {
        return;
    }

    const FMassEntityView Entity(Context.EntityManager, VisualEntity);
    if (auto* Move = Entity.GetFragmentDataPtr<FMassLuauFlowStandardMoveFragment>(); Move && Move->ActiveMoveToken == Token)
    {
        *Move = {};
        StopMovement(Entity, *Context.EntityManager.GetWorld());
    }
    if (auto* Action = Entity.GetFragmentDataPtr<FMassLuauFlowActionStateFragment>(); Action && Action->ActiveActionToken == Token)
    {
        *Action = {};
    }
}

void FLuauFlowMassStandardMoveExecutor::OnEntityUnbinding(FMassEntityManager& Manager, FLuauFlowHandle,
    FMassEntityHandle VisualEntity)
{
    if (!Manager.IsEntityActive(VisualEntity))
    {
        return;
    }
    const FMassEntityView Entity(Manager, VisualEntity);
    if (auto* Move = Entity.GetFragmentDataPtr<FMassLuauFlowStandardMoveFragment>())
    {
        *Move = {};
        if (const UWorld* World = Manager.GetWorld())
        {
            StopMovement(Entity, *World);
        }
    }
    if (auto* Action = Entity.GetFragmentDataPtr<FMassLuauFlowActionStateFragment>())
    {
        *Action = {};
        Entity.GetFragmentData<FMassLuauFlowSyncedStateFragment>() = {};
    }
}

void FLuauFlowMassStandardMoveExecutor::HandleRequestDespawn(FLuauFlowMassDispatchContext& Context,
    FLuauFlowHandle, FMassEntityHandle VisualEntity, uint8)
{
    if (!Context.EntityManager.IsEntityActive(VisualEntity))
    {
        return;
    }

    const FMassEntityView Entity(Context.EntityManager, VisualEntity);
    auto& Binding = Entity.GetFragmentData<FMassLuauFlowFragment>();
    if ((Binding.Flags & FMassLuauFlowFragment::PendingDespawn) == 0)
    {
        Binding.Flags |= FMassLuauFlowFragment::PendingDespawn;
        if (Entity.HasTag<FMassLuauFlowStandardMoveTag>())
        {
            StopMovement(Entity, *Context.EntityManager.GetWorld());
        }
        Context.CommandBuffer.DestroyEntity(VisualEntity);
    }
}
