// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#pragma once

#include "LuauFlowPresentationTypes.h"
#include "MassEntityTypes.h"
#include "LuauFlowMassStandardTypes.generated.h"

USTRUCT()
struct LUAUFLOWMASSSTANDARD_API FMassLuauFlowStandardMoveFragment : public FMassFragment
{
    GENERATED_BODY()

    uint32 ActiveMoveToken = 0;
    FLuauFlowActionTicket ActiveMoveTicket;
};

USTRUCT()
struct LUAUFLOWMASSSTANDARD_API FMassLuauFlowStandardMoveTag : public FMassTag
{
    GENERATED_BODY()
};

USTRUCT()
struct LUAUFLOWMASSSTANDARD_API FMassLuauFlowStandardMoveSettings : public FMassConstSharedFragment
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, Category = Movement)
    bool bDirectSteering = true;

    // Indexed by the protocol's SpeedMode. Unconfigured modes use DefaultDesiredSpeed.
    UPROPERTY(EditAnywhere, Category = Movement)
    TArray<float> SpeedByMode;
};

USTRUCT()
struct LUAUFLOWMASSSTANDARD_API FMassLuauFlowSyncedStateFragment : public FMassFragment
{
    GENERATED_BODY()

    FLuauFlowSyncedState SyncedState;
    float ActionStartTime = 0.0f;

    void ApplyState(const FLuauFlowSyncedState& State, float WorldTime, bool bInitial = false);
};

USTRUCT()
struct LUAUFLOWMASSSTANDARD_API FMassLuauFlowActionStateFragment : public FMassFragment
{
    GENERATED_BODY()

    uint32 ActiveActionToken = 0;
    FLuauFlowActionTicket ActiveActionTicket;
    float ActionRemainingTime = 0.0f;
    float PlayRate = 1.0f;
    uint8 CurrentActionId = 0;
};

USTRUCT()
struct LUAUFLOWMASSSTANDARD_API FMassLuauFlowPresentationTag : public FMassTag
{
    GENERATED_BODY()
};

USTRUCT()
struct LUAUFLOWMASSSTANDARD_API FLuauFlowMassActionTableEntry
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, Category = VAT, meta = (ClampMin = "0"))
    float Duration = 0.0f;

    UPROPERTY(EditAnywhere, Category = VAT, meta = (ClampMin = "0"))
    int32 VATRowIndex = 0;
};

UCLASS()
class LUAUFLOWMASSSTANDARD_API ULuauFlowMassActionTable : public UPrimaryDataAsset
{
    GENERATED_BODY()

public:
    UPROPERTY(EditAnywhere, Category = VAT)
    TObjectPtr<ULuauFlowActionCatalog> ActionCatalog;

    UPROPERTY(EditAnywhere, Category = VAT)
    TMap<uint8, FLuauFlowMassActionTableEntry> Actions;

    const FLuauFlowMassActionTableEntry* FindAction(uint8 ActionId) const;
};

USTRUCT()
struct LUAUFLOWMASSSTANDARD_API FMassLuauFlowPresentationSettings : public FMassConstSharedFragment
{
    GENERATED_BODY()

    UPROPERTY()
    TObjectPtr<ULuauFlowMassActionTable> ActionTable;

    UPROPERTY()
    int32 IdleVATRowIndex = 0;
};

struct LUAUFLOWMASSSTANDARD_API FLuauFlowMassVATData
{
    float RowIndex = 0.0f;
    float StartTime = 0.0f;
    float PlayRate = 1.0f;
    float StateFlags = 0.0f;

    static FLuauFlowMassVATData FromState(const FMassLuauFlowSyncedStateFragment& State,
        const FMassLuauFlowActionStateFragment& Action, const FMassLuauFlowPresentationSettings& Settings);
};
