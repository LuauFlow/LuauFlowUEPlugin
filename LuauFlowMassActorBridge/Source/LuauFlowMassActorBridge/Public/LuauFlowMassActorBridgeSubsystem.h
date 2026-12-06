// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#pragma once

#include "LuauFlowPresentationTypes.h"
#include "Subsystems/WorldSubsystem.h"
#include "Templates/Function.h"
#include "Templates/SharedPointer.h"
#include "LuauFlowMassActorBridgeSubsystem.generated.h"

class AActor;
class ILuauFlowMassIntentExecutor;
struct FMassEntityHandle;

struct LUAUFLOWMASSACTORBRIDGE_API FLuauFlowMigrationResult
{
    FLuauFlowHandle NewHandle;
    uint16 NewEpoch = 0;
    bool bIssuedNewTicket = false;
    FLuauFlowActionTicket NewTicket;
    bool bHasPreviousState = false;
    FLuauFlowSyncedState PreviousState;
};

UCLASS()
class LUAUFLOWMASSACTORBRIDGE_API ULuauFlowMassActorBridgeSubsystem : public UWorldSubsystem
{
    GENERATED_BODY()

public:
    bool DoesSupportWorldType(EWorldType::Type WorldType) const override;

    // Call at a game-thread boundary outside Mass processing. The caller owns existing shells.
    // Policy and ticket queries are read-only. During commit, keep the world and both shells alive
    // and leave binding changes to the bridge and the migration bind/detach callbacks.
    bool MigrateMassToActor(FMassEntityHandle MassEntity, AActor* TargetActor,
        const FLuauFlowSyncedState* OptionalState, FLuauFlowMigrationResult& OutResult);

    // The factory returns a newly created Actor with automatic registration disabled.
    // The bridge destroys this Actor if the handoff fails before Rebind commits.
    bool MigrateMassToActor(FMassEntityHandle MassEntity, TFunctionRef<AActor*()> SpawnTargetActor,
        const FLuauFlowSyncedState* OptionalState, FLuauFlowMigrationResult& OutResult);

    // In HostLifecycleAuto, create an unbound target shell with FMassLuauFlowMigratingTag
    // to suppress automatic creation. A shell relinquished by MigrateMassToActor is also reusable.
    bool MigrateActorToMass(AActor* SourceActor, FMassEntityHandle TargetMassEntity, FName TargetExecutorId,
        TSharedPtr<ILuauFlowMassIntentExecutor> OptionalDirectExecutor, const FLuauFlowSyncedState* OptionalState,
        FLuauFlowMigrationResult& OutResult);

private:
    bool MigrateMassToActorInternal(FMassEntityHandle MassEntity, TFunctionRef<AActor*()> ResolveTargetActor,
        bool bOwnsTargetUntilCommit, const FLuauFlowSyncedState* OptionalState, FLuauFlowMigrationResult& OutResult);

    bool bMigrating = false;
};
