// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#include "LuauFlowMassStandardProcessors.h"

#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/World.h"
#include "LuauFlowMassProcessors.h"
#include "LuauFlowMassStandardTypes.h"
#include "LuauFlowMassVAT.h"
#include "LuauFlowMassSubsystem.h"
#include "LuauFlowSubsystem.h"
#include "Mass/EntityFragments.h"
#include "MassCommonTypes.h"
#include "MassExecutionContext.h"
#include "MassNavigationFragments.h"
#include "MassRepresentationFragments.h"
#include "MassRepresentationSubsystem.h"
#include "MassStationaryISMSwitcherProcessor.h"
#include "MassUpdateISMProcessor.h"
#include "Misc/ScopeLock.h"
#include "Movement/MassMovementProcessors.h"

#include <atomic>

#include UE_INLINE_GENERATED_CPP_BY_NAME(LuauFlowMassStandardProcessors)

namespace
{
constexpr uint8 InactiveFlags = FMassLuauFlowFragment::PendingDespawn | FMassLuauFlowFragment::PendingMigration;

bool CanGather(const FMassLuauFlowFragment& Binding)
{
    return Binding.Handle.IsValid() && (Binding.Flags & InactiveFlags) == 0;
}

// The standard Gather owns SPSC shards 16–31 while enabled.
// Other host producers must use a disjoint shard range. The lock hands off each of our
// shards between workers; the Runtime consumer still uses the native SPSC drain.
class FGatherReceipts
{
public:
    void Reset() { bFailed.store(false, std::memory_order_relaxed); }

    void Complete(lf::InboundStaging& Staging, const FMassLuauFlowFragment& Binding,
        uint32& Token, FLuauFlowActionTicket& Ticket)
    {
        if (Ticket.GetRuntimeId() != Binding.RuntimeId || Ticket.GetHandle() != Binding.Handle ||
            Ticket.GetStartEpoch() != Binding.HostEpoch) return;
        if (Ticket.GetToken() != Token)
        {
            bFailed.store(true, std::memory_order_relaxed);
            return;
        }
        const uint64 EntityId = Ticket.GetHandle().GetEntityId();
        const std::size_t Slot = EntityId % UE_ARRAY_COUNT(ShardLocks);
        const FScopeLock Lock(&ShardLocks[Slot]);
        if (Staging.PushReceiptCandidate(UMassLuauFlowGatherProcessor::FirstReceiptShard + Slot, LuauFlow::FromUE(Ticket),
            lf::gen::Core::ActionResult::Succeeded,
            lf::ProducerKey::Make(lf::ProducerDomain::DeterministicSimEntity, EntityId, Token)) == lf::BufferStatus::Ok)
        {
            Token = 0;
            Ticket = {};
        }
        else
        {
            bFailed.store(true, std::memory_order_relaxed);
        }
    }

    bool Failed() const { return bFailed.load(std::memory_order_relaxed); }

private:
    FCriticalSection ShardLocks[UMassLuauFlowGatherProcessor::ReceiptShardCount];
    std::atomic<bool> bFailed{false};
};

struct FVATMeshInstance
{
    FLuauFlowMassVATData VAT;
    bool bQueuedWithTransform = false;
};

struct FVATMeshBatch
{
    FMassISMCSharedDataMap* MeshData = nullptr;
    TMap<FMassEntityHandle, FVATMeshInstance> Instances;
    int32 FloatCount = 0;
};
}

