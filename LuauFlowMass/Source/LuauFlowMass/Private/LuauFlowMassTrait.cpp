// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#include "LuauFlowMassTrait.h"

#include "Engine/World.h"
#include "MassEntitySubsystem.h"
#include "MassEntityTemplateRegistry.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(LuauFlowMassTrait)

void UMassLuauFlowTrait::BuildTemplate(FMassEntityTemplateBuildContext& BuildContext, const UWorld& World) const
{
    UMassEntitySubsystem* Entities = World.GetSubsystem<UMassEntitySubsystem>();
    check(Entities);
    FMassEntityManager& Manager = Entities->GetMutableEntityManager();
    BuildContext.AddFragment<FMassLuauFlowFragment>();
    BuildContext.AddTag<FMassLuauFlowTag>();
    BuildContext.AddConstSharedFragment(Manager.GetOrCreateConstSharedFragment(Config));
}
