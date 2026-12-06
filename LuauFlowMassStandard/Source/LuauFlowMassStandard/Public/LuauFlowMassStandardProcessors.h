// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#pragma once

#include "MassEntityQuery.h"
#include "MassProcessor.h"
#include "LuauFlowMassStandardProcessors.generated.h"

UCLASS()
class LUAUFLOWMASSSTANDARD_API UMassLuauFlowStandardSteerProcessor : public UMassProcessor
{
    GENERATED_BODY()

public:
    UMassLuauFlowStandardSteerProcessor();

protected:
    void ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager) override;
    void Execute(FMassEntityManager& EntityManager, FMassExecutionContext& Context) override;

private:
    FMassEntityQuery Entities;
};

UCLASS()
class LUAUFLOWMASSSTANDARD_API UMassLuauFlowDespawnFreezeProcessor : public UMassProcessor
{
    GENERATED_BODY()

public:
    UMassLuauFlowDespawnFreezeProcessor();

protected:
    void ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager) override;
    void Execute(FMassEntityManager& EntityManager, FMassExecutionContext& Context) override;

private:
    FMassEntityQuery Entities;
};

UCLASS()
class LUAUFLOWMASSSTANDARD_API UMassLuauFlowGatherProcessor : public UMassProcessor
{
    GENERATED_BODY()

public:
    UMassLuauFlowGatherProcessor();

    // Other `InboundStaging` producers must use a disjoint range when Gather is active.
    static constexpr uint32 FirstReceiptShard = 16;
    static constexpr uint32 ReceiptShardCount = 16;

protected:
    void ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager) override;
    void Execute(FMassEntityManager& EntityManager, FMassExecutionContext& Context) override;

private:
    FMassEntityQuery Movement;
    FMassEntityQuery Actions;
};

UCLASS()
class LUAUFLOWMASSSTANDARD_API UMassLuauFlowVisualizationProcessor : public UMassProcessor
{
    GENERATED_BODY()

public:
    UMassLuauFlowVisualizationProcessor();

protected:
    void ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager) override;
    void Execute(FMassEntityManager& EntityManager, FMassExecutionContext& Context) override;

private:
    FMassEntityQuery Entities;
};
