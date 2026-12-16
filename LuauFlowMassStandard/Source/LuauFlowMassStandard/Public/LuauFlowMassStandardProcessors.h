// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#pragma once

#include "MassEntityQuery.h"
#include <atomic>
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

#if WITH_DEV_AUTOMATION_TESTS
    // Borrowed for one synchronous processor invocation. Timed runs leave this null.
    struct FScanCounts
    {
        std::atomic<int32> Movement{0};
        std::atomic<int32> Actions{0};
        uint32 RouteRebuilds = 0;
    };
    FScanCounts* ScanCounts = nullptr;
#endif

protected:
    void ConfigureQueries(const TSharedRef<FMassEntityManager>& EntityManager) override;
    void Execute(FMassEntityManager& EntityManager, FMassExecutionContext& Context) override;

private:
    struct FRouteCache;
    TSharedPtr<FRouteCache> Routes;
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
