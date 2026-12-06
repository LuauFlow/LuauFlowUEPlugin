// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#pragma once

#include "LuauFlowMassTypes.h"
#include "MassEntityTraitBase.h"
#include "LuauFlowMassTrait.generated.h"

UCLASS(EditInlineNew, CollapseCategories, meta = (DisplayName = "LuauFlow Script"))
class LUAUFLOWMASS_API UMassLuauFlowTrait : public UMassEntityTraitBase
{
    GENERATED_BODY()

public:
    UPROPERTY(EditAnywhere, Category = LuauFlow, meta = (ShowOnlyInnerProperties))
    FMassLuauFlowConfigSharedFragment Config;

    void BuildTemplate(FMassEntityTemplateBuildContext& BuildContext, const UWorld& World) const override;
};