int32 LuauFlow::MassVAT::PrepareStationaryAdds(FMassISMCSharedData& Shared, int32 RequestedWidth)
{
    check(Shared.RequiresExternalInstanceIDTracking() && Shared.GetStaticMeshInstanceCustomFloats().IsEmpty());
    // Mass removes old IDs first, then keeps only the last add for each absent ID.
    // Do this before appending VAT. In UE 5.8.3 RemoveUpdatedInstanceIdsAtSwap
    // otherwise removes just one float per rejected ID, breaking multi-float rows.
    const auto& Existing = Shared.GetEntityPrimitiveToIdMap();
    TSet<FMassEntityHandle> Removed;
    for (const auto Entity : Shared.GetRemoveInstanceIds())
    {
        Removed.Add(Entity);
    }
    TSet<FMassEntityHandle> Added;
    Added.Reserve(Shared.GetUpdateInstanceIds().Num());
    for (int32 Index = Shared.GetUpdateInstanceIds().Num() - 1; Index >= 0; --Index)
    {
        const auto Entity = Shared.GetUpdateInstanceIds()[Index];
        bool bDuplicate = false;
        Added.Add(Entity, &bDuplicate);
        if (bDuplicate || (Existing.Find(Entity) && !Removed.Contains(Entity)))
        {
            Shared.RemoveUpdatedInstanceIdsAtSwap(Index);
        }
    }

    UInstancedStaticMeshComponent& Component = *Shared.GetMutableISMComponent();
    if (Component.GetNumInstances() == 0 && RequestedWidth > 0 && !Shared.GetUpdateInstanceIds().IsEmpty())
    {
        // Mass cannot initialize a static component's width. Never resize live instance data.
        Component.SetNumCustomDataFloats(RequestedWidth);
    }
    return Component.NumCustomDataFloats;
}

UMassLuauFlowStandardSteerProcessor::UMassLuauFlowStandardSteerProcessor() : Entities(*this)
{
    ExecutionFlags = static_cast<int32>(EProcessorExecutionFlags::AllNetModes);
    ExecutionOrder.ExecuteAfter.Add(UMassLuauFlowStepProcessor::StaticClass()->GetFName());
    ExecutionOrder.ExecuteBefore.Add(UE::Mass::ProcessorGroupNames::ApplyForces);
    ExecutionOrder.ExecuteBefore.Add(UMassLuauFlowDespawnFreezeProcessor::StaticClass()->GetFName());
    ExecutionOrder.ExecuteBefore.Add(UMassApplyMovementProcessor::StaticClass()->GetFName());
}

void UMassLuauFlowStandardSteerProcessor::ConfigureQueries(const TSharedRef<FMassEntityManager>&)
{
    Entities.AddTagRequirement<FMassLuauFlowStandardMoveTag>(EMassFragmentPresence::All);
    Entities.AddTagRequirement<FMassLuauFlowMigratingTag>(EMassFragmentPresence::None);
    Entities.AddRequirement<FTransformFragment>(EMassFragmentAccess::ReadOnly);
    Entities.AddRequirement<FMassMoveTargetFragment>(EMassFragmentAccess::ReadWrite);
    Entities.AddRequirement<FMassDesiredMovementFragment>(EMassFragmentAccess::ReadWrite);
    Entities.AddConstSharedRequirement<FMassLuauFlowStandardMoveSettings>(EMassFragmentPresence::All);
}

void UMassLuauFlowStandardSteerProcessor::Execute(FMassEntityManager&, FMassExecutionContext& Context)
{
    const float DeltaTime = FMath::Max(Context.GetDeltaTimeSeconds(), KINDA_SMALL_NUMBER);
    Entities.ForEachEntityChunk(Context, [DeltaTime](FMassExecutionContext& Chunk)
    {
        if (!Chunk.GetConstSharedFragment<FMassLuauFlowStandardMoveSettings>().bDirectSteering)
        {
            return;
        }
        const auto Transforms = Chunk.GetFragmentView<FTransformFragment>();
        auto Targets = Chunk.GetMutableFragmentView<FMassMoveTargetFragment>();
        auto Desired = Chunk.GetMutableFragmentView<FMassDesiredMovementFragment>();
        for (auto It = Chunk.CreateEntityIterator(); It; ++It)
        {
            auto& Target = Targets[It];
            auto& Movement = Desired[It];
            const FVector Location = Transforms[It].GetTransform().GetLocation();
            Movement.DesiredVelocity = FVector::ZeroVector;
            if (Target.GetCurrentAction() != EMassMovementAction::Move || Target.DesiredSpeed.Get() <= 0.0f)
            {
                Target.Center = Location;
                Target.DistanceToGoal = 0.0f;
                continue;
            }

            const FVector Delta = Target.Center - Location;
            const double Distance = Delta.Size();
            Target.DistanceToGoal = static_cast<float>(Distance);
            if (Distance > Target.SlackRadius)
            {
                const double EffectiveSpeed = FMath::Min<double>(Target.DesiredSpeed.Get(), Distance / DeltaTime);
                Movement.DesiredVelocity = Delta * (EffectiveSpeed / Distance);
            }
        }
    });
}

