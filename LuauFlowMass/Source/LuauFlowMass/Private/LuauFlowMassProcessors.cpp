// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#include "LuauFlowMassProcessors.h"

#include "Engine/World.h"
#include "LuauFlowMassSubsystem.h"
#include "LuauFlowSubsystem.h"
#include "MassEntityManager.h"
#include "MassExecutionContext.h"
#include "MassSignalSubsystem.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(LuauFlowMassProcessors)

namespace
{
ULuauFlowMassSubsystem* GetMassFlow(FMassEntityManager& Manager)
{
    UWorld* World = Manager.GetWorld();
    return World ? World->GetSubsystem<ULuauFlowMassSubsystem>() : nullptr;
}

void ConfigureLifecycleQuery(FMassEntityQuery& Query)
{
    Query.AddRequirement<FMassLuauFlowFragment>(EMassFragmentAccess::ReadWrite);
    Query.AddTagRequirement<FMassLuauFlowTag>(EMassFragmentPresence::All);
    Query.AddTagRequirement<FMassLuauFlowMigratingTag>(EMassFragmentPresence::None);
}
}

UMassLuauFlowStepProcessor::UMassLuauFlowStepProcessor() : AccessQuery(*this)
{
    bRequiresGameThreadExecution = true;
    bAggregateRequirements = true;
    QueryBasedPruning = EMassQueryBasedPruning::Never;
    ProcessingPhase = EMassProcessingPhase::PrePhysics;
    ExecutionFlags = static_cast<uint8>(EProcessorExecutionFlags::All);
    ExecutionOrder.ExecuteAfter.Add(TEXT("MassLuauFlowGatherProcessor"));
    ExecutionOrder.ExecuteAfter.Add(TEXT("MassLuauFlowSignalProcessor"));
    ExecutionOrder.ExecuteBefore.Add(TEXT("Movement"));
}

void UMassLuauFlowStepProcessor::ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager)
{
    if (ULuauFlowMassSubsystem* Mass = GetMassFlow(EntityManager.Get()))
    {
        Mass->AccessRegistry.Freeze();
        Mass->AccessRegistry.ConfigureRequirements(AccessQuery);
    }
    else
    {
        AccessQuery.AddRequirement<FMassLuauFlowFragment>(EMassFragmentAccess::ReadOnly);
    }
}

UMassLuauFlowSpawnObserver::UMassLuauFlowSpawnObserver() : Entities(*this)
{
    bRequiresGameThreadExecution = true;
    ExecutionFlags = static_cast<int32>(EProcessorExecutionFlags::AllNetModes);
    ObservedTypes.Add(FMassLuauFlowTag::StaticStruct());
    ObservedOperations = EMassObservedOperationFlags::Add;
}

void UMassLuauFlowSpawnObserver::ConfigureQueries(const TSharedRef<FMassEntityManager>&)
{
    ConfigureLifecycleQuery(Entities);
    Entities.AddConstSharedRequirement<FMassLuauFlowConfigSharedFragment>();
}

void UMassLuauFlowSpawnObserver::Execute(FMassEntityManager& EntityManager, FMassExecutionContext& Context)
{
    if (ULuauFlowMassSubsystem* Mass = GetMassFlow(EntityManager))
    {
        Entities.ForEachEntityChunk(Context, [Mass](FMassExecutionContext& Chunk)
        {
            const auto& Config = Chunk.GetConstSharedFragment<FMassLuauFlowConfigSharedFragment>();
            auto Fragments = Chunk.GetMutableFragmentView<FMassLuauFlowFragment>();
            for (int32 Index = 0; Index < Chunk.GetNumEntities(); ++Index)
            {
                Mass->ObserveSpawn(Chunk.GetEntity(Index), Fragments[Index], Config);
            }
        });
    }
}

UMassLuauFlowDespawnObserver::UMassLuauFlowDespawnObserver() : Entities(*this)
{
    bRequiresGameThreadExecution = true;
    ExecutionFlags = static_cast<int32>(EProcessorExecutionFlags::AllNetModes);
    ObservedTypes.Add(FMassLuauFlowTag::StaticStruct());
    ObservedOperations = EMassObservedOperationFlags::Remove;
}

