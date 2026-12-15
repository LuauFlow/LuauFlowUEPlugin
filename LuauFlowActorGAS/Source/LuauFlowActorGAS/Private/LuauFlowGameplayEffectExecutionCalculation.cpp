// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#include "LuauFlowGameplayEffectExecutionCalculation.h"
#include "LuauFlowComponent.h"

#include "AbilitySystemComponent.h"
#include "Engine/World.h"
#include "GameplayEffect.h"
#include "LuauFlowGASSubsystem.h"
#include "LuauFlowSubsystem.h"

#include <limits>

#include UE_INLINE_GENERATED_CPP_BY_NAME(LuauFlowGameplayEffectExecutionCalculation)

DEFINE_LOG_CATEGORY_STATIC(LogLuauFlowExecution, Log, All);

namespace
{
bool ReadExecutionInput(const FLuauFlowExecutionInput& Input, const FGameplayEffectCustomExecutionParameters& Params,
    const FAggregatorEvaluateParameters& Evaluation, double& OutValue)
{
    const FGameplayEffectSpec& Spec = Params.GetOwningSpec();
    switch (Input.Source)
    {
    case ELuauFlowExecutionInputSource::CapturedAttribute:
    {
        float Value = 0;
        if (!Params.AttemptCalculateCapturedAttributeMagnitude(Input.CapturedAttribute, Evaluation, Value))
        {
            return false;
        }
        OutValue = Value;
        break;
    }
    case ELuauFlowExecutionInputSource::SetByCallerTag:
        if (!Input.SetByCallerTag.IsValid())
        {
            return false;
        }
        OutValue = Spec.GetSetByCallerMagnitude(Input.SetByCallerTag, false, std::numeric_limits<float>::quiet_NaN());
        break;
    case ELuauFlowExecutionInputSource::SpecMeta:
        switch (Input.SpecMeta)
        {
        case ELuauFlowExecutionSpecMeta::Level: OutValue = Spec.GetLevel(); break;
        case ELuauFlowExecutionSpecMeta::StackCount: OutValue = Spec.GetStackCount(); break;
        case ELuauFlowExecutionSpecMeta::Period: OutValue = Spec.GetPeriod(); break;
        default: return false;
        }
        break;
    case ELuauFlowExecutionInputSource::Constant:
        OutValue = Input.Constant;
        break;
    default:
        return false;
    }
    return FMath::IsFinite(OutValue);
}
}

void ULuauFlowGameplayEffectExecutionCalculation::PostInitProperties()
{
    Super::PostInitProperties();
    RebuildAttributeCaptures();
}

void ULuauFlowGameplayEffectExecutionCalculation::PostLoad()
{
    Super::PostLoad();
    RebuildAttributeCaptures();
}

#if WITH_EDITOR
void ULuauFlowGameplayEffectExecutionCalculation::PostCDOCompiled(const FPostCDOCompiledContext& Context)
{
    Super::PostCDOCompiled(Context);
    RebuildAttributeCaptures();
}

void ULuauFlowGameplayEffectExecutionCalculation::PostEditChangeProperty(FPropertyChangedEvent& Event)
{
    RebuildAttributeCaptures();
    Super::PostEditChangeProperty(Event);
}
#endif

void ULuauFlowGameplayEffectExecutionCalculation::RebuildAttributeCaptures()
{
    for (const FGameplayEffectAttributeCaptureDefinition& Capture : ManagedAttributeCaptures)
    {
        RelevantAttributesToCapture.RemoveSingle(Capture);
    }
    ManagedAttributeCaptures.Reset();
    for (const FLuauFlowExecutionInput& Input : Inputs)
    {
        if (Input.Source == ELuauFlowExecutionInputSource::CapturedAttribute &&
            !RelevantAttributesToCapture.Contains(Input.CapturedAttribute))
        {
            RelevantAttributesToCapture.Add(Input.CapturedAttribute);
            ManagedAttributeCaptures.Add(Input.CapturedAttribute);
        }
    }
}

bool ULuauFlowGameplayEffectExecutionCalculation::GetFormulaArity(uint32& OutArity) const
{
    const uint32 ConfiguredCount = static_cast<uint32>(Inputs.Num());
    if (ConfiguredCount > lf::MaxNumericFormulaArity || CustomInputCount > lf::MaxNumericFormulaArity - ConfiguredCount)
    {
        return false;
    }
    OutArity = ConfiguredCount + CustomInputCount;
    return true;
}