UMassLuauFlowDespawnFreezeProcessor::UMassLuauFlowDespawnFreezeProcessor() : Entities(*this)
{
    ExecutionFlags = static_cast<int32>(EProcessorExecutionFlags::AllNetModes);
    ExecutionOrder.ExecuteAfter.Add(UE::Mass::ProcessorGroupNames::ApplyForces);
    ExecutionOrder.ExecuteBefore.Add(UE::Mass::ProcessorGroupNames::Movement);
}

void UMassLuauFlowDespawnFreezeProcessor::ConfigureQueries(const TSharedRef<FMassEntityManager>&)
{
    Entities.AddTagRequirement<FMassLuauFlowStandardMoveTag>(EMassFragmentPresence::All);
    Entities.AddRequirement<FMassLuauFlowFragment>(EMassFragmentAccess::ReadOnly);
    Entities.AddRequirement<FTransformFragment>(EMassFragmentAccess::ReadOnly);
    Entities.AddRequirement<FMassMoveTargetFragment>(EMassFragmentAccess::ReadWrite);
    Entities.AddRequirement<FMassDesiredMovementFragment>(EMassFragmentAccess::ReadWrite);
    Entities.AddRequirement<FMassVelocityFragment>(EMassFragmentAccess::ReadWrite);
}

void UMassLuauFlowDespawnFreezeProcessor::Execute(FMassEntityManager&, FMassExecutionContext& Context)
{
    Entities.ForEachEntityChunk(Context, [](FMassExecutionContext& Chunk)
    {
        const auto Bindings = Chunk.GetFragmentView<FMassLuauFlowFragment>();
        const auto Transforms = Chunk.GetFragmentView<FTransformFragment>();
        auto Targets = Chunk.GetMutableFragmentView<FMassMoveTargetFragment>();
        auto Desired = Chunk.GetMutableFragmentView<FMassDesiredMovementFragment>();
        auto Velocities = Chunk.GetMutableFragmentView<FMassVelocityFragment>();
        for (auto It = Chunk.CreateEntityIterator(); It; ++It)
        {
            if ((Bindings[It].Flags & FMassLuauFlowFragment::PendingDespawn) != 0)
            {
                Desired[It].DesiredVelocity = FVector::ZeroVector;
                Velocities[It].Value = FVector::ZeroVector;
                Targets[It].Center = Transforms[It].GetTransform().GetLocation();
                Targets[It].DistanceToGoal = 0.0f;
            }
        }
    });
}

struct UMassLuauFlowGatherProcessor::FRouteCache
{
    struct FRoute
    {
        uint32 Key;
        uint64 Generation;
        lf::InboundStaging* Staging;
        FGatherReceipts* Receipts;
    };

    TArray<FRoute> Active;
    TMap<uint32, int32> ByKey;
    // Locks must stay at stable addresses even when the number of worlds grows.
    TArray<TUniquePtr<FGatherReceipts>> Writers;
#if WITH_DEV_AUTOMATION_TESTS
    uint32 Rebuilds = 0;
#endif

