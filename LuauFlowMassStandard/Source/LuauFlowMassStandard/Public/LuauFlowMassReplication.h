// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#pragma once

#include "LuauFlowMassStandardTypes.h"
#include "MassClientBubbleHandler.h"
#include "MassClientBubbleInfoBase.h"
#include "MassReplicationProcessor.h"
#include "MassReplicationTransformHandlers.h"
#include "LuauFlowMassReplication.generated.h"

USTRUCT()
struct LUAUFLOWMASSSTANDARD_API FLuauFlowReplicatedAgent : public FReplicatedAgentBase
{
    GENERATED_BODY()

    UPROPERTY()
    FLuauFlowSyncedState State;

    UPROPERTY()
    FReplicatedAgentPositionYawData PositionYaw;

    FReplicatedAgentPositionYawData& GetReplicatedPositionYawDataMutable() { return PositionYaw; }
};

USTRUCT()
struct LUAUFLOWMASSSTANDARD_API FLuauFlowFastArrayItem : public FMassFastArrayItemBase
{
    GENERATED_BODY()

    using FReplicatedAgentType = FLuauFlowReplicatedAgent;

    FLuauFlowFastArrayItem() = default;
    FLuauFlowFastArrayItem(const FLuauFlowReplicatedAgent& InAgent, FMassReplicatedAgentHandle Handle)
        : FMassFastArrayItemBase(Handle), Agent(InAgent)
    {
    }

    UPROPERTY()
    FLuauFlowReplicatedAgent Agent;
};

class LUAUFLOWMASSSTANDARD_API FMassLuauFlowClientBubbleHandler : public TClientBubbleHandlerBase<FLuauFlowFastArrayItem>
{
public:
#if UE_REPLICATION_COMPILE_SERVER_CODE
    FMassReplicatedAgentHandle AddPresentationAgent(FMassEntityHandle Entity, FLuauFlowReplicatedAgent& Agent,
        const FLuauFlowSyncedState& State, const FTransform& Transform);
    void UpdatePresentationAgent(FMassReplicatedAgentHandle Handle, const FLuauFlowSyncedState& State,
        const FTransform& Transform);
#endif

protected:
#if UE_REPLICATION_COMPILE_CLIENT_CODE
    void PostReplicatedAdd(TArrayView<int32> AddedIndices, int32 FinalSize) override;
    void PostReplicatedChange(TArrayView<int32> ChangedIndices, int32 FinalSize) override;

private:
    void ApplyAgent(const FMassEntityView& Entity, const FLuauFlowReplicatedAgent& Agent, bool bInitial) const;
#endif
};

USTRUCT()
struct LUAUFLOWMASSSTANDARD_API FMassLuauFlowClientBubbleSerializer : public FMassClientBubbleSerializerBase
{
    GENERATED_BODY()

    FMassLuauFlowClientBubbleSerializer();
    bool NetDeltaSerialize(FNetDeltaSerializeInfo& DeltaParams);

    FMassLuauFlowClientBubbleHandler Bubble;

private:
    UPROPERTY(Transient)
    TArray<FLuauFlowFastArrayItem> Agents;
};

template<>
struct TStructOpsTypeTraits<FMassLuauFlowClientBubbleSerializer>
    : public TStructOpsTypeTraitsBase2<FMassLuauFlowClientBubbleSerializer>
{
    enum { WithNetDeltaSerializer = true, WithCopy = false };
};

UCLASS()
class LUAUFLOWMASSSTANDARD_API AMassLuauFlowClientBubbleInfo : public AMassClientBubbleInfoBase
{
    GENERATED_BODY()

public:
    AMassLuauFlowClientBubbleInfo(const FObjectInitializer& ObjectInitializer);
    FMassLuauFlowClientBubbleSerializer& GetSerializer() { return Serializer; }

protected:
    void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

private:
    UPROPERTY(Replicated, Transient)
    FMassLuauFlowClientBubbleSerializer Serializer;
};

UCLASS()
class LUAUFLOWMASSSTANDARD_API UMassLuauFlowReplicator : public UMassReplicatorBase
{
    GENERATED_BODY()

public:
    void AddRequirements(FMassEntityQuery& EntityQuery) override;
    void ProcessClientReplication(FMassExecutionContext& Context, FMassReplicationContext& ReplicationContext) override;
};
