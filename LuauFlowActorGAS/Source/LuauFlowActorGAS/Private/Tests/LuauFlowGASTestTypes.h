// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#pragma once

#include "Abilities/GameplayAbility.h"
#include "AttributeSet.h"
#include "GameplayAbilitySpec.h"
#include "GameplayEffect.h"
#include "LuauFlowGASTestTypes.generated.h"

UCLASS(Transient, NotBlueprintable)
class ULuauFlowGASTestAttributes : public UAttributeSet
{
    GENERATED_BODY()

public:
    UPROPERTY()
    float Health = 42.0f;

    static FGameplayAttribute GetHealthAttribute();
    bool PreGameplayEffectExecute(FGameplayEffectModCallbackData& Data) override;
};

UCLASS(Transient, NotBlueprintable)
class ULuauFlowGASTestAbility : public UGameplayAbility
{
    GENERATED_BODY()

public:
    ULuauFlowGASTestAbility();
    void Finish();

protected:
    void ActivateAbility(FGameplayAbilitySpecHandle Handle, const FGameplayAbilityActorInfo* ActorInfo,
        FGameplayAbilityActivationInfo ActivationInfo, const FGameplayEventData* EventData) override;
};

UCLASS(Transient, NotBlueprintable)
class ULuauFlowGASTestExecutionAbility : public ULuauFlowGASTestAbility
{
    GENERATED_BODY()

public:
    ULuauFlowGASTestExecutionAbility();
};

UCLASS(Transient, NotBlueprintable)
class ULuauFlowGASTestEffect : public UGameplayEffect
{
    GENERATED_BODY()

public:
    ULuauFlowGASTestEffect();
};
