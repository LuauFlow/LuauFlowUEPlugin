// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#include "LuauFlowEditorVisLog.h"

#if ENABLE_VISUAL_LOG && !UE_BUILD_SHIPPING

#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "HAL/IConsoleManager.h"
#include "LuauFlowMigrationTarget.h"
#include "LuauFlowDispatcher.h"
#include "LuauFlowSubsystem.h"
#include "UObject/UObjectIterator.h"
#include "VisualLogger/VisualLogger.h"
#include "luauflow/generated/CoreDeterminism.buffer.gen.hpp"
#include "luauflow/generated/CorePresentation.buffer.gen.hpp"
#include "luauflow/generated/CoreRealtime.buffer.gen.hpp"

DEFINE_LOG_CATEGORY_STATIC(LogLuauFlowVis, Log, All);

namespace
{
TAutoConsoleVariable<FString> FilterEntity(TEXT("luauflow.vislog.FilterEntity"), TEXT(""),
    TEXT("Comma-separated LuauFlow entity IDs. Empty records regular Actor and virtual entities."));

FString DisplayName(const ULuauFlowSubsystem& Subsystem, lf::NameId Id)
{
    FString Name = Subsystem.ResolveName(Id);
    if (Name.IsEmpty())
    {
        return Id == 0 ? TEXT("-") : FString::Printf(TEXT("#%u"), Id);
    }
    return Name;
}

template <typename Visitor>
void VisitMessages(lf::BufferSlice Frame, Visitor&& Visit)
{
    if (!Frame.Data || Frame.Size < sizeof(lf::FrameHeader))
    {
        return;
    }
    const auto Header = lf::ReadUnaligned<lf::FrameHeader>(Frame.Data);
    SIZE_T Offset = sizeof(Header);
    for (uint32 Index = 0; Index < Header.MessageCount; ++Index)
    {
        if (Frame.Size - Offset < sizeof(lf::MessageHeader))
        {
            return;
        }
        const auto Message = lf::ReadUnaligned<lf::MessageHeader>(Frame.Data + Offset);
        Offset += sizeof(Message);
        if (Frame.Size - Offset < Message.PayloadSize)
        {
            return;
        }
        Visit(lf::MessageView{Message.MessageId, Message.PayloadSize, Message.GetTarget(), Frame.Data + Offset});
        Offset += Message.PayloadSize;
    }
}

TMap<uint64, AActor*> FindBoundActors(UWorld& World, ULuauFlowSubsystem& Flow)
{
    TMap<uint64, AActor*> Actors;
    for (TActorIterator<AActor> It(&World); It; ++It)
    {
        const auto Add = [&](const UObject* Object)
        {
            if (const auto* Binding = Cast<ILuauFlowMigrationTarget>(Object))
            {
                FLuauFlowHandle Handle;
                uint16 Epoch = 0;
                if (Binding->GetMigrationRuntimeKey() == Flow.GetRuntimeKey() &&
                    Binding->GetMigrationSourceHandle(Handle, Epoch) && Flow.GetRuntime())
                {
                    const auto Current = LuauFlow::ResolveHandle(Flow, Handle.GetEntityId());
                    if (Current.Handle.Raw != Handle.Raw || Current.HostEpoch != Epoch) return;
                    Actors.Add(Handle.GetEntityId(), *It);
                }
            }
        };
        Add(*It);
        for (const UActorComponent* Component : TInlineComponentArray<UActorComponent*>(*It))
        {
            Add(Component);
        }
    }
    return Actors;
}

void AddSnapshot(FVisualLogEntry& Entry, const ULuauFlowSubsystem& Subsystem,
    const FLuauFlowEntityDebugSnapshot& State, uint32 Frame)
{
    FVisualLogStatusCategory& Status = Entry.Status.Emplace_GetRef(FString::Printf(TEXT("LuauFlow Entity %llu"), State.EntityId));
    Status.Add(TEXT("Frame"), LexToString(Frame));
    Status.Add(TEXT("HFSM"), DisplayName(Subsystem, State.ActivePath));
    Status.Add(TEXT("HostEpoch"), LexToString(State.HostEpoch));
    Status.Add(TEXT("ActionToken"), LexToString(State.ActionToken));
    if (State.bFaulted)
    {
        Status.Add(TEXT("Faulted"), State.Error);
    }
    if (State.Presentation.IsSet())
    {
        const FLuauFlowSyncedState& Synced = State.Presentation.GetValue();
        FVisualLogStatusCategory& Presentation = Status.Children.Emplace_GetRef(TEXT("CorePresentation"));
        Presentation.Add(TEXT("StateFlags"), FString::Printf(TEXT("0x%08x"), Synced.StateFlags));
        Presentation.Add(TEXT("Stance"), LexToString(Synced.Stance));
        Presentation.Add(TEXT("ActionId"), LexToString(Synced.ActionId));
        Presentation.Add(TEXT("ActionCounter"), LexToString(Synced.ActionCounter));
        Presentation.Add(TEXT("LookAt"), LexToString(Synced.LookAt.GetEntityId()));
    }
}
}

