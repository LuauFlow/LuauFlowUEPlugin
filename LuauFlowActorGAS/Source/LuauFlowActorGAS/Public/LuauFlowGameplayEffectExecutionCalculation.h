// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#pragma once

#include "GameplayEffectExecutionCalculation.h"
#include "LuauFlowGameplayEffectExecutionCalculation.generated.h"

UENUM(BlueprintType)
enum class ELuauFlowExecutionInputSource : uint8
{
    CapturedAttribute, SetByCallerTag, SpecMeta, Constant
};

UENUM(BlueprintType)
enum class ELuauFlowExecutionSpecMeta : uint8
{
    Level, StackCount, Period
};

USTRUCT(BlueprintType)
struct LUAUFLOWACTORGAS_API FLuauFlowExecutionInput
{
    GENERATED_BODY()

    UPROPERTY(EditDefaultsOnly, Category = "Input")
    ELuauFlowExecutionInputSource Source = ELuauFlowExecutionInputSource::Constant;

    UPROPERTY(EditDefaultsOnly, Category = "Input", meta = (EditCondition =
        "Source == ELuauFlowExecutionInputSource::CapturedAttribute", EditConditionHides))
    FGameplayEffectAttributeCaptureDefinition CapturedAttribute;

    UPROPERTY(EditDefaultsOnly, Category = "Input", meta = (EditCondition =
        "Source == ELuauFlowExecutionInputSource::SetByCallerTag", EditConditionHides))
    FGameplayTag SetByCallerTag;

    UPROPERTY(EditDefaultsOnly, Category = "Input", meta = (EditCondition =
        "Source == ELuauFlowExecutionInputSource::SpecMeta", EditConditionHides))
    ELuauFlowExecutionSpecMeta SpecMeta = ELuauFlowExecutionSpecMeta::Level;

    UPROPERTY(EditDefaultsOnly, Category = "Input", meta = (EditCondition =
        "Source == ELuauFlowExecutionInputSource::Constant", EditConditionHides))
    double Constant = 0;
};

UCLASS(Abstract, Blueprintable)
class LUAUFLOWACTORGAS_API ULuauFlowGameplayEffectExecutionCalculation : public UGameplayEffectExecutionCalculation
{
    GENERATED_BODY()

public:
    void PostInitProperties() override;
    void PostLoad() override;
#if WITH_EDITOR
    void PostCDOCompiled(const FPostCDOCompiledContext& Context) override;
    void PostEditChangeProperty(FPropertyChangedEvent& Event) override;
#endif

    void Execute_Implementation(const FGameplayEffectCustomExecutionParameters& ExecutionParams,
        FGameplayEffectCustomExecutionOutput& OutExecutionOutput) const override;

protected:
    UPROPERTY(EditDefaultsOnly, Category = "Formula")
    FString FormulaModulePath;

    UPROPERTY(EditDefaultsOnly, Category = "Formula")
    TArray<FLuauFlowExecutionInput> Inputs;

    // Number of trailing inputs GatherCustomInputs appends to the configured inputs.
    UPROPERTY(EditDefaultsOnly, Category = "Formula", meta = (ClampMin = "0", ClampMax = "200"))
    uint32 CustomInputCount = 0;

    UPROPERTY(EditDefaultsOnly, Category = "Formula")
    uint32 SafepointBudgetOverride = 0;

    UPROPERTY(EditDefaultsOnly, Category = "Output")
    FGameplayAttribute OutputAttribute;

    UPROPERTY(EditDefaultsOnly, Category = "Output")
    TEnumAsByte<EGameplayModOp::Type> OutputModifierOp = EGameplayModOp::Additive;

    UPROPERTY(EditDefaultsOnly, Category = "Output")
    bool bClampOutput = false;

    UPROPERTY(EditDefaultsOnly, Category = "Output", meta = (EditCondition = "bClampOutput"))
    double MinOutput = 0;

    UPROPERTY(EditDefaultsOnly, Category = "Output", meta = (EditCondition = "bClampOutput"))
    double MaxOutput = 0;

    virtual bool GatherCustomInputs(const FGameplayEffectCustomExecutionParameters& ExecutionParams,
        TArray<double, TInlineAllocator<16>>& InOutInputs) const;

private:
    friend class ULuauFlowGASSubsystem;

    // Serialized with the capture list so inherited and loaded defaults retain ownership of generated entries.
    UPROPERTY()
    TArray<FGameplayEffectAttributeCaptureDefinition> ManagedAttributeCaptures;

    void RebuildAttributeCaptures();
    bool GetFormulaArity(uint32& OutArity) const;
};
