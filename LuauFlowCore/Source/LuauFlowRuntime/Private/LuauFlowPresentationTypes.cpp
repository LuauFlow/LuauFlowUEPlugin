// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#include "LuauFlowPresentationTypes.h"

#include "LuauFlowRuntimeModule.h"
#include "Serialization/Archive.h"
#include "luauflow/runtime.hpp"

#include UE_INLINE_GENERATED_CPP_BY_NAME(LuauFlowPresentationTypes)

static_assert(std::is_trivially_copyable_v<FLuauFlowSyncedState>);
static_assert(STRUCT_OFFSET(FLuauFlowSyncedState, LookAt) == 8);

bool FLuauFlowSyncedState::NetSerialize(FArchive& Ar, UPackageMap*, bool& bOutSuccess)
{
    constexpr uint8 HasHighFlags = 1 << 0;
    constexpr uint8 HasStance = 1 << 1;
    constexpr uint8 HasActiveAction = 1 << 2;
    constexpr uint8 ReservedBit = 1 << 3;

    uint16 LowFlags = 0;
    uint16 HighFlags = 0;
    uint8 WireStance = 0;
    uint8 WireActionId = 0;
    uint8 WireActionCounter = 0;
    uint8 Header = 0;
    if (Ar.IsSaving())
    {
        LowFlags = static_cast<uint16>(StateFlags);
        HighFlags = static_cast<uint16>(StateFlags >> 16);
#if !UE_BUILD_SHIPPING
        if (Stance > 15)
        {
            UE_LOG(LogLuauFlow, Warning, TEXT("LuauFlow synced stance %u exceeds 15 and will be clamped"), Stance);
        }
#endif
        WireStance = FMath::Min<uint8>(Stance, 15);
        WireActionId = ActionId;
        WireActionCounter = ActionCounter;
        Header = (HighFlags ? HasHighFlags : 0) | (WireStance ? HasStance : 0) |
            (WireActionId ? HasActiveAction : 0);
    }

    Ar.SerializeBits(&Header, 4);
    Ar.SerializeBits(&LowFlags, 16);
    if (Header & HasHighFlags)
    {
        Ar.SerializeBits(&HighFlags, 16);
    }
    if (Header & HasStance)
    {
        Ar.SerializeBits(&WireStance, 4);
    }
    if (Header & HasActiveAction)
    {
        Ar.SerializeBits(&WireActionId, 8);
        Ar.SerializeBits(&WireActionCounter, 8);
    }

    bOutSuccess = !Ar.IsError() && (Header & ReservedBit) == 0;
    if (bOutSuccess && Ar.IsLoading())
    {
        StateFlags = (static_cast<uint32>(HighFlags) << 16) | LowFlags;
        Stance = WireStance;
        ActionId = WireActionId;
        ActionCounter = WireActionCounter;
        Reserved = 0;
        LookAt = {};
    }
    return true; // The payload contains no package-map references.
}

namespace
{
bool BuildCatalog(const TArray<FLuauFlowActionCatalogEntry>& Entries, lf::Runtime* Runtime,
    lf::ActionCatalog& OutCatalog, FString& OutError)
{
    struct FNamedEntry
    {
        std::string Name;
        const FLuauFlowActionCatalogEntry* Entry;
    };

    TArray<FNamedEntry> SortedEntries;
    SortedEntries.Reserve(Entries.Num());
    for (const FLuauFlowActionCatalogEntry& Entry : Entries)
    {
        const FTCHARToUTF8 Utf8(*Entry.ActionName, Entry.ActionName.Len());
        SortedEntries.Add({std::string(Utf8.Get(), Utf8.Length()), &Entry});
    }
    SortedEntries.Sort([](const FNamedEntry& A, const FNamedEntry& B)
    {
        return A.Name < B.Name;
    });

    lf::ActionCatalog Catalog;
    lf::NameId NextNameId = 1;
    for (const FNamedEntry& Named : SortedEntries)
    {
        const FLuauFlowActionCatalogEntry& Entry = *Named.Entry;
        const std::string_view Name = Named.Name;
        if (Name.empty() || Name.find('\0') != std::string_view::npos || Entry.ActionId == 0 ||
            !Catalog.Register({Runtime ? Runtime->InternName(Name) : NextNameId++, Entry.ActionId, Entry.DurationMs}, Name))
        {
            OutError = FString::Printf(TEXT("Invalid or duplicate action catalog entry '%s' (ActionId %u)"),
                *Entry.ActionName, Entry.ActionId);
            return false;
        }
    }
    Catalog.Freeze();
    OutCatalog = MoveTemp(Catalog);
    OutError.Reset();
    return true;
}
}

bool ULuauFlowActionCatalog::ExportTo(lf::Runtime& Runtime, lf::ActionCatalog& OutCatalog, FString& OutError) const
{
    check(IsInGameThread());
    return BuildCatalog(Entries, &Runtime, OutCatalog, OutError);
}

bool ULuauFlowActionCatalog::ComputeActionCatalogHash(uint64& OutHash, FString& OutError) const
{
    lf::ActionCatalog Catalog;
    if (!BuildCatalog(Entries, nullptr, Catalog, OutError))
    {
        return false;
    }
    OutHash = Catalog.ComputeHash();
    return true;
}