bool ULuauFlowGameplayEffectExecutionCalculation::GatherCustomInputs(
    const FGameplayEffectCustomExecutionParameters&, TArray<double, TInlineAllocator<16>>&) const
{
    return true;
}

void ULuauFlowGameplayEffectExecutionCalculation::Execute_Implementation(
    const FGameplayEffectCustomExecutionParameters& ExecutionParams,
    FGameplayEffectCustomExecutionOutput& OutExecutionOutput) const
{
    if (!IsInGameThread())
    {
        UE_LOG(LogLuauFlowExecution, Error, TEXT("Numeric GE execution requires the GameThread"));
        return;
    }
    UAbilitySystemComponent* Target = ExecutionParams.GetTargetAbilitySystemComponent();
    if (!Target || !Target->IsOwnerActorAuthoritative())
    {
        return;
    }

    UWorld* World = Target->GetWorld();
    if (World && World->GetNetMode() == NM_Client)
    {
        return;
    }
    const auto* Avatar = Target->GetAvatarActor();
    ULuauFlowComponent* Binding = nullptr;
    if (!ULuauFlowComponent::ResolveOwnerBinding(Avatar, Binding)) return;
    const uint32 RuntimeKey = Binding ? Binding->GetBindingRuntimeKey() : 0;
    ULuauFlowSubsystem* Flow = ULuauFlowSubsystem::Find(World, RuntimeKey);
    const ULuauFlowGASSubsystem* GAS = ULuauFlowGASSubsystem::Find(World, RuntimeKey);
    uint32 Arity = 0;
    if (!Flow || !GAS || Flow->GetVMState() != ELuauFlowVMState::Running || !GetFormulaArity(Arity) ||
        !OutputAttribute.IsValid() || OutputModifierOp.GetValue() >= EGameplayModOp::Max ||
        (bClampOutput && (!FMath::IsFinite(MinOutput) || !FMath::IsFinite(MaxOutput) || MinOutput > MaxOutput)))
    {
        UE_LOG(LogLuauFlowExecution, Error, TEXT("Invalid numeric GE execution configuration for '%s'"), *FormulaModulePath);
        return;
    }

    const lf::NumericFormulaHandle Handle = GAS->FindExecutionFormula(*this, Arity);
    if (!Handle.IsValid())
    {
        UE_LOG(LogLuauFlowExecution, Error, TEXT("Numeric formula '%s' is unavailable in this World"), *FormulaModulePath);
        return;
    }

    const FGameplayEffectSpec& Spec = ExecutionParams.GetOwningSpec();
    FAggregatorEvaluateParameters Evaluation;
    Evaluation.SourceTags = Spec.CapturedSourceTags.GetAggregatedTags();
    Evaluation.TargetTags = Spec.CapturedTargetTags.GetAggregatedTags();
    TArray<double, TInlineAllocator<16>> Values;
    Values.Reserve(Arity);
    for (const FLuauFlowExecutionInput& Input : Inputs)
    {
        double Value = 0;
        if (!ReadExecutionInput(Input, ExecutionParams, Evaluation, Value))
        {
            UE_LOG(LogLuauFlowExecution, Error, TEXT("Unable to read input %d for numeric formula '%s'"),
                Values.Num(), *FormulaModulePath);
            return;
        }
        Values.Add(Value);
    }
    if (!GatherCustomInputs(ExecutionParams, Values) || Values.Num() != static_cast<int32>(Arity))
    {
        UE_LOG(LogLuauFlowExecution, Error, TEXT("Invalid custom inputs for numeric formula '%s'"), *FormulaModulePath);
        return;
    }

    double Result = 0;
    const lf::NumericEvalStatus Status = Flow->EvaluateNumericFormula(Handle, Values, Result);
    if (Status != lf::NumericEvalStatus::Ok || !FMath::IsFinite(Result))
    {
        UE_LOG(LogLuauFlowExecution, Error, TEXT("Numeric formula '%s' failed with status %d"),
            *FormulaModulePath, static_cast<int32>(Status));
        return;
    }
    if (bClampOutput)
    {
        Result = FMath::Clamp(Result, MinOutput, MaxOutput);
    }
    constexpr double MaxMagnitude = (std::numeric_limits<float>::max)();
    if (Result < -MaxMagnitude || Result > MaxMagnitude)
    {
        UE_LOG(LogLuauFlowExecution, Error, TEXT("Numeric formula '%s' output exceeds the GAS magnitude range"), *FormulaModulePath);
        return;
    }
    OutExecutionOutput.AddOutputModifier(FGameplayModifierEvaluatedData(OutputAttribute, OutputModifierOp,
        static_cast<float>(Result)));
}
