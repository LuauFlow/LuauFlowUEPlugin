// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#pragma once

#include "MassRequirements.h"

enum class EMassFragmentAccessScope : uint8
{
    Direct,
    Indirect
};

struct LUAUFLOWMASS_API FMassFragmentAccessDesc
{
    const UScriptStruct* FragmentType = nullptr;
    EMassFragmentAccess Access = EMassFragmentAccess::ReadOnly;
    EMassFragmentAccessScope Scope = EMassFragmentAccessScope::Direct;
};

class LUAUFLOWMASS_API FLuauFlowMassAccessRegistry
{
public:
    bool Register(FMassFragmentAccessDesc Description);
    void Freeze();
    bool IsFrozen() const { return bFrozen; }
    TConstArrayView<FMassFragmentAccessDesc> GetEntries() const { return Entries; }
    bool Allows(const UScriptStruct& FragmentType, EMassFragmentAccessScope Scope, EMassFragmentAccess Access) const;
    void ConfigureRequirements(FMassFragmentRequirements& Requirements) const;

    // Call only after the old processing graph has been retired, with no active frame or workers.
    void UnfreezeForRebuild();

private:
    TArray<FMassFragmentAccessDesc> Entries;
    bool bFrozen = false;
};