void FLuauFlowEditorVisLog::Start()
{
    WorldInitialized = FWorldDelegates::OnPostWorldInitialization.AddRaw(this, &FLuauFlowEditorVisLog::OnWorldInitialized);
    WorldCleanup = FWorldDelegates::OnWorldCleanup.AddRaw(this, &FLuauFlowEditorVisLog::OnWorldCleanup);
    for (TObjectIterator<UWorld> World; World; ++World)
    {
        if (World->IsInitialized())
        {
            Attach(*World);
        }
    }
}

void FLuauFlowEditorVisLog::Stop()
{
    FWorldDelegates::OnPostWorldInitialization.Remove(WorldInitialized);
    FWorldDelegates::OnWorldCleanup.Remove(WorldCleanup);
    for (auto& Observer : Observers)
    {
        if (ULuauFlowSubsystem* Subsystem = Observer.Key.Get())
        {
            Detach(*Subsystem, Observer.Value);
        }
    }
    Observers.Reset();
}

void FLuauFlowEditorVisLog::OnWorldInitialized(UWorld* World, const UWorld::InitializationValues)
{
    Attach(World);
}

void FLuauFlowEditorVisLog::OnWorldCleanup(UWorld* World, bool, bool bCleanupResources)
{
    if (World && bCleanupResources)
    {
        if (ULuauFlowSubsystem* Subsystem = World->GetSubsystem<ULuauFlowSubsystem>())
        {
            for (uint32 Key : Subsystem->GetRuntimeKeys())
                if (auto* Flow = Subsystem->FindRuntime(Key)) DetachInstance(*Flow);
        }
    }
}

void FLuauFlowEditorVisLog::Detach(ULuauFlowSubsystem& Subsystem, FObserver& Observer)
{
    Subsystem.OnInstanceAdded.Remove(Observer.Added);
    Subsystem.OnInstanceRemoving.Remove(Observer.Removing);
    Subsystem.OnOutboundReadyDelegate.Remove(Observer.Outbound);
    Subsystem.OnAfterStepDelegate.Remove(Observer.AfterStep);
}

void FLuauFlowEditorVisLog::Attach(UWorld* World)
{
    ULuauFlowSubsystem* Subsystem = World ? World->GetSubsystem<ULuauFlowSubsystem>() : nullptr;
    if (!Subsystem || Observers.Contains(Subsystem))
    {
        return;
    }
    const auto Subscription = Subsystem->ObserveInstances(
        FOnLuauFlowInstance::FDelegate::CreateRaw(this, &FLuauFlowEditorVisLog::AttachInstance),
        FOnLuauFlowInstance::FDelegate::CreateRaw(this, &FLuauFlowEditorVisLog::DetachInstance));
    if (auto* Root = Observers.Find(Subsystem))
    {
        Root->Added = Subscription.Added;
        Root->Removing = Subscription.Removing;
    }
}

void FLuauFlowEditorVisLog::DetachInstance(ULuauFlowSubsystem& Instance)
{
    if (auto* State = Observers.Find(&Instance)) Detach(Instance, *State);
    Observers.Remove(&Instance);
}

