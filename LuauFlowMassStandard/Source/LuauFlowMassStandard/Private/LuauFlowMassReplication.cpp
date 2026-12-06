// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#include "LuauFlowMassReplication.h"

#include "MassExecutionContext.h"
#include "Net/UnrealNetwork.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(LuauFlowMassReplication)

#if UE_REPLICATION_COMPILE_SERVER_CODE
namespace
{
FLuauFlowSyncedState GetWireState(const FLuauFlowSyncedState& State)
{
    // Match FLuauFlowSyncedState::NetSerialize so local-only fields cannot dirty a bubble.
    FLuauFlowSyncedState WireState;
    WireState.StateFlags = State.StateFlags;
    WireState.Stance = FMath::Min<uint8>(State.Stance, 15);
    WireState.ActionId = State.ActionId;
    WireState.ActionCounter = State.ActionId != 0 ? State.ActionCounter : 0;
    return WireState;
}
}

FMassReplicatedAgentHandle FMassLuauFlowClientBubbleHandler::AddPresentationAgent(FMassEntityHandle Entity,
    FLuauFlowReplicatedAgent& Agent, const FLuauFlowSyncedState& State, const FTransform& Transform)
{
    Agent.State = GetWireState(State);
    Agent.PositionYaw.SetPosition(Transform.GetLocation());
    Agent.PositionYaw.SetYaw(static_cast<float>(FMath::DegreesToRadians(Transform.Rotator().Yaw)));
    return AddAgent(Entity, Agent);
}

void FMassLuauFlowClientBubbleHandler::UpdatePresentationAgent(FMassReplicatedAgentHandle Handle,
    const FLuauFlowSyncedState& State, const FTransform& Transform)
{
    FLuauFlowFastArrayItem& Item = GetAgentItem(Handle);
    const FLuauFlowSyncedState NewState = GetWireState(State);
    const FLuauFlowSyncedState& Previous = Item.Agent.State;
    if (Previous.StateFlags != NewState.StateFlags || Previous.Stance != NewState.Stance ||
        Previous.ActionId != NewState.ActionId || Previous.ActionCounter != NewState.ActionCounter)
    {
        Item.Agent.State = NewState;
        MarkItemDirty(Item);
    }

    TMassClientBubbleTransformHandler<FLuauFlowFastArrayItem>(*this).SetBubblePositionYawFromTransform(Handle, Transform);
}
#endif

#if UE_REPLICATION_COMPILE_CLIENT_CODE
void FMassLuauFlowClientBubbleHandler::ApplyAgent(const FMassEntityView& Entity,
    const FLuauFlowReplicatedAgent& Agent, bool bInitial) const
{
    if (Entity.HasTag<FMassLuauFlowPresentationTag>())
    {
        Entity.GetFragmentData<FMassLuauFlowSyncedStateFragment>().ApplyState(
            Agent.State, static_cast<float>(GetWorld()->GetTimeSeconds()), bInitial);
        TMassClientBubbleTransformHandler<FLuauFlowFastArrayItem>::SetModifiedEntityData(Entity, Agent.PositionYaw);
    }
}

void FMassLuauFlowClientBubbleHandler::PostReplicatedAdd(TArrayView<int32> AddedIndices, int32)
{
    const auto AddRequirements = [](FMassEntityQuery& Query)
    {
        Query.AddTagRequirement<FMassLuauFlowPresentationTag>(EMassFragmentPresence::All);
        Query.AddRequirement<FMassLuauFlowSyncedStateFragment>(EMassFragmentAccess::ReadWrite);
        Query.AddRequirement<FTransformFragment>(EMassFragmentAccess::ReadWrite);
    };
    const auto CacheViews = [](FMassExecutionContext&) {};
    const auto Spawn = [this](const FMassEntityView& Entity, const FLuauFlowReplicatedAgent& Agent, int32)
    {
        ApplyAgent(Entity, Agent, true);
    };
    const auto Modify = [this](const FMassEntityView& Entity, const FLuauFlowReplicatedAgent& Agent)
    {
        ApplyAgent(Entity, Agent, false);
    };
    PostReplicatedAddHelper(AddedIndices, AddRequirements, CacheViews, Spawn, Modify);
}