void UMassLuauFlowDespawnObserver::ConfigureQueries(const TSharedRef<FMassEntityManager>&)
{
    ConfigureLifecycleQuery(Entities);
}

void UMassLuauFlowDespawnObserver::Execute(FMassEntityManager& EntityManager, FMassExecutionContext& Context)
{
    if (ULuauFlowMassSubsystem* Mass = GetMassFlow(EntityManager))
    {
        Entities.ForEachEntityChunk(Context, [Mass](FMassExecutionContext& Chunk)
        {
            auto Fragments = Chunk.GetMutableFragmentView<FMassLuauFlowFragment>();
            for (int32 Index = 0; Index < Chunk.GetNumEntities(); ++Index)
            {
                Mass->ObserveDespawn(Chunk.GetEntity(Index), Fragments[Index]);
            }
        });
    }
}

UMassLuauFlowSignalProcessor::UMassLuauFlowSignalProcessor()
{
    bRequiresGameThreadExecution = true;
    ProcessingPhase = EMassProcessingPhase::PrePhysics;
    ExecutionFlags = static_cast<uint8>(EProcessorExecutionFlags::AllNetModes);
}

FName UMassLuauFlowSignalProcessor::GetWakeSignalName()
{
    static const FName Name(TEXT("LuauFlow.Wake"));
    return Name;
}

void UMassLuauFlowSignalProcessor::InitializeInternal(UObject& Owner, const TSharedRef<FMassEntityManager>& Manager)
{
    Super::InitializeInternal(Owner, Manager);
    if (UMassSignalSubsystem* Signals = UWorld::GetSubsystem<UMassSignalSubsystem>(Manager->GetWorld()))
    {
        SubscribeToSignal(*Signals, GetWakeSignalName());
    }
}

void UMassLuauFlowSignalProcessor::ConfigureQueries(const TSharedRef<FMassEntityManager>&)
{
    EntityQuery.AddRequirement<FMassLuauFlowFragment>(EMassFragmentAccess::ReadOnly);
    EntityQuery.AddTagRequirement<FMassLuauFlowTag>(EMassFragmentPresence::All);
    EntityQuery.AddTagRequirement<FMassLuauFlowMigratingTag>(EMassFragmentPresence::None);
}

void UMassLuauFlowSignalProcessor::SignalEntities(FMassEntityManager& EntityManager, FMassExecutionContext& Context,
    FMassSignalNameLookup&)
{
    check(IsInGameThread());
    UWorld* World = EntityManager.GetWorld();
    ULuauFlowSubsystem* Flow = UWorld::GetSubsystem<ULuauFlowSubsystem>(World);
    if (!Flow || Flow->GetVMState() != ELuauFlowVMState::Running || Flow->IsDeterministicExecution())
    {
        return;
    }

    const uint64 RuntimeId = Flow->GetRuntime()->GetRuntimeId();
    if (RuntimeId != NameRuntimeId)
    {
        NameRuntimeId = RuntimeId;
        ScriptWakeName = Flow->InternName(TEXT("MassWake"));
    }
    const lf::gen::Core::Signal Signal{ScriptWakeName, 0, {}};
    EntityQuery.ForEachEntityChunk(Context, [&](FMassExecutionContext& Chunk)
    {
        if (Flow->GetVMState() != ELuauFlowVMState::Running)
        {
            return;
        }
        for (const auto& Fragment : Chunk.GetFragmentView<FMassLuauFlowFragment>())
        {
            if (Fragment.Handle.IsValid() &&
                Flow->WriteInboundRaw(Signal.MessageId, Fragment.Handle, &Signal, Signal.WireSize) != lf::BufferStatus::Ok)
            {
                Flow->FaultRuntime(TEXT("LuauFlow Mass could not queue a wake signal"));
                return;
            }
        }
    });
}
