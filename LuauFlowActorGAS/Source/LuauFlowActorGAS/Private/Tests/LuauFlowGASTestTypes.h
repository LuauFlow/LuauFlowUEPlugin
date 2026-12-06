// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#pragma once

#include "Abilities/GameplayAbility.h"
#include "AttributeSet.h"
#include "GameplayAbilitySpec.h"
#include "GameplayEffect.h"
#include "GameplayTagContainer.h"
#include "LuauFlowGameplayEffectExecutionCalculation.h"
#include "LuauFlowGASTestTypes.generated.h"

UCLASS(Transient, NotBlueprintable)
class ULuauFlowGASTestAttributes : public UAttributeSet
{
    GENERATED_BODY()

public:
    UPROPERTY()
    float Health = 42.0f;

    UPROPERTY()
    float Attack = 12.0f;

    UPROPERTY()
    float Armor = 5.0f;

    static FGameplayAttribute GetHealthAttribute();
    static FGameplayAttribute GetAttackAttribute();
    static FGameplayAttribute GetArmorAttribute();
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

UCLASS(Transient, NotBlueprintable)
class ULuauFlowGASTestTargetEffect : public UGameplayEffect
{
    GENERATED_BODY()

public:
    ULuauFlowGASTestTargetEffect();
};

UCLASS(Transient, NotBlueprintable)
class ULuauFlowGASTestRequiredTagEffect : public UGameplayEffect
{
    GENERATED_BODY()

public:
    ULuauFlowGASTestRequiredTagEffect();
};

UCLASS(Transient, NotBlueprintable)
class ULuauFlowGASTestImmunityEffect : public UGameplayEffect
{
    GENERATED_BODY()

public:
    ULuauFlowGASTestImmunityEffect();
};

UCLASS(Transient, NotBlueprintable)
class ULuauFlowGASTestPeriodicEffect : public UGameplayEffect
{
    GENERATED_BODY()

public:
    ULuauFlowGASTestPeriodicEffect();
};

UCLASS(Transient, NotBlueprintable)
class ULuauFlowGASTestNumericCalculation : public ULuauFlowGameplayEffectExecutionCalculation
{
    GENERATED_BODY()

public:
    ULuauFlowGASTestNumericCalculation();

protected:
    bool GatherCustomInputs(const FGameplayEffectCustomExecutionParameters& Params,
        TArray<double, TInlineAllocator<16>>& InOutInputs) const override;
};

UCLASS(Transient, NotBlueprintable)
class ULuauFlowGASTestFailingCalculation : public ULuauFlowGameplayEffectExecutionCalculation
{
    GENERATED_BODY()

public:
    ULuauFlowGASTestFailingCalculation();
};

UCLASS(Transient, NotBlueprintable)
class ULuauFlowGASTestNumericInstant : public UGameplayEffect
{
    GENERATED_BODY()

public:
    ULuauFlowGASTestNumericInstant();
};

UCLASS(Transient, NotBlueprintable)
class ULuauFlowGASTestNumericPeriodic : public UGameplayEffect
{
    GENERATED_BODY()

public:
    ULuauFlowGASTestNumericPeriodic();
};

UCLASS(Transient, NotBlueprintable)
class ULuauFlowGASTestNumericFailure : public UGameplayEffect
{
    GENERATED_BODY()

public:
    ULuauFlowGASTestNumericFailure();
};

UCLASS(Transient, NotBlueprintable)
class ULuauFlowGASTestSnapshotCalculation : public ULuauFlowGameplayEffectExecutionCalculation
{
    GENERATED_BODY()

public:
    ULuauFlowGASTestSnapshotCalculation();

protected:
    bool GatherCustomInputs(const FGameplayEffectCustomExecutionParameters& Params,
        TArray<double, TInlineAllocator<16>>& InOutInputs) const override;
};

UCLASS(Transient, NotBlueprintable)
class ULuauFlowGASTestLimitedSnapshotCalculation : public ULuauFlowGASTestSnapshotCalculation
{
    GENERATED_BODY()

public:
    ULuauFlowGASTestLimitedSnapshotCalculation();
};

UCLASS(Transient, NotBlueprintable)
class ULuauFlowGASTestSnapshotEffect : public UGameplayEffect
{
    GENERATED_BODY()

public:
    ULuauFlowGASTestSnapshotEffect();
};

UCLASS(Transient, NotBlueprintable)
class LUAUFLOWACTORGAS_API ULuauFlowAbilityScriptResultProbe : public UObject
{
    GENERATED_BODY()

public:
    UFUNCTION()
    void Completed(FGameplayTag ReasonTag, int32 OutcomeCode)
    {
        ++Completions;
        Reason = ReasonTag;
        Outcome = OutcomeCode;
    }

    UFUNCTION()
    void Failed(FGameplayTag ReasonTag, int32 OutcomeCode) { ++Failures; }

    UFUNCTION()
    void Cancelled(FGameplayTag ReasonTag, int32 OutcomeCode) { ++Cancellations; }

    int32 Completions = 0;
    int32 Failures = 0;
    int32 Cancellations = 0;
    FGameplayTag Reason;
    int32 Outcome = 0;
};