    void Refresh(ULuauFlowSubsystem& Root)
    {
        const auto Keys = Root.GetRuntimeKeys();
        Active.Reserve(Keys.Num());
        int32 Count = 0;
        bool bChanged = false;
        for (uint32 Key : Keys)
        {
            auto* Flow = Root.FindRuntime(Key);
            if (!Flow || Flow->GetVMState() != ELuauFlowVMState::Running || Flow->IsDeterministicExecution() ||
                Flow->GetCompletionAuthority() != ELuauFlowCompletionAuthority::HostExecutor) continue;
            auto* Mass = ULuauFlowMassSubsystem::Find(Root.GetWorld(), Key);
            auto* Staging = Mass ? Mass->GetInboundStaging() : nullptr;
            if (!Staging || Staging->GetShardCount() < FirstReceiptShard + ReceiptShardCount) continue;
            if (Count == Writers.Num()) Writers.Add(MakeUnique<FGatherReceipts>());
            Writers[Count]->Reset();
            bChanged |= Count == Active.Num() || Active[Count].Key != Key;
            const FRoute Route{Key, Flow->GetRuntimeId(), Staging, Writers[Count].Get()};
            if (Count == Active.Num()) Active.Add(Route);
            else Active[Count] = Route;
            ++Count;
        }
        if (bChanged || Count != Active.Num())
        {
            Active.SetNum(Count, EAllowShrinking::No);
            ByKey.Reset();
            ByKey.Reserve(Count);
            for (int32 Index = 0; Index < Count; ++Index) ByKey.Add(Active[Index].Key, Index);
#if WITH_DEV_AUTOMATION_TESTS
            ++Rebuilds;
#endif
        }
    }

    // Chunk-local hits (including a single world) need no hash lookup.
    const FRoute* Find(const FMassLuauFlowFragment& Binding, const FRoute*& Cached) const
    {
        if (Cached->Key != Binding.RuntimeKey)
        {
            const int32* Index = ByKey.Find(Binding.RuntimeKey);
            if (!Index) return nullptr;
            Cached = &Active[*Index];
        }
        return Cached->Generation == Binding.RuntimeId ? Cached : nullptr;
    }
};

UMassLuauFlowGatherProcessor::UMassLuauFlowGatherProcessor() : Movement(*this), Actions(*this)
{
    ExecutionFlags = static_cast<int32>(EProcessorExecutionFlags::AllNetModes);
    ExecutionOrder.ExecuteBefore.Add(UMassLuauFlowStepProcessor::StaticClass()->GetFName());
    bRequiresGameThreadExecution = true;
}

void UMassLuauFlowGatherProcessor::ConfigureQueries(const TSharedRef<FMassEntityManager>&)
{
    for (FMassEntityQuery* Query : { &Movement, &Actions })
    {
        Query->AddTagRequirement<FMassLuauFlowTag>(EMassFragmentPresence::All);
        Query->AddTagRequirement<FMassLuauFlowMigratingTag>(EMassFragmentPresence::None);
        Query->AddRequirement<FMassLuauFlowFragment>(EMassFragmentAccess::ReadOnly);
        Query->SetParallelCommandBufferEnabled(false);
    }

    Movement.AddTagRequirement<FMassLuauFlowStandardMoveTag>(EMassFragmentPresence::All);
    Movement.AddRequirement<FMassLuauFlowStandardMoveFragment>(EMassFragmentAccess::ReadWrite);
    Movement.AddRequirement<FMassMoveTargetFragment>(EMassFragmentAccess::ReadWrite);
    Movement.AddRequirement<FTransformFragment>(EMassFragmentAccess::ReadOnly);

    Actions.AddTagRequirement<FMassLuauFlowPresentationTag>(EMassFragmentPresence::All);
    Actions.AddRequirement<FMassLuauFlowActionStateFragment>(EMassFragmentAccess::ReadWrite);
}

