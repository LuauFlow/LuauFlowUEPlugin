// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#pragma once

#include "Engine/DataAsset.h"
#include "LuauFlowActionSet.generated.h"

class UAnimMontage;

UCLASS(BlueprintType)
class LUAUFLOWACTOR_API ULuauFlowActionSet : public UPrimaryDataAsset
{
    GENERATED_BODY()

public:
    UPROPERTY(EditAnywhere, Category = "Actions")
    TMap<uint8, TObjectPtr<UAnimMontage>> Montages;

    UPROPERTY(EditAnywhere, Category = "Actions", meta = (ClampMin = "0"))
    float BlendOutTime = 0.15f;

    UPROPERTY(EditAnywhere, Category = "Actions", meta = (ClampMin = "0.01"))
    float PlayRate = 1.0f;

    UAnimMontage* FindMontage(uint8 ActionId) const;
};
