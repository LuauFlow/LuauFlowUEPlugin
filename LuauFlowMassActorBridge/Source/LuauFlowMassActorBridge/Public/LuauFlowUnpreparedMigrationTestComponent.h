// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#pragma once

#include "Components/ActorComponent.h"
#include "LuauFlowMigrationTarget.h"
#include "LuauFlowUnpreparedMigrationTestComponent.generated.h"

#if WITH_TESTS

UCLASS(MinimalAPI, NotBlueprintable, Transient)
class ULuauFlowUnpreparedMigrationTestComponent final : public UActorComponent, public ILuauFlowMigrationTarget
{
    GENERATED_BODY()

public:
    void BindMigratedHandle(FLuauFlowHandle, uint16, const FLuauFlowSyncedState*) override { bWasBound = true; }
    void DetachForMigration(FLuauFlowHandle&, bool&, FLuauFlowSyncedState&) override {}

    bool bWasBound = false;
};

#endif // WITH_TESTS