void UMassLuauFlowGatherProcessor::Execute(FMassEntityManager& Manager, FMassExecutionContext& Context)
{
    UWorld* World = Manager.GetWorld();
    auto* Root = ULuauFlowSubsystem::Find(World, 0);
    if (!Root) return;
    if (!Routes) Routes = MakeShared<FRouteCache>();
    Routes->Refresh(*Root);
    const FRouteCache& Snapshot = *Routes;
    if (Snapshot.Active.IsEmpty()) return;
#if WITH_DEV_AUTOMATION_TESTS
    auto* const Audit = ScanCounts;
    if (Audit) Audit->RouteRebuilds = Snapshot.Rebuilds;
#endif
    Movement.ParallelForEachEntityChunk(Context, [&Snapshot
#if WITH_DEV_AUTOMATION_TESTS
        , Audit
#endif
    ](FMassExecutionContext& Chunk)
    {
#if WITH_DEV_AUTOMATION_TESTS
        if (Audit) Audit->Movement.fetch_add(Chunk.GetNumEntities(), std::memory_order_relaxed);
#endif
        const auto Bindings = Chunk.GetFragmentView<FMassLuauFlowFragment>();
        const auto Transforms = Chunk.GetFragmentView<FTransformFragment>();
        auto Moves = Chunk.GetMutableFragmentView<FMassLuauFlowStandardMoveFragment>();
        auto Targets = Chunk.GetMutableFragmentView<FMassMoveTargetFragment>();
        const auto* Cached = Snapshot.Active.GetData();
        for (auto It = Chunk.CreateEntityIterator(); It; ++It)
        {
            auto& Move = Moves[It];
            auto& Target = Targets[It];
            if (Move.ActiveMoveToken != 0 && CanGather(Bindings[It]))
            {
                const auto* Route = Snapshot.Find(Bindings[It], Cached);
                if (!Route) continue;
                Target.DistanceToGoal = static_cast<float>(FVector::Dist(Transforms[It].GetTransform().GetLocation(), Target.Center));
                if (Target.DistanceToGoal <= Target.SlackRadius)
                {
                    Route->Receipts->Complete(*Route->Staging, Bindings[It], Move.ActiveMoveToken, Move.ActiveMoveTicket);
                }
            }
        }
    }, FMassEntityQuery::EParallelExecutionFlags::Force);

    const float DeltaTime = Context.GetDeltaTimeSeconds();
    Actions.ParallelForEachEntityChunk(Context, [&Snapshot, DeltaTime
#if WITH_DEV_AUTOMATION_TESTS
        , Audit
#endif
    ](FMassExecutionContext& Chunk)
    {
#if WITH_DEV_AUTOMATION_TESTS
        if (Audit) Audit->Actions.fetch_add(Chunk.GetNumEntities(), std::memory_order_relaxed);
#endif
        const auto Bindings = Chunk.GetFragmentView<FMassLuauFlowFragment>();
        auto States = Chunk.GetMutableFragmentView<FMassLuauFlowActionStateFragment>();
        const auto* Cached = Snapshot.Active.GetData();
        for (auto It = Chunk.CreateEntityIterator(); It; ++It)
        {
            auto& Action = States[It];
            if (Action.ActiveActionToken != 0 && CanGather(Bindings[It]))
            {
                const auto* Route = Snapshot.Find(Bindings[It], Cached);
                if (!Route) continue;
                Action.ActionRemainingTime = FMath::Max(0.0f, Action.ActionRemainingTime - DeltaTime);
                if (Action.ActionRemainingTime <= 0.0f)
                {
                    Route->Receipts->Complete(*Route->Staging, Bindings[It], Action.ActiveActionToken, Action.ActiveActionTicket);
                }
            }
        }
    }, FMassEntityQuery::EParallelExecutionFlags::Force);

    // Both synchronous queries have joined. Release borrowed staging pointers before
    // reporting any fault, since a callback may tear down another runtime.
    for (auto& Route : Routes->Active) Route.Staging = nullptr;
    for (const auto& Route : Snapshot.Active)
    {
        if (!Route.Receipts->Failed()) continue;
        auto* Flow = Root->FindRuntime(Route.Key);
        if (Flow && Flow->GetRuntimeId() == Route.Generation)
            Flow->FaultRuntime(TEXT("LuauFlow Mass Gather could not stage an action receipt"));
    }
}