void FLuauFlowEditorVisLog::AttachInstance(ULuauFlowSubsystem& Instance)
{
    auto* Subsystem = &Instance;
    if (Observers.Contains(Subsystem)) return;
    auto& Observer = Observers.Add(Subsystem);
    Observer.Outbound = Subsystem->OnOutboundReadyDelegate.AddWeakLambda(Subsystem,
        [this, Subsystem](const uint8* Data, uint32 Size, uint32 Count, uint32 Frame)
        {
            RecordFrame(*Subsystem, Data, Size, Count, Frame);
        });
    Observer.AfterStep = Subsystem->OnAfterStepDelegate.AddWeakLambda(Subsystem, [this, Subsystem]()
    {
        if (!FVisualLogger::IsRecording() || !ULuauFlowSubsystem::IsVisualLogEnabled() ||
            Subsystem->GetVMState() != ELuauFlowVMState::Faulted)
        {
            return;
        }
        auto& State = Observers.FindChecked(Subsystem);
        if (!State.bFaultLogged || State.RuntimeId != Subsystem->GetRuntimeId())
        {
            State.bFaultLogged = true;
            State.RuntimeId = Subsystem->GetRuntimeId();
            UE_VLOG(Subsystem->GetWorld(), LogLuauFlowVis, Error, TEXT("LuauFlow [%u/%llu] Faulted (last completed frame %u)"),
                Subsystem->GetRuntimeKey(), State.RuntimeId, State.LastFrame);
        }
    });
}

