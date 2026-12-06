// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#include "LuauFlowMassStandardProcessors.h"

#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/World.h"
#include "LuauFlowMassProcessors.h"
#include "LuauFlowMassStandardTypes.h"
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

// Runtime exposes 32 SPSC shards. The standard Gather owns shards 16–31 while enabled.
// Other host producers must use a disjoint shard range. The lock hands off each of our
// shards between workers; the Runtime consumer still uses the native SPSC drain.
class FGatherReceipts
{
public:
    explicit FGatherReceipts(lf::InboundStaging& InStaging) : Staging(InStaging) {}

    void Complete(uint32& Token, FLuauFlowActionTicket& Ticket)
    {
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
    lf::InboundStaging& Staging;
    FCriticalSection ShardLocks[UMassLuauFlowGatherProcessor::ReceiptShardCount];
    std::atomic<bool> bFailed{false};
};

constexpr int32 VATFloatCount = 4;
static_assert(sizeof(FLuauFlowMassVATData) == VATFloatCount * sizeof(float));

struct FVATMeshInstance
{
    FLuauFlowMassVATData VAT;
    bool bQueuedWithTransform = false;
};

struct FVATMeshBatch
{
    FMassISMCSharedDataMap* MeshData = nullptr;
    TMap<FMassEntityHandle, FVATMeshInstance> Instances;
};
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
    auto* Flow = UWorld::GetSubsystem<ULuauFlowSubsystem>(World);
    if (!Flow || !Flow->ShouldRunVM() || Flow->IsDeterministicExecution() ||
        Flow->GetCompletionAuthority() != ELuauFlowCompletionAuthority::HostExecutor)
    {
        return;
    }
    auto* Mass = UWorld::GetSubsystem<ULuauFlowMassSubsystem>(World);
    lf::InboundStaging* Staging = Mass ? Mass->GetInboundStaging() : nullptr;
    if (!Staging)
    {
        return;
    }

    FGatherReceipts Receipts(*Staging);
    Movement.ParallelForEachEntityChunk(Context, [&Receipts](FMassExecutionContext& Chunk)
    {
        const auto Bindings = Chunk.GetFragmentView<FMassLuauFlowFragment>();
        const auto Transforms = Chunk.GetFragmentView<FTransformFragment>();
        auto Moves = Chunk.GetMutableFragmentView<FMassLuauFlowStandardMoveFragment>();
        auto Targets = Chunk.GetMutableFragmentView<FMassMoveTargetFragment>();
        for (auto It = Chunk.CreateEntityIterator(); It; ++It)
        {
            auto& Move = Moves[It];
            auto& Target = Targets[It];
            if (Move.ActiveMoveToken != 0 && CanGather(Bindings[It]))
            {
                Target.DistanceToGoal = static_cast<float>(FVector::Dist(Transforms[It].GetTransform().GetLocation(), Target.Center));
                if (Target.DistanceToGoal <= Target.SlackRadius)
                {
                    Receipts.Complete(Move.ActiveMoveToken, Move.ActiveMoveTicket);
                }
            }
        }
    }, FMassEntityQuery::EParallelExecutionFlags::Force);

    const float DeltaTime = Context.GetDeltaTimeSeconds();
    Actions.ParallelForEachEntityChunk(Context, [&Receipts, DeltaTime](FMassExecutionContext& Chunk)
    {
        const auto Bindings = Chunk.GetFragmentView<FMassLuauFlowFragment>();
        auto States = Chunk.GetMutableFragmentView<FMassLuauFlowActionStateFragment>();
        for (auto It = Chunk.CreateEntityIterator(); It; ++It)
        {
            auto& Action = States[It];
            if (Action.ActiveActionToken != 0 && CanGather(Bindings[It]))
            {
                Action.ActionRemainingTime = FMath::Max(0.0f, Action.ActionRemainingTime - DeltaTime);
                if (Action.ActionRemainingTime <= 0.0f)
                {
                    Receipts.Complete(Action.ActiveActionToken, Action.ActiveActionTicket);
                }
            }
        }
    }, FMassEntityQuery::EParallelExecutionFlags::Force);

    if (Receipts.Failed())
    {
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
                        Batch.Instances.Add(Chunk.GetEntity(It), FVATMeshInstance{VAT});
                    }
                }
            }
        }
    });

    TArray<float> CustomFloats;
    for (auto& [Key, Batch] : MeshBatches)
    {
        const FMassISMCSharedData* Shared = Batch.MeshData->GetDataForKey(Key);
        UInstancedStaticMeshComponent* Component = Key.ResolveObjectPtr();
        if (!Shared || !IsValid(Component))
        {
            continue;
        }

        // Mass consumes a dense buffer in the transform update order, including shared meshes.
        const auto Updates = Shared->GetUpdateInstanceIds();
        if (!ensureMsgf(Shared->GetStaticMeshInstanceCustomFloats().IsEmpty(),
            TEXT("LuauFlow VAT needs its four custom floats on a Mass ISM without another custom data writer")))
        {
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
                CustomFloats.Append({VAT.RowIndex, VAT.StartTime, VAT.PlayRate, VAT.StateFlags});
            }
            FMassLODSignificanceRange MeshRange;
            MeshRange.ISMCSharedDataPtr = Batch.MeshData;
            MeshRange.StaticMeshRefs.Add(Key);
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
                    const float Values[] = {VAT.RowIndex, VAT.StartTime, VAT.PlayRate, VAT.StateFlags};
                    Component->SetCustomDataById(*Id, MakeArrayView(Values));
                }
            }
        }
    }
}