UMassLuauFlowVisualizationProcessor::UMassLuauFlowVisualizationProcessor() : Entities(*this)
{
    ExecutionFlags = static_cast<int32>(EProcessorExecutionFlags::AllNetModes);
    ExecutionOrder.ExecuteAfter.Add(UMassUpdateISMProcessor::StaticClass()->GetFName());
    ExecutionOrder.ExecuteAfter.Add(UMassStationaryISMSwitcherProcessor::StaticClass()->GetFName());
    bRequiresGameThreadExecution = true;
}

void UMassLuauFlowVisualizationProcessor::ConfigureQueries(const TSharedRef<FMassEntityManager>&)
{
    Entities.AddTagRequirement<FMassLuauFlowPresentationTag>(EMassFragmentPresence::All);
    Entities.AddRequirement<FMassLuauFlowSyncedStateFragment>(EMassFragmentAccess::ReadOnly);
    Entities.AddRequirement<FMassLuauFlowActionStateFragment>(EMassFragmentAccess::ReadOnly);
    Entities.AddRequirement<FMassRepresentationFragment>(EMassFragmentAccess::ReadOnly);
    Entities.AddConstSharedRequirement<FMassLuauFlowPresentationSettings>(EMassFragmentPresence::All);
    Entities.AddSharedRequirement<FMassRepresentationSubsystemSharedFragment>(EMassFragmentAccess::ReadOnly);
    Entities.AddSubsystemRequirement<UMassRepresentationSubsystem>(EMassFragmentAccess::ReadWrite);
}

