// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#pragma once

#include "LuauFlowStepDriver.h"
#include "MassEntityQuery.h"
#include "MassObserverProcessor.h"
#include "MassSignalProcessorBase.h"
#include "LuauFlowMassProcessors.generated.h"

UCLASS()
class LUAUFLOWMASS_API UMassLuauFlowStepProcessor : public UMassProcessor
{
    GENERATED_BODY()

public:
    UMassLuauFlowStepProcessor();

protected:
    void ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager) override;
    void Execute(FMassEntityManager& EntityManager, FMassExecutionContext& Context) override;

private:
    FMassEntityQuery AccessQuery;
    TArray<FLuauFlowPendingExternalFrame> ExternalFrames;
};

UCLASS()
class LUAUFLOWMASS_API UMassLuauFlowSpawnObserver : public UMassObserverProcessor
{
    GENERATED_BODY()

public:
    UMassLuauFlowSpawnObserver();

protected:
    void ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager) override;
    void Execute(FMassEntityManager& EntityManager, FMassExecutionContext& Context) override;

private:
    FMassEntityQuery Entities;
};

UCLASS()
class LUAUFLOWMASS_API UMassLuauFlowDespawnObserver : public UMassObserverProcessor
{
    GENERATED_BODY()

public:
    UMassLuauFlowDespawnObserver();

protected:
    void ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager) override;
    void Execute(FMassEntityManager& EntityManager, FMassExecutionContext& Context) override;

private:
    FMassEntityQuery Entities;
};

UCLASS()
class LUAUFLOWMASS_API UMassLuauFlowSignalProcessor : public UMassSignalProcessorBase
{
    GENERATED_BODY()

public:
    UMassLuauFlowSignalProcessor();

    // Send with UMassSignalSubsystem. The Luau Signal name is MassWake.
    static FName GetWakeSignalName();

protected:
    void InitializeInternal(UObject& Owner, const TSharedRef<FMassEntityManager>& EntityManager) override;
    void ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager) override;
    void SignalEntities(FMassEntityManager& EntityManager, FMassExecutionContext& Context,
        FMassSignalNameLookup& EntitySignals) override;

private:
    uint64 NameRuntimeId = 0;
    uint32 ScriptWakeName = 0;
};
