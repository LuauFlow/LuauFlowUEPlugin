// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#include "LuauFlowMassAccessRegistry.h"

#include "LuauFlowMassTypes.h"
#include "LuauFlowRuntimeModule.h"

bool FLuauFlowMassAccessRegistry::Register(FMassFragmentAccessDesc Description)
{
    check(IsInGameThread());
    if (bFrozen)
    {
        UE_LOG(LogLuauFlow, Error, TEXT("LuauFlow Mass fragment access registration is frozen"));
        return false;
    }
    if (!Description.FragmentType || !UE::Mass::IsA<FMassFragment>(Description.FragmentType) ||
        (Description.Access != EMassFragmentAccess::ReadOnly && Description.Access != EMassFragmentAccess::ReadWrite) ||
        (Description.Scope != EMassFragmentAccessScope::Direct && Description.Scope != EMassFragmentAccessScope::Indirect))
    {
        return false;
    }
    for (FMassFragmentAccessDesc& Entry : Entries)
    {
        if (Entry.FragmentType == Description.FragmentType && Entry.Scope == Description.Scope)
        {
            if (Description.Access == EMassFragmentAccess::ReadWrite)
            {
                Entry.Access = Description.Access;
            }
            return true;
        }
    }
    Entries.Add(Description);
    return true;
}

void FLuauFlowMassAccessRegistry::Freeze()
{
    check(IsInGameThread());
    bFrozen = true;
}

void FLuauFlowMassAccessRegistry::UnfreezeForRebuild()
{
    check(IsInGameThread());
    bFrozen = false;
}

bool FLuauFlowMassAccessRegistry::Allows(const UScriptStruct& FragmentType, EMassFragmentAccessScope Scope,
    EMassFragmentAccess Access) const
{
    return bFrozen && Entries.ContainsByPredicate([&](const FMassFragmentAccessDesc& Entry)
    {
        return Entry.FragmentType == &FragmentType && Entry.Scope == Scope &&
            (Entry.Access == Access || Entry.Access == EMassFragmentAccess::ReadWrite);
    });
}

void FLuauFlowMassAccessRegistry::ConfigureRequirements(FMassFragmentRequirements& Requirements) const
{
    check(bFrozen);
    const UScriptStruct* BindingType = FMassLuauFlowFragment::StaticStruct();
    // A logical destroy dispatched in the phase can clear the visual binding fragment.
    Requirements.AddRequirement(BindingType, EMassFragmentAccess::ReadWrite, EMassFragmentPresence::All);
    for (const FMassFragmentAccessDesc& Entry : Entries)
    {
        if (Entry.Scope == EMassFragmentAccessScope::Indirect)
        {
            Requirements.AddIndirectFragmentRequirement(Entry.FragmentType, Entry.Access);
        }
        else if (Entry.FragmentType != BindingType)
        {
            Requirements.AddRequirement(Entry.FragmentType, Entry.Access, EMassFragmentPresence::Optional);
        }
    }
}