void UMassLuauFlowVisualizationProcessor::Execute(FMassEntityManager&, FMassExecutionContext& Context)
{
    if (const UWorld* World = Context.GetWorld(); !World || World->IsNetMode(NM_DedicatedServer))
    {
        return;
    }
    TMap<FISMCSharedDataKey, FVATMeshBatch> MeshBatches;
    Entities.ForEachEntityChunk(Context, [&MeshBatches](FMassExecutionContext& Chunk)
    {
        auto* Representation = Chunk.GetSharedFragment<FMassRepresentationSubsystemSharedFragment>().RepresentationSubsystem.Get();
        if (!Representation)
        {
            return;
        }
        auto Meshes = Representation->GetMutableInstancedStaticMeshInfos();
        const auto Reps = Chunk.GetFragmentView<FMassRepresentationFragment>();
        const auto States = Chunk.GetFragmentView<FMassLuauFlowSyncedStateFragment>();
        const auto Actions = Chunk.GetFragmentView<FMassLuauFlowActionStateFragment>();
        const auto& Settings = Chunk.GetConstSharedFragment<FMassLuauFlowPresentationSettings>();
        for (auto It = Chunk.CreateEntityIterator(); It; ++It)
        {
            const auto& Rep = Reps[It];
            const int32 Index = Rep.StaticMeshDescHandle.ToIndex();
            if (Rep.CurrentRepresentation != EMassRepresentationType::StaticMeshInstance || !Meshes.IsValidIndex(Index))
            {
                continue;
            }

            const auto VAT = FLuauFlowMassVATData::FromState(States[It], Actions[It], Settings);
            // The native ISM updater can queue both LODs and then overwrite PrevLODSignificance.
            // Each component consumes only the instances in its own transform batch or ID map.
            auto& MeshInfo = Meshes[Index];
            for (const auto& Mesh : MeshInfo.GetDesc().Meshes)
            {
                if (auto* Range = MeshInfo.GetLODSignificanceRange(Mesh.MinLODSignificance))
                {
                    for (const auto& Key : Range->StaticMeshRefs)
                    {
                        FVATMeshBatch& Batch = MeshBatches.FindOrAdd(Key);
                        Batch.MeshData = Range->ISMCSharedDataPtr;
                        if (Batch.FloatCount == 0)
                        {
                            Batch.FloatCount = Settings.GetVATFloatCount();
                        }
                        else if (Batch.FloatCount != Settings.GetVATFloatCount())
                        {
                            Batch.FloatCount = INDEX_NONE;
                        }
                        Batch.Instances.Add(Chunk.GetEntity(It), FVATMeshInstance{VAT});
                    }
                }
            }
        }
    });

    TArray<float> CustomFloats;
    for (auto& [Key, Batch] : MeshBatches)
    {
        FMassISMCSharedData* Shared = Batch.MeshData->Find(Key);
        UInstancedStaticMeshComponent* Component = Key.ResolveObjectPtr();
        if (!Shared || !IsValid(Component))
        {
            continue;
        }

        const int32 VATFloatCount = Batch.FloatCount;
        if (!ensureMsgf(Shared->GetStaticMeshInstanceCustomFloats().IsEmpty(),
            TEXT("LuauFlow VAT needs exclusive access to the Mass ISM custom data")))
        {
            continue;
        }
        const bool bStationary = Shared->RequiresExternalInstanceIDTracking();
        const int32 Width = bStationary && !Shared->GetUpdateInstanceIds().IsEmpty()
            ? LuauFlow::MassVAT::PrepareStationaryAdds(*Shared, VATFloatCount) : Component->NumCustomDataFloats;
        const auto Updates = Shared->GetUpdateInstanceIds();
        FMassLODSignificanceRange MeshRange;
        MeshRange.ISMCSharedDataPtr = Batch.MeshData;
        MeshRange.StaticMeshRefs.Add(Key);
        if (!ensureMsgf(VATFloatCount > 0 && (!bStationary || Width == VATFloatCount || Updates.IsEmpty()),
            TEXT("Use separate ISMs for incompatible LuauFlow VAT layouts (requested %d, existing %d)"),
            VATFloatCount, Width))
        {
            // A stationary ISM still requires one row per new transform. Supply neutral
            // rows in its existing format, without reinterpreting or resizing live data.
            if (bStationary && Width > 0 && !Updates.IsEmpty())
            {
                CustomFloats.Reset();
                CustomFloats.AddZeroed(Updates.Num() * Width);
                MeshRange.AddBatchedCustomDataFloats(CustomFloats, {});
            }
            continue;
        }
        if (!Updates.IsEmpty())
        {
            CustomFloats.Reset(Updates.Num() * VATFloatCount);
            for (FMassEntityHandle Entity : Updates)
            {
                FLuauFlowMassVATData VAT;
                if (FVATMeshInstance* Instance = Batch.Instances.Find(Entity))
                {
                    VAT = Instance->VAT;
                    Instance->bQueuedWithTransform = true;
                }
                float Values[5];
                VAT.WriteFloats(Values);
                CustomFloats.Append(Values, VATFloatCount);
            }
            MeshRange.AddBatchedCustomDataFloats(CustomFloats, {});
        }

        // Stationary or throttled entities can change presentation without queuing a transform.
        if (Component->NumCustomDataFloats == VATFloatCount)
        {
            const auto& PrimitiveIds = Shared->GetEntityPrimitiveToIdMap();
            for (const auto& [Entity, Instance] : Batch.Instances)
            {
                if (const FPrimitiveInstanceId* Id = PrimitiveIds.Find(Entity);
                    !Instance.bQueuedWithTransform && Id && Id->IsValid())
                {
                    const auto& VAT = Instance.VAT;
                    float Values[5];
                    VAT.WriteFloats(Values);
                    Component->SetCustomDataById(*Id, MakeArrayView(Values, VATFloatCount));
                }
            }
        }
    }
}