void FLuauFlowEditorVisLog::RecordFrame(ULuauFlowSubsystem& Subsystem, const uint8* Data,
    uint32 Size, uint32, uint32 Frame)
{
    UWorld* World = Subsystem.GetWorld();
    if (!ULuauFlowSubsystem::IsVisualLogEnabled() || !FVisualLogger::IsRecording() || !World)
    {
        return;
    }

    using namespace lf::gen;
    auto& Observer = Observers.FindChecked(&Subsystem);
    if (Observer.RuntimeId != Subsystem.GetRuntimeId())
    {
        Observer.Proxy.Reset();
        Observer.RuntimeId = Subsystem.GetRuntimeId();
        Observer.GhostDrops = 0;
        Observer.bFaultLogged = false;
    }
    Observer.LastFrame = Frame;
    const FString Filter = FilterEntity.GetValueOnGameThread().TrimStartAndEnd();
    TArray<FString> Fields;
    Filter.ParseIntoArray(Fields, TEXT(","), true);
    TSet<uint64> Focus;
    for (FString& Field : Fields)
    {
        Field.TrimStartAndEndInline();
        TCHAR* End = nullptr;
        const uint64 Id = FCString::Strtoui64(*Field, &End, 10);
        if (!Field.IsEmpty() && Field[0] >= TEXT('0') && Field[0] <= TEXT('9') &&
            End && *End == 0 && Id > 0 && Id <= lf::Handle::EntityIdMask)
        {
            Focus.Add(Id);
        }
    }

    const auto Include = [&](lf::Handle Target)
    {
        const uint64 Id = Target.GetEntityId();
        if (!Filter.IsEmpty())
        {
            return Focus.Contains(Id);
        }
        const FLuauFlowHandle Resolved = Subsystem.ResolveHandleById(Id);
        return (Resolved.IsZero() ? LuauFlow::ToUE(Target) : Resolved).GetHostType() != ELuauFlowHostType::Mass;
    };

    const auto Actors = FindBoundActors(*World, Subsystem);
    const auto OwnerFor = [&](uint64 Id) -> UObject*
    {
        if (AActor* const* Actor = Actors.Find(Id))
        {
            return *Actor;
        }
        if (Focus.Contains(Id))
        {
            if (!Observer.Proxy.IsValid())
            {
                const FName Name(*FString::Printf(TEXT("LuauFlowVisLog_%u_%llu"), Subsystem.GetRuntimeKey(), Subsystem.GetRuntimeId()));
                Observer.Proxy.Reset(NewObject<ULuauFlowVisLogProxy>(World, Name));
            }
            return Observer.Proxy.Get();
        }
        return World;
    };
    TMap<uint64, TOptional<FVector>> Positions;
    const auto PositionFor = [&](uint64 Id) -> TOptional<FVector>
    {
        if (AActor* const* Actor = Actors.Find(Id))
        {
            return (*Actor)->GetActorLocation();
        }
        if (const auto* Cached = Positions.Find(Id))
        {
            return *Cached;
        }
        FVector Position;
        auto& Value = Positions.Add(Id);
        if (Subsystem.GetEntityDebugPosition(Id, Position))
        {
            Value = Position;
        }
        return Value;
    };

    TSet<uint64> SnapshotIds = Focus;
    if (Filter.IsEmpty())
    {
        for (const auto& Binding : Actors)
        {
            SnapshotIds.Add(Binding.Key);
        }
    }
    const auto DrawMove = [&](UObject* Owner, uint64 Entity, uint32 Token, const FVector& Goal)
    {
        if (Goal.ContainsNaN())
        {
            return;
        }
        UE_VLOG_LOCATION(Owner, LogLuauFlowVis, Log, Goal, 10, FColor::Cyan,
            TEXT("[F%u E%llu] Move goal (token %u)"), Frame, Entity, Token);
        if (const auto Origin = PositionFor(Entity); Origin.IsSet() && !Origin->ContainsNaN())
        {
            UE_VLOG_SEGMENT(Owner, LogLuauFlowVis, Log, Origin.GetValue(), Goal, FColor::Cyan,
                TEXT("[F%u E%llu] Move path"), Frame, Entity);
        }
    };

    VisitMessages({Data, Size}, [&](const lf::MessageView& Message)
    {
        if (!Include(Message.Target))
        {
            return;
        }
        const uint64 Entity = Message.Target.GetEntityId();
        if (Entity != 0)
        {
            SnapshotIds.Add(Entity);
        }
        UObject* Owner = OwnerFor(Entity);
        switch (Message.MessageId)
        {
        case Core::DebugStateChanged::MessageId:
            if (const auto State = Message.ReadAs<Core::DebugStateChanged>())
            {
                UE_VLOG(Owner, LogLuauFlowVis, Log, TEXT("[F%u E%llu] %s --(%s)--> %s"), Frame, Entity,
                    *DisplayName(Subsystem, State->From), *DisplayName(Subsystem, State->Event),
                    *DisplayName(Subsystem, State->To));
            }
            break;
        case Core::DebugLog::MessageId:
            if (const auto Log = Message.ReadAs<Core::DebugLog>())
            {
                lf::Fixed Value;
                Message.ReadField(offsetof(Core::DebugLog, Value), Value);
                UE_VLOG(Owner, LogLuauFlowVis, Log, TEXT("[F%u E%llu] DebugLog level %u: %s (fixed raw %lld)"),
                    Frame, Entity, Log->Level, *DisplayName(Subsystem, Log->Text), static_cast<int64>(Value.Raw));
            }
            break;
        case Core::CancelAction::MessageId:
            if (const auto Cancel = Message.ReadAs<Core::CancelAction>())
            {
                UE_VLOG(Owner, LogLuauFlowVis, Warning, TEXT("[F%u E%llu] CancelAction token %u"), Frame, Entity, Cancel->Token);
            }
            break;
        case Core::RequestDespawn::MessageId:
            if (const auto Despawn = Message.ReadAs<Core::RequestDespawn>())
            {
                UE_VLOG(Owner, LogLuauFlowVis, Log, TEXT("[F%u E%llu] RequestDespawn reason %u"), Frame, Entity, Despawn->Reason);
            }
            break;
        case CorePresentation::PlayAction::MessageId:
            if (const auto Play = Message.ReadAs<CorePresentation::PlayAction>())
            {
                UE_VLOG(Owner, LogLuauFlowVis, Log, TEXT("[F%u E%llu] PlayAction #%u token %u"), Frame, Entity,
                    Play->Action, Play->Token);
            }
            break;
        case CoreRealtime::MoveTo::MessageId:
            if (const auto Move = Message.ReadAs<CoreRealtime::MoveTo>())
            {
                lf::Vec3f Goal;
                Message.ReadField(offsetof(CoreRealtime::MoveTo, Goal), Goal);
                DrawMove(Owner, Entity, Move->Token, LuauFlow::ToUE(Goal));
            }
            break;
        case CoreDeterminism::MoveToFixed::MessageId:
            if (const auto Move = Message.ReadAs<CoreDeterminism::MoveToFixed>())
            {
                lf::FixedVec3 Goal;
                Message.ReadField(offsetof(CoreDeterminism::MoveToFixed, Goal), Goal);
                constexpr double Scale = lf::Fixed::Scale;
                DrawMove(Owner, Entity, Move->Token, FVector(Goal.X.Raw / Scale, Goal.Y.Raw / Scale, Goal.Z.Raw / Scale));
            }
            break;
        case CoreRealtime::MoveToEntity::MessageId:
        case CoreDeterminism::MoveToEntityFixed::MessageId:
        {
            lf::Handle Goal;
            uint32 Token = 0;
            static_assert(offsetof(CoreRealtime::MoveToEntity, GoalEntity) == offsetof(CoreDeterminism::MoveToEntityFixed, GoalEntity));
            if (Message.ReadField(offsetof(CoreRealtime::MoveToEntity, Token), Token) &&
                Message.ReadField(offsetof(CoreRealtime::MoveToEntity, GoalEntity), Goal))
            {
                UE_VLOG(Owner, LogLuauFlowVis, Log, TEXT("[F%u E%llu] MoveToEntity E%llu token %u"),
                    Frame, Entity, Goal.GetEntityId(), Token);
                if (const auto Position = PositionFor(Goal.GetEntityId()))
                {
                    DrawMove(Owner, Entity, Token, Position.GetValue());
                }
            }
            break;
        }
        default:
            UE_VLOG(Owner, LogLuauFlowVis, Verbose, TEXT("[F%u E%llu] Outbound 0x%04x (%u bytes)"),
                Frame, Entity, Message.MessageId, Message.PayloadSize);
            break;
        }
    });

    VisitMessages(Subsystem.GetInboundView(), [&](const lf::MessageView& Message)
    {
        if (!Include(Message.Target))
        {
            return;
        }
        const uint64 Entity = Message.Target.GetEntityId();
        SnapshotIds.Add(Entity);
        if (const auto Done = Message.ReadAs<Core::ActionDone>())
        {
            const TCHAR* Result;
            ELogVerbosity::Type Verbosity;
            switch (Done->Result)
            {
            case Core::ActionResult::Succeeded:
                Result = TEXT("Succeeded");
                Verbosity = ELogVerbosity::Log;
                break;
            case Core::ActionResult::Cancelled:
                Result = TEXT("Cancelled");
                Verbosity = ELogVerbosity::Warning;
                break;
            case Core::ActionResult::Interrupted:
                Result = TEXT("Interrupted");
                Verbosity = ELogVerbosity::Warning;
                break;
            case Core::ActionResult::Failed:
                Result = TEXT("Failed");
                Verbosity = ELogVerbosity::Error;
                break;
            default:
                return;
            }
            FVisualLogger::CategorizedLogf(OwnerFor(Entity), LogLuauFlowVis, Verbosity,
                TEXT("[F%u E%llu] ActionDone(%s) token %u epoch %u"), Frame, Entity, Result, Done->Token, Done->HostEpoch);
        }
    });

    auto Ids = SnapshotIds.Array();
    Ids.Sort();
    TArray<FLuauFlowEntityDebugSnapshot> Snapshots;
    Subsystem.GetEntityDebugSnapshots(Ids, Snapshots);
    for (const auto& State : Snapshots)
    {
        UObject* Owner = OwnerFor(State.EntityId);
        if (FVisualLogEntry* Entry = FVisualLogger::GetEntryToWrite(Owner, LogLuauFlowVis))
        {
            AddSnapshot(*Entry, Subsystem, State, Frame);
        }
        if (State.bFaulted)
        {
            UE_VLOG(Owner, LogLuauFlowVis, Error, TEXT("[F%u E%llu] Faulted: %s"), Frame, State.EntityId, *State.Error);
        }
    }

    UE_VLOG(World, LogLuauFlowVis, Verbose, TEXT("Runtime key=%u id=%llu frame=%u outbound=%u bytes"),
        Subsystem.GetRuntimeKey(), Subsystem.GetRuntimeId(), Frame, Size);
    const uint64 Drops = Subsystem.GetDebugGhostDrops();
    if (Drops > Observer.GhostDrops && Filter.IsEmpty())
    {
        UE_VLOG(World, LogLuauFlowVis, Warning, TEXT("[F%u] GhostEventsDropped: +%llu (%llu total)"),
            Frame, Drops - Observer.GhostDrops, Drops);
    }
    Observer.GhostDrops = Drops;
}
#endif
