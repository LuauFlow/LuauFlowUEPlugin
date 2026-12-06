// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#pragma once

#include "Engine/DataAsset.h"
#include "LuauFlowTypes.h"
#include "LuauFlowPresentationTypes.generated.h"

class UPackageMap;
namespace lf
{
class ActionCatalog;
class Runtime;
}

USTRUCT()
struct LUAUFLOWRUNTIME_API FLuauFlowSyncedState
{
    GENERATED_BODY()

    UPROPERTY()
    uint32 StateFlags = 0;

    UPROPERTY()
    uint8 Stance = 0;

    UPROPERTY()
    uint8 ActionId = 0;

    UPROPERTY()
    uint8 ActionCounter = 0;

    UPROPERTY()
    uint8 Reserved = 0;

    UPROPERTY()
    FLuauFlowHandle LookAt;

    bool NetSerialize(FArchive& Ar, UPackageMap* Map, bool& bOutSuccess);
};

static_assert(sizeof(FLuauFlowSyncedState) == 16);

template <>
struct TStructOpsTypeTraits<FLuauFlowSyncedState> : TStructOpsTypeTraitsBase2<FLuauFlowSyncedState>
{
    enum { WithNetSerializer = true };
};

USTRUCT()
struct FLuauFlowActionCatalogEntry
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, Category = "Action")
    FString ActionName;

    UPROPERTY(EditAnywhere, Category = "Action", meta = (ClampMin = "1"))
    uint8 ActionId = 0;

    UPROPERTY(EditAnywhere, Category = "Action")
    uint32 DurationMs = 0;
};

UCLASS()
class LUAUFLOWRUNTIME_API ULuauFlowActionCatalog : public UPrimaryDataAsset
{
    GENERATED_BODY()

public:
    UPROPERTY(EditAnywhere, Category = "Actions")
    TArray<FLuauFlowActionCatalogEntry> Entries;

    // Exports a frozen snapshot with names interned in the destination runtime.
    bool ExportTo(lf::Runtime& Runtime, lf::ActionCatalog& OutCatalog, FString& OutError) const;
    bool ComputeActionCatalogHash(uint64& OutHash, FString& OutError) const;
};
