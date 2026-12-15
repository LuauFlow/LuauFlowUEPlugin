// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#pragma once

#include "LuauFlowTypes.h"
#include "MassEntityTypes.h"
#include "LuauFlowMassTypes.generated.h"

USTRUCT()
struct LUAUFLOWMASS_API FMassLuauFlowFragment : public FMassFragment
{
    GENERATED_BODY()

    static constexpr uint8 Spawned = 1 << 0;
    static constexpr uint8 PendingMigration = 1 << 1;
    static constexpr uint8 PendingDespawn = 1 << 2;

    UPROPERTY(Transient)
    FLuauFlowHandle Handle;

    UPROPERTY(Transient)
    uint32 RuntimeKey = 0;

    UPROPERTY(Transient)
    uint64 RuntimeId = 0;

    UPROPERTY(Transient)
    uint16 HostEpoch = 0;

    UPROPERTY(Transient)
    uint8 Flags = 0;
};

USTRUCT()
struct LUAUFLOWMASS_API FMassLuauFlowConfigSharedFragment : public FMassConstSharedFragment
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, Category = LuauFlow)
    FString ScriptModule;

    UPROPERTY(EditAnywhere, Category = LuauFlow)
    uint32 RuntimeKey = 0;

    UPROPERTY(EditAnywhere, Category = LuauFlow)
    FName ExecutorId;

    UPROPERTY(EditAnywhere, Category = LuauFlow)
    uint32 SpawnFlags = 0;

    UPROPERTY(EditAnywhere, Category = LuauFlow)
    float DecisionThrottleInterval = 0.0f;
};

USTRUCT()
struct LUAUFLOWMASS_API FMassLuauFlowTag : public FMassTag
{
    GENERATED_BODY()
};

USTRUCT()
struct LUAUFLOWMASS_API FMassLuauFlowMigratingTag : public FMassTag
{
    GENERATED_BODY()
};