void FMassLuauFlowClientBubbleHandler::PostReplicatedChange(TArrayView<int32> ChangedIndices, int32)
{
    PostReplicatedChangeHelper(ChangedIndices, [this](const FMassEntityView& Entity, const FLuauFlowReplicatedAgent& Agent)
    {
        ApplyAgent(Entity, Agent, false);
    });
}
#endif

FMassLuauFlowClientBubbleSerializer::FMassLuauFlowClientBubbleSerializer()
{
    Bubble.Initialize(Agents, *this);
}

bool FMassLuauFlowClientBubbleSerializer::NetDeltaSerialize(FNetDeltaSerializeInfo& DeltaParams)
{
    return FastArrayDeltaSerialize<FLuauFlowFastArrayItem, FMassLuauFlowClientBubbleSerializer>(Agents, DeltaParams, *this);
}

AMassLuauFlowClientBubbleInfo::AMassLuauFlowClientBubbleInfo(const FObjectInitializer& ObjectInitializer)
    : Super(ObjectInitializer)
{
    Serializers.Add(&Serializer);
}

void AMassLuauFlowClientBubbleInfo::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
    Super::GetLifetimeReplicatedProps(OutLifetimeProps);
    DOREPLIFETIME(AMassLuauFlowClientBubbleInfo, Serializer);
}

void UMassLuauFlowReplicator::AddRequirements(FMassEntityQuery& EntityQuery)
{
    EntityQuery.AddTagRequirement<FMassLuauFlowPresentationTag>(EMassFragmentPresence::All);
    EntityQuery.AddRequirement<FMassLuauFlowSyncedStateFragment>(EMassFragmentAccess::ReadOnly);
    EntityQuery.AddRequirement<FTransformFragment>(EMassFragmentAccess::ReadOnly);
}

void UMassLuauFlowReplicator::ProcessClientReplication(FMassExecutionContext& Context, FMassReplicationContext& ReplicationContext)
{
#if UE_REPLICATION_COMPILE_SERVER_CODE
    const auto GetBubble = [](FMassExecutionContext& Chunk, FMassClientHandle Client) -> FMassLuauFlowClientBubbleHandler&
    {
        return Chunk.GetMutableSharedFragment<FMassReplicationSharedFragment>()
            .GetTypedClientBubbleInfoChecked<AMassLuauFlowClientBubbleInfo>(Client).GetSerializer().Bubble;
    };
    const auto Add = [&GetBubble](FMassExecutionContext& Chunk, int32 Index, FLuauFlowReplicatedAgent& Agent,
        FMassClientHandle Client)
    {
        return GetBubble(Chunk, Client).AddPresentationAgent(Chunk.GetEntity(Index), Agent,
            Chunk.GetFragmentView<FMassLuauFlowSyncedStateFragment>()[Index].SyncedState,
            Chunk.GetFragmentView<FTransformFragment>()[Index].GetTransform());
    };
    const auto Modify = [&GetBubble](FMassExecutionContext& Chunk, int32 Index, EMassLOD::Type, double,
        FMassReplicatedAgentHandle Handle, FMassClientHandle Client)
    {
        GetBubble(Chunk, Client).UpdatePresentationAgent(Handle,
            Chunk.GetFragmentView<FMassLuauFlowSyncedStateFragment>()[Index].SyncedState,
            Chunk.GetFragmentView<FTransformFragment>()[Index].GetTransform());
    };
    const auto Remove = [&GetBubble](FMassExecutionContext& Chunk, FMassReplicatedAgentHandle Handle, FMassClientHandle Client)
    {
        GetBubble(Chunk, Client).RemoveAgentChecked(Handle);
    };
    CalculateClientReplication<FLuauFlowFastArrayItem>(Context, ReplicationContext, [](FMassExecutionContext&) {}, Add, Modify, Remove);
#endif
}
