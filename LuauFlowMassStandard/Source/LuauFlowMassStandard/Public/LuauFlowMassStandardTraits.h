// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#pragma once

#include "LuauFlowMassStandardTypes.h"
#include "MassEntityTraitBase.h"
#include "MassMovementFragments.h"
#include "MassReplicationFragments.h"
#include "StructUtils/InstancedStruct.h"
#include "LuauFlowMassStandardTraits.generated.h"

UCLASS(EditInlineNew, CollapseCategories, meta = (DisplayName = "LuauFlow Standard Movement"))
class LUAUFLOWMASSSTANDARD_API UMassLuauFlowStandardMoveTrait : public UMassEntityTraitBase
{
    GENERATED_BODY()

public:
    UPROPERTY(EditAnywhere, Category = Movement, meta = (ShowOnlyInnerProperties))
    FMassMovementParameters Movement;

    UPROPERTY(EditAnywhere, Category = Movement, meta = (ShowOnlyInnerProperties))
    FMassLuauFlowStandardMoveSettings Steering;

    void BuildTemplate(FMassEntityTemplateBuildContext& BuildContext, const UWorld& World) const override;
};

UCLASS(EditInlineNew, CollapseCategories, meta = (DisplayName = "LuauFlow VAT Presentation"))
class LUAUFLOWMASSSTANDARD_API UMassLuauFlowPresentationTrait : public UMassEntityTraitBase
{
    GENERATED_BODY()

public:
    UPROPERTY(EditAnywhere, Category = VAT)
    TObjectPtr<ULuauFlowMassActionTable> ActionTable;

    UPROPERTY(EditAnywhere, Category = VAT)
    int32 IdleVATRowIndex = 0;

    /** Existing four-float materials only. All entities sharing an ISM must use the same layout. */
    UPROPERTY(EditAnywhere, Category = VAT)
    bool bUseLegacyVATLayout = false;

    UPROPERTY(EditAnywhere, Category = Replication)
    bool bEnableBubbleReplication = false;

    UPROPERTY(EditAnywhere, Category = Replication, meta = (EditCondition = "bEnableBubbleReplication", StructTypeConst))
    TInstancedStruct<FMassReplicationParameters> Replication = TInstancedStruct<FMassReplicationParameters>::Make();

    void BuildTemplate(FMassEntityTemplateBuildContext& BuildContext, const UWorld& World) const override;
};
