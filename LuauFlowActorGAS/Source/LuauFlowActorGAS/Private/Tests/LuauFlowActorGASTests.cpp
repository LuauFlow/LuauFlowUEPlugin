// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#include "LuauFlowGASTestTypes.h"

#include "AbilitySystemComponent.h"
#include "GameplayEffectComponents/ImmunityGameplayEffectComponent.h"
#include "GameplayEffectComponents/TargetTagRequirementsGameplayEffectComponent.h"
#include "GameplayEffectExtension.h"
#include "NativeGameplayTags.h"
#include "ScalableFloat.h"
#include "UObject/UnrealType.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(LuauFlowGASTestTypes)

namespace
{
UE_DEFINE_GAMEPLAY_TAG_STATIC(TAG_LuauFlowGASTestBlocksHeal, "LuauFlow.Test.GAS.State.BlocksHeal");
UE_DEFINE_GAMEPLAY_TAG_STATIC(TAG_LuauFlowGASTestAllowsEffect, "LuauFlow.Test.GAS.State.AllowsEffect");
UE_DEFINE_GAMEPLAY_TAG_STATIC(TAG_LuauFlowGASTestNumericBonus, "LuauFlow.Test.GAS.Numeric.Bonus");
}

FGameplayAttribute ULuauFlowGASTestAttributes::GetHealthAttribute()
{
    return FGameplayAttribute(FindFProperty<FProperty>(StaticClass(),
        GET_MEMBER_NAME_CHECKED(ULuauFlowGASTestAttributes, Health)));
}

FGameplayAttribute ULuauFlowGASTestAttributes::GetAttackAttribute()
{
    return FGameplayAttribute(FindFProperty<FProperty>(StaticClass(),
        GET_MEMBER_NAME_CHECKED(ULuauFlowGASTestAttributes, Attack)));
}

FGameplayAttribute ULuauFlowGASTestAttributes::GetArmorAttribute()
{
    return FGameplayAttribute(FindFProperty<FProperty>(StaticClass(),
        GET_MEMBER_NAME_CHECKED(ULuauFlowGASTestAttributes, Armor)));
}

bool ULuauFlowGASTestAttributes::PreGameplayEffectExecute(FGameplayEffectModCallbackData& Data)
{
    return !Data.Target.HasMatchingGameplayTag(TAG_LuauFlowGASTestBlocksHeal);
}

ULuauFlowGASTestAbility::ULuauFlowGASTestAbility()
{
    InstancingPolicy = EGameplayAbilityInstancingPolicy::InstancedPerActor;
    NetExecutionPolicy = EGameplayAbilityNetExecutionPolicy::ServerOnly;
    ActivationOwnedTags.AddTag(TAG_LuauFlowGASTestBlocksHeal);
}

ULuauFlowGASTestExecutionAbility::ULuauFlowGASTestExecutionAbility()
{
    InstancingPolicy = EGameplayAbilityInstancingPolicy::InstancedPerExecution;
}

void ULuauFlowGASTestAbility::ActivateAbility(FGameplayAbilitySpecHandle Handle,
    const FGameplayAbilityActorInfo* ActorInfo, FGameplayAbilityActivationInfo ActivationInfo,
    const FGameplayEventData*)
{
    if (!CommitAbility(Handle, ActorInfo, ActivationInfo))
    {
        EndAbility(Handle, ActorInfo, ActivationInfo, false, true);
    }
    else if (GetAbilityLevel(Handle, ActorInfo) == 2)
    {
        EndAbility(Handle, ActorInfo, ActivationInfo, false, false);
    }
}

void ULuauFlowGASTestAbility::Finish()
{
    EndAbility(GetCurrentAbilitySpecHandle(), GetCurrentActorInfo(), GetCurrentActivationInfo(), false, false);
}

ULuauFlowGASTestEffect::ULuauFlowGASTestEffect()
{
    DurationPolicy = EGameplayEffectDurationType::Instant;
    FGameplayModifierInfo& Modifier = Modifiers.AddDefaulted_GetRef();
    Modifier.Attribute = ULuauFlowGASTestAttributes::GetHealthAttribute();
    Modifier.ModifierOp = EGameplayModOp::Additive;
    Modifier.ModifierMagnitude = FGameplayEffectModifierMagnitude(FScalableFloat(5.0f));
}

ULuauFlowGASTestTargetEffect::ULuauFlowGASTestTargetEffect()
{
    DurationPolicy = EGameplayEffectDurationType::Instant;
    FAttributeBasedFloat Magnitude;
    Magnitude.BackingAttribute = {ULuauFlowGASTestAttributes::GetHealthAttribute(),
        EGameplayEffectAttributeCaptureSource::Source, true};
    FGameplayModifierInfo& Modifier = Modifiers.AddDefaulted_GetRef();
    Modifier.Attribute = ULuauFlowGASTestAttributes::GetHealthAttribute();
    Modifier.ModifierOp = EGameplayModOp::Additive;
    Modifier.ModifierMagnitude = FGameplayEffectModifierMagnitude(Magnitude);
}

ULuauFlowGASTestRequiredTagEffect::ULuauFlowGASTestRequiredTagEffect()
{
    auto* Requirements = CreateDefaultSubobject<UTargetTagRequirementsGameplayEffectComponent>(TEXT("TargetRequirements"));
    Requirements->ApplicationTagRequirements.RequireTags.AddTag(TAG_LuauFlowGASTestAllowsEffect);
    GEComponents.Add(Requirements);
}

ULuauFlowGASTestImmunityEffect::ULuauFlowGASTestImmunityEffect()
{
    DurationPolicy = EGameplayEffectDurationType::Infinite;
    auto* Immunity = CreateDefaultSubobject<UImmunityGameplayEffectComponent>(TEXT("Immunity"));
    Immunity->ImmunityQueries.AddDefaulted_GetRef().EffectDefinition = ULuauFlowGASTestEffect::StaticClass();
    GEComponents.Add(Immunity);
}

ULuauFlowGASTestPeriodicEffect::ULuauFlowGASTestPeriodicEffect()
{
    DurationPolicy = EGameplayEffectDurationType::HasDuration;
    DurationMagnitude = FGameplayEffectModifierMagnitude(FScalableFloat(5.0f));
    Period = FScalableFloat(0.5f);
}

ULuauFlowGASTestNumericCalculation::ULuauFlowGASTestNumericCalculation()
{
    FormulaModulePath = TEXT("@gas-test/Numeric");
    OutputAttribute = ULuauFlowGASTestAttributes::GetHealthAttribute();
    bClampOutput = true;
    MaxOutput = 25;
    CustomInputCount = 1;

    FLuauFlowExecutionInput& Source = Inputs.AddDefaulted_GetRef();
    Source.Source = ELuauFlowExecutionInputSource::CapturedAttribute;
    Source.CapturedAttribute = {ULuauFlowGASTestAttributes::GetAttackAttribute(), EGameplayEffectAttributeCaptureSource::Source, true};
    FLuauFlowExecutionInput& Target = Inputs.AddDefaulted_GetRef();
    Target.Source = ELuauFlowExecutionInputSource::CapturedAttribute;
    Target.CapturedAttribute = {ULuauFlowGASTestAttributes::GetArmorAttribute(), EGameplayEffectAttributeCaptureSource::Target, false};
    FLuauFlowExecutionInput& Bonus = Inputs.AddDefaulted_GetRef();
    Bonus.Source = ELuauFlowExecutionInputSource::SetByCallerTag;
    Bonus.SetByCallerTag = TAG_LuauFlowGASTestNumericBonus;
    for (const auto Meta : {ELuauFlowExecutionSpecMeta::Level, ELuauFlowExecutionSpecMeta::StackCount,
        ELuauFlowExecutionSpecMeta::Period})
    {
        FLuauFlowExecutionInput& Input = Inputs.AddDefaulted_GetRef();
        Input.Source = ELuauFlowExecutionInputSource::SpecMeta;
        Input.SpecMeta = Meta;
    }
    Inputs.AddDefaulted_GetRef().Constant = 1;
}

bool ULuauFlowGASTestNumericCalculation::GatherCustomInputs(const FGameplayEffectCustomExecutionParameters& Params,
    TArray<double, TInlineAllocator<16>>& InOutInputs) const
{
    const FGameplayEffectContextHandle& Context = Params.GetOwningSpec().GetContext();
    InOutInputs.Add(Context.HasOrigin() ? Context.GetOrigin().X : 3.0);
    return true;
}

ULuauFlowGASTestFailingCalculation::ULuauFlowGASTestFailingCalculation()
{
    FormulaModulePath = TEXT("@gas-test/NumericFailure");
    OutputAttribute = ULuauFlowGASTestAttributes::GetHealthAttribute();
    SafepointBudgetOverride = 16;
    Inputs.AddDefaulted_GetRef().Source = ELuauFlowExecutionInputSource::SpecMeta;
}

ULuauFlowGASTestNumericInstant::ULuauFlowGASTestNumericInstant()
{
    Executions.AddDefaulted_GetRef().CalculationClass = ULuauFlowGASTestNumericCalculation::StaticClass();
}

ULuauFlowGASTestNumericPeriodic::ULuauFlowGASTestNumericPeriodic()
{
    DurationPolicy = EGameplayEffectDurationType::Infinite;
    Period = FScalableFloat(0.5f);
    bExecutePeriodicEffectOnApplication = false;
    Executions.AddDefaulted_GetRef().CalculationClass = ULuauFlowGASTestNumericCalculation::StaticClass();
}

ULuauFlowGASTestNumericFailure::ULuauFlowGASTestNumericFailure()
{
    Executions.AddDefaulted_GetRef().CalculationClass = ULuauFlowGASTestFailingCalculation::StaticClass();
}

namespace
{
FGameplayEffectAttributeCaptureDefinition SourceHealthSnapshot()
{
    return {ULuauFlowGASTestAttributes::GetHealthAttribute(), EGameplayEffectAttributeCaptureSource::Source, true};
}
}

ULuauFlowGASTestSnapshotCalculation::ULuauFlowGASTestSnapshotCalculation()
{
    FormulaModulePath = TEXT("@gas-test/Snapshot");
    OutputAttribute = ULuauFlowGASTestAttributes::GetHealthAttribute();
    CustomInputCount = 1;
    RelevantAttributesToCapture.Add(SourceHealthSnapshot());

    FLuauFlowExecutionInput& Attack = Inputs.AddDefaulted_GetRef();
    Attack.Source = ELuauFlowExecutionInputSource::CapturedAttribute;
    Attack.CapturedAttribute = {ULuauFlowGASTestAttributes::GetAttackAttribute(),
        EGameplayEffectAttributeCaptureSource::Source, true};
}

bool ULuauFlowGASTestSnapshotCalculation::GatherCustomInputs(const FGameplayEffectCustomExecutionParameters& Params,
    TArray<double, TInlineAllocator<16>>& InOutInputs) const
{
    FAggregatorEvaluateParameters Evaluation;
    const FGameplayEffectSpec& Spec = Params.GetOwningSpec();
    Evaluation.SourceTags = Spec.CapturedSourceTags.GetAggregatedTags();
    Evaluation.TargetTags = Spec.CapturedTargetTags.GetAggregatedTags();
    float Health = 0;
    if (!Params.AttemptCalculateCapturedAttributeMagnitude(SourceHealthSnapshot(), Evaluation, Health))
    {
        return false;
    }
    InOutInputs.Add(Health);
    return true;
}

ULuauFlowGASTestLimitedSnapshotCalculation::ULuauFlowGASTestLimitedSnapshotCalculation()
{
    SafepointBudgetOverride = 8;
}

ULuauFlowGASTestSnapshotEffect::ULuauFlowGASTestSnapshotEffect()
{
    Executions.AddDefaulted_GetRef().CalculationClass = ULuauFlowGASTestSnapshotCalculation::StaticClass();
}

#if WITH_DEV_AUTOMATION_TESTS

#include "AbilityTask_RunLuauScript.h"
#include "Abilities/GameplayAbilityTypes.h"
#include "Containers/Array.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameplayAbilitySpec.h"
#include "GameplayEffectTypes.h"
#include "TimerManager.h"
#include "Generated/ActorGAS.buffer.gen.hpp"
#include "HAL/FileManager.h"
#include "LuauFlowActorInterfaces.h"
#include "LuauFlowComponent.h"
#include "LuauFlowGASBridge.h"
#include "LuauFlowGASSubsystem.h"
#include "LuauFlowStepDriver.h"
#include "LuauFlowSubsystem.h"
#include "LuauFlowScriptBinding.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Guid.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Templates/SharedPointer.h"
#include "UObject/UObjectGlobals.h"
#include "luauflow/buffer.hpp"

namespace
{
UE_DEFINE_GAMEPLAY_TAG_STATIC(TAG_LuauFlowGASTestHeld, "LuauFlow.Test.GAS.Ability.Held");
UE_DEFINE_GAMEPLAY_TAG_STATIC(TAG_LuauFlowGASTestInstant, "LuauFlow.Test.GAS.Ability.Instant");
UE_DEFINE_GAMEPLAY_TAG_STATIC(TAG_LuauFlowGASTestWatched, "LuauFlow.Test.GAS.State.Watched");
UE_DEFINE_GAMEPLAY_TAG_STATIC(TAG_LuauFlowGASTestIgnored, "LuauFlow.Test.GAS.State.Ignored");
UE_DEFINE_GAMEPLAY_TAG_STATIC(TAG_LuauFlowGASTestEvent, "LuauFlow.Test.GAS.Event");
UE_DEFINE_GAMEPLAY_TAG_STATIC(TAG_LuauFlowGASTestEventChild, "LuauFlow.Test.GAS.Event.Ignored");

constexpr TCHAR RoundtripScript[] = TEXT(R"lua(
local boot = require("@luauflow-actor-gas/boot")
local Core = require("@luauflow-gen/Core.buffer.gen")
local GAS = require("@luauflow-actor-gas/gas")
local HFSM = require("@luauflow/hfsm")
local LF = require("@luauflow/core")
local Step = require("@luauflow/step")
local Wire = require("@luauflow/wire")

local script = LF.name("@gas-test/Roundtrip")
local watched = LF.name("LuauFlow.Test.GAS.State.Watched")
local ignored = LF.name("LuauFlow.Test.GAS.State.Ignored")
local eventTag = LF.name("LuauFlow.Test.GAS.Event")
local held = LF.name("LuauFlow.Test.GAS.Ability.Held")
local instant = LF.name("LuauFlow.Test.GAS.Ability.Instant")
local unknown = LF.name("LuauFlow.Test.GAS.Ability.Unknown")
local health = LF.name("Health")
local heal = LF.name("Heal")

local function report(ctx, code)
    assert(LF.requestDespawn(ctx, code))
end

local function onTag(ctx, payload)
    assert(payload.Tag == watched and payload.NewCount == ctx.bb.tags + 1)
    ctx.bb.tags += 1
end

local function onEvent(ctx, payload)
    assert(payload.EventTag == eventTag and payload.Instigator == ctx.id and payload.Magnitude == 3.5)
    ctx.bb.events += 1
end

HFSM.register(script, HFSM.define({
    name = "GASRoundtrip", initial = "Active",
    blackboard = { tags = 0, events = 0 },
    blackboardFields = { "tags", "events" },
    stateNames = { "Active", "Idle", "WaitingForEndPlay" },
    states = {
        Active = {
            on = {
                GameplayTagChanged = onTag,
                GameplayEventReceived = onEvent,
                Signal = function(ctx, payload)
                    if payload.Param == 1 then
                        assert(GAS.cancelAbility(ctx, held))
                    else
                        return "Idle"
                    end
                end,
            },
            run = function(ctx)
                if ctx.spawnFlags == 1 then
                    assert(LF.query.gasGetAttribute(ctx.handle, health) == nil)
                    assert(not LF.query.gasHasTag(ctx.id, watched))
                    report(ctx, 60 + GAS.tryActivateAbility(ctx, held))
                    return
                end
                assert(ctx.bb.tags == 2 and ctx.bb.events == 1)
                assert(LF.query.gasGetAttribute(ctx.handle, health) == 42)
                assert(LF.query.gasHasTag(ctx.id, watched))
                assert(not LF.query.gasHasTag(ctx.id, ignored))
                assert(LF.query.gasGetAttribute(ctx.id, 0.5) == nil)

                assert(GAS.applyEffect(ctx, heal, 1))
                report(ctx, 10 + GAS.tryActivateAbility(ctx, held))
                assert(LF.query.gasGetAttribute(ctx.id, health) == 123)
                report(ctx, 20 + GAS.tryActivateAbility(ctx, held))
                report(ctx, 30 + GAS.tryActivateAbility(ctx, unknown))
                report(ctx, 40 + GAS.tryActivateAbility(ctx, instant))
                GAS.tryActivateAbility(ctx, held)
                error("An exited state's coroutine resumed")
            end,
        },
        Idle = {
            enter = function(ctx) assert(GAS.applyEffect(ctx, heal, 1)) end,
            on = { Signal = "WaitingForEndPlay" },
        },
        WaitingForEndPlay = {
            on = {
                GameplayTagChanged = function(ctx) report(ctx, 90) end,
                GameplayEventReceived = function(ctx) report(ctx, 91) end,
            },
            run = function(ctx)
                report(ctx, 50 + GAS.tryActivateAbility(ctx, held))
            end,
        },
    },
}))

-- Count the wire receipts as well as their effects on the scheduler. The scheduler
-- itself drops duplicates, so coroutine results alone cannot detect a double send.
-- Exiting Active revokes token 5. The executor stops the ability on frame 7,
-- but its acknowledgement cannot resume the abandoned waiter on frame 8.
-- In contrast, explicit GAS cancellation and EndPlay still have live waiters.
local expected = { 0, 2, 0, 1, 1, 1, 0, 0, 1, 0 }
local done = Core.new_ActionDone()
return {
    schemaHashes = boot.schemaHashes,
    stepLoop = function()
        local inbound, outbound, dt, frame = coroutine.yield()
        while true do
            local count, stop = Wire.readFrame(inbound, 0)
            local offset = Wire.FrameSize
            local receipts = 0
            for _ = 1, count do
                local id, size, _, _, payloadOffset = Wire.readMessage(inbound, offset, stop)
                if id == Core.Id.ActionDone then
                    assert(Core.read_ActionDone(inbound, payloadOffset, size, done))
                    assert(done.Token ~= 5, "Revoked token produced a terminal result")
                    if frame == 4 or frame == 9 then
                        assert(done.Token == (if frame == 4 then 2 else 6) and done.Result == Core.ActionResult.Cancelled)
                    end
                    receipts += 1
                end
                offset = payloadOffset + size
            end
            assert(receipts == expected[frame], "Unexpected ActionDone count at frame " .. frame)
            local bytes, messages = Step.stepOnce(inbound, outbound, dt, frame)
            inbound, outbound, dt, frame = coroutine.yield(bytes, messages)
        end
    end,
}
)lua");

constexpr TCHAR TargetEffectScript[] = TEXT(R"lua(
local boot = require('@luauflow-actor-gas/boot')
local LF = require('@luauflow/core')
local GAS = require('@luauflow-actor-gas/gas')
local HFSM = require('@luauflow/hfsm')
local Scheduler = require('@luauflow/scheduler')
local instant = LF.name('TargetInstant')
local periodic = LF.name('TargetPeriodic')
local immune = LF.name('TargetImmune')
local required = LF.name('TargetRequiresTag')
local unknown = LF.name('TargetUnlisted')
local power = LF.name('LuauFlow.Test.GAS.State.Watched')
local bonus = LF.name('LuauFlow.Test.GAS.State.Ignored')
local denied = LF.name('LuauFlow.Test.GAS.State.AllowsEffect')
local keys, values = {power, bonus}, {7.5, 3.25}
local powerOnly = {power}
local reversed, duplicate = {bonus, power}, {power, power}
local unlistedKeys, unlistedValues = {denied}, {1}
local infinite = {math.huge}
local largeKeys, largeValues = table.create(32), table.create(32)
for i = 1, 32 do largeKeys[i], largeValues[i] = i, i end
local succeeded, failed = GAS.Result.Succeeded, GAS.Result.Failed

HFSM.register(LF.name('@gas-test/Roundtrip'), HFSM.define({name='TargetEffectActor', initial='Active', states={
    Active={run=function(ctx)
        while true do
            local command = assert(Scheduler.waitEvent(ctx, 'Signal'))
            local result
            if command.Param == 2 then
                result = GAS.applyEffectToSlot(ctx, instant, 2, 1)
            else
                result = GAS.applyEffectToEntity(ctx, instant, 2, command.Other)
            end
            assert(LF.requestDespawn(ctx, 50 + result))
        end
    end},
}}))

local function runAbility(ctx)
    local target = ctx.bb.target
    if ctx.bb.mode == 2 then
        GAS.applyEffectToEntity(ctx, instant, 2, target)
        error('The destroyed binding resumed')
    end
    assert(ctx.bb.slots == 32, 'Target slot count must include holes and stop at 32')
    assert(GAS.applyEffectToEntity(ctx, instant, math.huge, target) == failed)
    assert(GAS.applyEffectToEntity(ctx, instant, 2, 0) == failed)
    assert(GAS.applyEffectToEntity(ctx, instant, 2, target, reversed, values) == failed)
    assert(GAS.applyEffectToEntity(ctx, instant, 2, target, duplicate, values) == failed)
    assert(GAS.applyEffectToEntity(ctx, instant, 2, target, powerOnly, infinite) == failed)
    assert(GAS.applyEffectToEntity(ctx, instant, 2, target, keys, values, 65) == failed)
    -- This valid wire shape cannot fit the world's fixed 256-byte outbound buffer.
    assert(GAS.applyEffectToEntity(ctx, instant, 2, target, largeKeys, largeValues) == failed)
    assert(GAS.applyEffectToEntity(ctx, instant, 2, target, keys, values, 2) == succeeded)
    assert(GAS.applyEffectToSlot(ctx, instant, 2, 7) == succeeded, 'The original binding in slot 7 must resolve')
    assert(GAS.applyEffectToSlot(ctx, instant, 2, 1) == failed, 'Slot 1 must retain the leading hole')
    assert(GAS.applyEffectToSlot(ctx, instant, 2, 2) == failed, 'The destroyed actor must leave slot 2 empty')
    assert(GAS.applyEffectToSlot(ctx, instant, 2, 3, keys, values) == succeeded, 'The hit target must stay in slot 3')
    assert(GAS.applyEffectToSlot(ctx, instant, 2, 4) == failed)
    assert(GAS.applyEffectToSlot(ctx, instant, 2, 5) == failed, 'Location-only target data must leave slot 5 empty')
    assert(GAS.applyEffectToSlot(ctx, instant, 2, 6) == failed, 'The cross-world actor must leave slot 6 empty')
    assert(GAS.applyEffectToSlot(ctx, instant, 2, 7) == failed, 'The old slot must reject the pooled actor after rebinding')
    assert(GAS.applyEffectToEntity(ctx, required, 2, target) == failed)
    assert(GAS.applyEffectToEntity(ctx, immune, 2, target) == failed)
    assert(GAS.applyEffectToSlot(ctx, periodic, 2, 32) == succeeded, 'The target at the slot limit must resolve')
    assert(GAS.applyEffectToSlot(ctx, instant, 2, 33) == failed, 'The target beyond the slot limit must be discarded')
    assert(GAS.applyEffectToEntity(ctx, unknown, 2, target) == failed)
    assert(GAS.applyEffectToEntity(ctx, instant, 2, target, unlistedKeys, unlistedValues) == failed)
    assert(GAS.applyEffectToEntity(ctx, instant, 2, 17) == failed)
    assert(GAS.finishAbility(ctx, succeeded, nil, 16))
end
local abilityHandlers: HFSM.Handlers = {
    AbilityScriptStarted = function(ctx, args)
        ctx.bb.target, ctx.bb.slots, ctx.bb.mode = args.TargetEntity, args.TargetSlotCount, args.Magnitude
    end,
}
HFSM.register(LF.name('TargetEffectAbility'), HFSM.define({name='TargetEffectAbility', initial='Active', states={
    Active={run=runAbility, on=abilityHandlers},
}}))
return boot
)lua");

constexpr TCHAR NonAuthoritativeSourceScript[] = TEXT(R"lua(
local boot = require('@luauflow-actor-gas/boot')
local Core = require('@luauflow-gen/Core.buffer.gen')
local GAS = require('@luauflow-actor-gas/gas')
local HFSM = require('@luauflow/hfsm')
local LF = require('@luauflow/core')
local Scheduler = require('@luauflow/scheduler')
local Step = require('@luauflow/step')
local Wire = require('@luauflow/wire')
local heal = LF.name('Heal')

HFSM.register(LF.name('@gas-test/Roundtrip'), HFSM.define({name='NonAuthoritativeSource', initial='Active', states={
    Active={run=function(ctx)
        local command = assert(Scheduler.waitEvent(ctx, 'Signal'))
        assert(GAS.applyEffect(ctx, heal, 1))
        local result = GAS.applyEffectToEntity(ctx, heal, 1, command.Other)
        assert(LF.requestDespawn(ctx, 50 + result))
    end},
}}))

return {
    schemaHashes = boot.schemaHashes,
    stepLoop = function()
        local inbound, outbound, dt, frame = coroutine.yield()
        while true do
            local count, stop = Wire.readFrame(inbound, 0)
            local offset = Wire.FrameSize
            local receipts = 0
            for _ = 1, count do
                local id, size, _, _, payloadOffset = Wire.readMessage(inbound, offset, stop)
                if id == Core.Id.ActionDone then
                    receipts += 1
                end
                offset = payloadOffset + size
            end
            assert(receipts == (if frame == 3 then 1 else 0), 'Unexpected ActionDone count')
            local bytes, messages = Step.stepOnce(inbound, outbound, dt, frame)
            inbound, outbound, dt, frame = coroutine.yield(bytes, messages)
        end
    end,
}
)lua");

constexpr TCHAR InstanceLifecycleScript[] = TEXT(R"lua(
local boot = require("@luauflow-actor-gas/boot")
local Core = require("@luauflow-gen/Core.buffer.gen")
local GAS = require("@luauflow-actor-gas/gas")
local HFSM = require("@luauflow/hfsm")
local LF = require("@luauflow/core")
local Step = require("@luauflow/step")
local Wire = require("@luauflow/wire")
local held = LF.name("LuauFlow.Test.GAS.Ability.Held")

HFSM.register(LF.name("@gas-test/Roundtrip"), HFSM.define({
    name = "GASInstanceLifecycle", initial = "Active",
    stateNames = { "Active" },
    states = {
        Active = {
            on = {
                Signal = function(ctx) assert(GAS.cancelAbility(ctx, held)) end,
            },
            run = function(ctx)
                assert(LF.requestDespawn(ctx, 10 + GAS.tryActivateAbility(ctx, held)))
            end,
        },
    },
}))

return {
    schemaHashes = boot.schemaHashes,
    stepLoop = function()
        local receivedCompletion = false
        local inbound, outbound, dt, frame = coroutine.yield()
        while true do
            if frame == 2 and LF.query.gasTestPause then
                LF.query.gasTestPause()
            end
            local count, stop = Wire.readFrame(inbound, 0)
            local offset = Wire.FrameSize
            for _ = 1, count do
                local id, size, _, _, payloadOffset = Wire.readMessage(inbound, offset, stop)
                if id == Core.Id.ActionDone then
                    assert(not receivedCompletion, "Duplicate ActionDone")
                    receivedCompletion = true
                end
                offset = payloadOffset + size
            end
            local bytes, messages = Step.stepOnce(inbound, outbound, dt, frame)
            inbound, outbound, dt, frame = coroutine.yield(bytes, messages)
        end
    end,
}
)lua");

class FGASTestDebugQuery final : public ILuauFlowQueryProvider
{
public:
    const FLuauFlowQueryFnMeta* GetFunctions(std::size_t& Count) const override
    {
        static const FLuauFlowQueryFnMeta Pause{"gasTestPause", "() -> ()",
            [](lua_State* State, const FLuauFlowQueryContext& Context, void*)
            {
                return Context.BreakDebugStepForTest(State);
            }};
        Count = 1;
        return &Pause;
    }
};

class FGASTestDriver final : public ILuauFlowStepDriver
{
public:
    ELuauFlowStepDriver GetDriverMode() const override { return ELuauFlowStepDriver::ExternalLogicFrame; }
    uint64 GetDriverId() const override { return 5; }
    void OnSelected(ULuauFlowSubsystem* InFlow, FLuauFlowStepDriverToken InToken) override
    {
        Flow = InFlow;
        Token = MoveTemp(InToken);
    }
    void OnDeselected() override
    {
        Flow = nullptr;
        Token = {};
    }
    bool Step()
    {
        return Flow && Flow->ExecuteStep(Token, Frame++, 0.016);
    }

private:
    ULuauFlowSubsystem* Flow = nullptr;
    FLuauFlowStepDriverToken Token;
    uint32 Frame = 1;
};

struct FGASTestWorld
{
    explicit FGASTestWorld(EWorldType::Type Type = EWorldType::Game)
    {
        const auto Values = UWorld::InitializationValues().InitializeScenes(false).CreatePhysicsScene(false)
            .CreateNavigation(false).CreateAISystem(false).ShouldSimulatePhysics(false);
        World = UWorld::CreateWorld(Type, false, NAME_None, nullptr, true, ERHIFeatureLevel::Num, &Values);
        GEngine->CreateNewWorldContext(World->WorldType).SetCurrentWorld(World);
        Flow = World->GetSubsystem<ULuauFlowSubsystem>();
    }

    ~FGASTestWorld()
    {
        World->DestroyWorld(false);
        GEngine->DestroyWorldContext(World);
        IFileManager::Get().Delete(*Path);
        for (const FString& File : ExtraScripts)
        {
            IFileManager::Get().Delete(*File);
        }
    }

    bool Boot(const TCHAR* Script = RoundtripScript, bool bPause = false, bool bWorldTick = false,
        ELuauFlowVMNodePolicy VMNodePolicy = ELuauFlowVMNodePolicy::AuthorityOnly,
        TConstArrayView<TPair<FString, FString>> NumericFormulas = {})
    {
        World->GetSubsystem<ULuauFlowGASSubsystem>()->SetEnabledForWorld(true);
        if (bPause)
        {
            Flow->OnConfigureRuntimeDelegate.AddLambda([](FLuauFlowRuntimeBootContext& Context)
            {
                FGASTestDebugQuery Provider;
                check(Context.RegisterQueryProvider(&Provider));
            });
        }
        const FString Directory = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir()) /
            (TEXT("ActorGASTest-") + FGuid::NewGuid().ToString());
        Path = Directory / TEXT("Roundtrip.luau");
        FLuauFlowWorldConfig Config;
        Config.EntryModule = TEXT("@gas-test/Roundtrip");
        Config.ScriptRoots.Add(TEXT("gas-test"), Directory);
        Config.VMNodePolicy = VMNodePolicy;
        if (bWorldTick)
        {
            Config.InitialInboundBytes = Config.InitialOutboundBytes = Config.MaxBufferBytes = 256;
        }
        else
        {
            Config.StepDriverMode = ELuauFlowStepDriver::ExternalLogicFrame;
        }
        Config.bEnableNativeCodegen = false;
        Config.ScriptWatchdogMs = 0;
        Config.bEnableNumericFormulaEval = !NumericFormulas.IsEmpty();
        if (!IFileManager::Get().MakeDirectory(*Directory, true) ||
            !FFileHelper::SaveStringToFile(Script, *Path, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
        {
            return false;
        }
        for (const auto& [File, Formula] : NumericFormulas)
        {
            const FString& FormulaPath = ExtraScripts.Add_GetRef(Directory / File);
            if (!FFileHelper::SaveStringToFile(Formula, *FormulaPath, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
            {
                return false;
            }
        }
        return (bWorldTick || Flow->RegisterStepDriverProvider(Driver)) && Flow->BootWithConfig(Config);
    }

    FGASTestDriver Driver;
    UWorld* World = nullptr;
    ULuauFlowSubsystem* Flow = nullptr;
    FString Path;
    TArray<FString> ExtraScripts;
};

class FTestActorExecutor final : public ILuauFlowActorIntentExecutor
{
public:
    bool SupportsIntent(uint16) const override { return false; }
    bool ExecuteIntent(FLuauFlowHandle, ULuauFlowComponent*, const lf::MessageView&, const FLuauFlowActionTicket*) override
    {
        ++UnexpectedIntents;
        return false;
    }
    void CancelAction(FLuauFlowHandle, ULuauFlowComponent*, uint32 Token) override { Cancels.Add(Token); }
    void OnEntityUnbinding(FLuauFlowHandle, ULuauFlowComponent*) override {}
    void HandleRequestDespawn(FLuauFlowHandle, ULuauFlowComponent*, uint8 Reason) override { Reports.Add(Reason); }

    TArray<uint8> Reports;
    TArray<uint32> Cancels;
    int32 UnexpectedIntents = 0;
};

struct FTestGASActor
{
    FTestGASActor(UWorld& World, bool bWithASC,
        TSubclassOf<UGameplayAbility> HeldClass = ULuauFlowGASTestAbility::StaticClass())
    {
        Actor = World.SpawnActor<AActor>();
        if (bWithASC)
        {
            ASC = NewObject<UAbilitySystemComponent>(Actor);
            ASC->RegisterComponent();
            ASC->InitAbilityActorInfo(Actor, Actor);
            Attributes = NewObject<ULuauFlowGASTestAttributes>(Actor);
            ASC->AddAttributeSetSubobject(Attributes);
            Held = Grant(HeldClass, TAG_LuauFlowGASTestHeld, 1);
            Grant(ULuauFlowGASTestExecutionAbility::StaticClass(), TAG_LuauFlowGASTestInstant, 2);
        }
        Flow = NewObject<ULuauFlowComponent>(Actor);
        Flow->ScriptModule = TEXT("@gas-test/Roundtrip");
        Flow->DefaultSpawnFlags = bWithASC ? 0 : 1;
        Flow->BindIntentExecutor(Executor);
        Flow->RegisterComponent();

        Bridge = NewObject<ULuauFlowGASBridge>(Actor);
        Bridge->AttributeMap.Add(TEXT("Health"), ULuauFlowGASTestAttributes::GetHealthAttribute());
        Bridge->EffectMap.Add(TEXT("Heal"), ULuauFlowGASTestEffect::StaticClass());
        Bridge->WatchedTags.Add(TAG_LuauFlowGASTestWatched);
        Bridge->WatchedEventTags.Add(TAG_LuauFlowGASTestEvent);
        Bridge->RegisterComponent();
        Actor->DispatchBeginPlay();
    }

    bool IsHeldActive() const
    {
        const FGameplayAbilitySpec* Spec = ASC->FindAbilitySpecFromHandle(Held);
        return Spec && Spec->IsActive();
    }

    TArray<UGameplayAbility*> GetHeldInstances() const
    {
        const FGameplayAbilitySpec* Spec = ASC->FindAbilitySpecFromHandle(Held);
        return Spec ? Spec->GetAbilityInstances() : TArray<UGameplayAbility*>{};
    }

    FGameplayAbilitySpecHandle Grant(TSubclassOf<UGameplayAbility> Ability, FGameplayTag Tag, int32 Level) const
    {
        FGameplayAbilitySpec Spec(Ability, Level);
        Spec.GetDynamicSpecSourceTags().AddTag(Tag);
        return ASC->GiveAbility(Spec);
    }

    void SendEvent(FGameplayTag Tag) const
    {
        FGameplayEventData Event;
        Event.EventTag = Tag;
        Event.Instigator = Actor;
        Event.EventMagnitude = 3.5f;
        ASC->HandleGameplayEvent(Tag, &Event);
    }

    AActor* Actor = nullptr;
    UAbilitySystemComponent* ASC = nullptr;
    ULuauFlowGASTestAttributes* Attributes = nullptr;
    ULuauFlowComponent* Flow = nullptr;
    ULuauFlowGASBridge* Bridge = nullptr;
    FGameplayAbilitySpecHandle Held;
    TSharedRef<FTestActorExecutor> Executor = MakeShared<FTestActorExecutor>();
};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuauFlowGASInstanceIsolation, "LuauFlow.ActorGAS.InstanceIsolation",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FLuauFlowGASInstanceIsolation::RunTest(const FString&)
{
    FGASTestWorld Fixture;
    auto* Root = ULuauFlowGASSubsystem::Find(Fixture.World, 0);
    if (!TestNotNull(TEXT("GAS root"), Root)) return false;
    Fixture.Flow->OnInstanceAdded.RemoveAll(Root);
    Fixture.Flow->OnInstanceRemoving.RemoveAll(Root);
    if (!TestNotNull(TEXT("New runtime"), Fixture.Flow->CreateRuntime(7))) return false;
    Root->ObserveRuntimes();
    auto* Gas = ULuauFlowGASSubsystem::Find(Fixture.World, 7);
    if (!TestNotNull(TEXT("Actor and GAS listeners are order independent"), Gas)) return false;
    TestTrue(TEXT("Separate adapters"), Gas != ULuauFlowGASSubsystem::Find(Fixture.World, 0));
    TestTrue(TEXT("Remove nondefault"), Fixture.Flow->DestroyRuntime(7));
    TestNull(TEXT("Unknown key rejected"), ULuauFlowGASSubsystem::Find(Fixture.World, 7));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuauFlowActorGASBridgeRoundtrip, "LuauFlow.ActorGAS.BridgeRoundtrip",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FLuauFlowActorGASBridgeRoundtrip::RunTest(const FString&)
{
    FGASTestWorld TestWorld;
    if (!TestTrue(TEXT("GAS subsystem initialized"), TestWorld.World->GetSubsystem<ULuauFlowGASSubsystem>() != nullptr) ||
        !TestTrue(TEXT("Boot GAS entry with CorePresentation disabled"), TestWorld.Boot()))
    {
        return false;
    }

    FTestGASActor Actor(*TestWorld.World, true);
    FTestGASActor MissingASC(*TestWorld.World, false);
    Actor.ASC->AddLooseGameplayTag(TAG_LuauFlowGASTestWatched);
    Actor.ASC->AddLooseGameplayTag(TAG_LuauFlowGASTestWatched);
    Actor.ASC->AddLooseGameplayTag(TAG_LuauFlowGASTestIgnored);
    Actor.SendEvent(TAG_LuauFlowGASTestEvent);
    Actor.SendEvent(TAG_LuauFlowGASTestEventChild);

    if (!TestTrue(TEXT("Process queries, watched events and first activation"), TestWorld.Driver.Step()) ||
        !TestTrue(TEXT("Held ability is active"), Actor.IsHeldActive()))
    {
        return false;
    }
    TestEqual(TEXT("Mapped effect applied"), Actor.Attributes->Health, 47.0f);

    const FGameplayAbilitySpec* Spec = Actor.ASC->FindAbilitySpecFromHandle(Actor.Held);
    auto* Ability = Spec ? Cast<ULuauFlowGASTestAbility>(Spec->GetPrimaryInstance()) : nullptr;
    if (!TestNotNull(TEXT("Held test instance"), Ability))
    {
        return false;
    }
    Ability->Finish();
    Actor.ASC->OnAbilityEnded.Broadcast(FAbilityEndedData(Ability, Actor.Held, false, false));

    auto* Replacement = NewObject<ULuauFlowGASTestAttributes>(Actor.Actor);
    Replacement->Health = 123.0f;
    Actor.ASC->RemoveSpawnedAttribute(Actor.Attributes);
    Actor.ASC->AddAttributeSetSubobject(Replacement);

    if (!TestTrue(TEXT("Deliver success, reject missing ASC, and start second activation"), TestWorld.Driver.Step()) ||
        !TestTrue(TEXT("Held ability activated again"), Actor.IsHeldActive()))
    {
        return false;
    }
    TestEqual(TEXT("First result is Succeeded"), Actor.Executor->Reports, TArray<uint8>{10});
    TestEqual(TEXT("Missing ASC gets Failed"), MissingASC.Executor->Reports, TArray<uint8>{61});

    TestEqual(TEXT("Request CancelAbility through Luau"), Actor.Flow->PostSignal(TEXT("Cancel"), 1), lf::BufferStatus::Ok);
    TestTrue(TEXT("Dispatch tag-based cancellation"), TestWorld.Driver.Step());
    TestFalse(TEXT("Held ability is no longer active"), Actor.IsHeldActive());

    TestTrue(TEXT("Deliver Cancelled and reject unknown ability"), TestWorld.Driver.Step());
    TestTrue(TEXT("Deliver Failed and activate an instant ability"), TestWorld.Driver.Step());
    TestTrue(TEXT("Deliver instant success and activate held ability for Core cancellation"), TestWorld.Driver.Step());
    TestEqual(TEXT("Ordered scheduler results"),
        Actor.Executor->Reports, (TArray<uint8>{10, 22, 31, 40}));
    TestTrue(TEXT("Held ability active before state exit"), Actor.IsHeldActive());
    TestTrue(TEXT("Held ability blocks the effect before cancellation"),
        Actor.ASC->HasMatchingGameplayTag(TAG_LuauFlowGASTestBlocksHeal));

    TestEqual(TEXT("Request state exit"), Actor.Flow->PostSignal(TEXT("Interrupt"), 2), lf::BufferStatus::Ok);
    TestTrue(TEXT("Dispatch Core CancelAction"), TestWorld.Driver.Step());
    TestFalse(TEXT("Core CancelAction cancels held ability"), Actor.IsHeldActive());
    TestEqual(TEXT("ApplyEffect later in the same Outbound frame sees the blocker removed"), Replacement->Health, 128.0f);
    TestEqual(TEXT("Actor executor independently receives the Core cancel token"), Actor.Executor->Cancels, TArray<uint32>{5});
    TestEqual(TEXT("GAS intents bypass the Actor executor"), Actor.Executor->UnexpectedIntents, 0);

    TestEqual(TEXT("Request activation for EndPlay test"), Actor.Flow->PostSignal(TEXT("Restart")), lf::BufferStatus::Ok);
    TestTrue(TEXT("Reactivate held ability"), TestWorld.Driver.Step());
    TestTrue(TEXT("Held ability active before EndPlay"), Actor.IsHeldActive());
    static_cast<UActorComponent*>(Actor.Bridge)->EndPlay(EEndPlayReason::Destroyed);
    TestFalse(TEXT("EndPlay cancels the held ability"), Actor.IsHeldActive());
    TestFalse(TEXT("EndPlay removed the ability-end delegate"), Actor.ASC->OnAbilityEnded.IsBoundToObject(Actor.Bridge));
    TestFalse(TEXT("EndPlay removed the tag delegate"), Actor.ASC->RegisterGameplayTagEvent(
        TAG_LuauFlowGASTestWatched, EGameplayTagEventType::AnyCountChange).IsBoundToObject(Actor.Bridge));
    Actor.ASC->AddLooseGameplayTag(TAG_LuauFlowGASTestWatched);
    Actor.SendEvent(TAG_LuauFlowGASTestEvent);
    TestTrue(TEXT("Deliver teardown cancellation without forwarding later events"), TestWorld.Driver.Step());
    TestTrue(TEXT("No late or duplicate receipts"), TestWorld.Driver.Step());
    TestEqual(TEXT("Only the valid teardown receipt reached Luau"),
        Actor.Executor->Reports, (TArray<uint8>{10, 22, 31, 40, 52}));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuauFlowActorGASExecutionFormulaBindingsAndCaptures,
    "LuauFlow.ActorGAS.ExecutionFormulaBindingsAndCaptures",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FLuauFlowActorGASExecutionFormulaBindingsAndCaptures::RunTest(const FString&)
{
    const TPair<FString, FString> Formulas[] = {
        {TEXT("Snapshot.luau"), TEXT(R"lua(
return function(attack: number, health: number): number
    for i = 1, 64 do attack += 1 end
    return attack + health - 64
end
)lua")},
    };
    FGASTestWorld TestWorld;
    auto* GAS = TestWorld.World->GetSubsystem<ULuauFlowGASSubsystem>();
    if (!TestTrue(TEXT("Register both calculations that share a formula module"), GAS &&
            GAS->RegisterExecutionCalculation(ULuauFlowGASTestSnapshotCalculation::StaticClass()) &&
            GAS->RegisterExecutionCalculation(ULuauFlowGASTestLimitedSnapshotCalculation::StaticClass())) ||
        !TestTrue(TEXT("Boot the numeric execution world"), TestWorld.Boot(
            TEXT("return require('@luauflow-actor-gas/boot')"), false, false, ELuauFlowVMNodePolicy::AuthorityOnly, Formulas)))
    {
        return false;
    }

    const auto* Calculation = GetDefault<ULuauFlowGASTestSnapshotCalculation>();
    const auto* Limited = GetDefault<ULuauFlowGASTestLimitedSnapshotCalculation>();
    TestTrue(TEXT("The CDO preserves the constructor-declared snapshot capture"),
        Calculation->GetAttributeCaptureDefinitions().Contains(SourceHealthSnapshot()));
    TestEqual(TEXT("The derived CDO has one explicit capture and one generated capture"),
        Limited->GetAttributeCaptureDefinitions().Num(), 2);

    FTestGASActor Source(*TestWorld.World, true);
    FTestGASActor Target(*TestWorld.World, true);
    const auto Health = ULuauFlowGASTestAttributes::GetHealthAttribute();
    const auto Attack = ULuauFlowGASTestAttributes::GetAttackAttribute();
    Source.ASC->SetNumericAttributeBase(Health, 7.0f);
    Source.ASC->SetNumericAttributeBase(Attack, 4.0f);
    const auto Spec = Source.ASC->MakeOutgoingSpec(ULuauFlowGASTestSnapshotEffect::StaticClass(), 1,
        Source.ASC->MakeEffectContext());
    if (!TestTrue(TEXT("Build the spec and capture the source attributes"), Spec.IsValid()))
    {
        return false;
    }
    Source.ASC->SetNumericAttributeBase(Health, 42.0f);
    Source.ASC->SetNumericAttributeBase(Attack, 100.0f);

    AddExpectedError(TEXT("failed with status -6"), EAutomationExpectedErrorFlags::Contains, 1);
    FGameplayEffectCustomExecutionParameters Params(*Spec.Data, {}, Target.ASC, {}, {});
    FGameplayEffectCustomExecutionOutput LimitedOutput;
    Limited->Execute_Implementation(Params, LimitedOutput);
    TestEqual(TEXT("The small budget yields no modifiers"), LimitedOutput.GetOutputModifiers().Num(), 0);

    const float TargetHealth = Target.ASC->GetNumericAttribute(Health);
    const auto Applied = Source.ASC->ApplyGameplayEffectSpecToTarget(*Spec.Data, Target.ASC);
    TestTrue(TEXT("The default budget permits the shared formula"), Applied.WasSuccessfullyApplied());
    TestEqual(TEXT("The modifier includes both source snapshot values from spec creation"),
        Target.ASC->GetNumericAttribute(Health), TargetHealth + 11.0f);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuauFlowActorGASExecutionCalculationAndPeriodic,
    "LuauFlow.ActorGAS.ExecutionCalculationAndPeriodic",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FLuauFlowActorGASExecutionCalculationAndPeriodic::RunTest(const FString&)
{
    constexpr auto Entry = TEXT(R"lua(
local boot = require('@luauflow-actor-gas/boot')
local LF = require('@luauflow/core')
local GAS = require('@luauflow-actor-gas/gas')
local HFSM = require('@luauflow/hfsm')
local Scheduler = require('@luauflow/scheduler')
local effect = LF.name('NumericImpact')
local keys = {LF.name('LuauFlow.Test.GAS.Numeric.Bonus')}
local values = {3}
HFSM.register(LF.name('@gas-test/Roundtrip'), HFSM.define({name='NumericExec', initial='Active', states={
    Active={run=function(ctx)
        while true do
            local signal = assert(Scheduler.waitEvent(ctx, 'Signal'))
            assert(GAS.applyEffectToEntity(ctx, effect, 2, signal.Other, keys, values) == GAS.Result.Succeeded)
        end
    end},
}}))
return boot
)lua");
    const TPair<FString, FString> Formulas[] = {
        {TEXT("Numeric.luau"), TEXT(R"lua(
return function(attack: number, armor: number, bonus: number, level: number, stacks: number,
                period: number, constant: number, custom: number): number
    return attack - armor + bonus + level + stacks + period + constant + custom
end
)lua")},
        {TEXT("NumericFailure.luau"), TEXT(R"lua(
return function(mode: number): number
    if mode == 1 then return math.clamp(0, 1, 0) end
    if mode == 2 then while true do end end
    return math.sqrt(-1)
end
)lua")},
    };
    const TPair<FString, FString> OtherFormulas[] = {
        {TEXT("Numeric.luau"), TEXT(R"lua(
return function(a: number, b: number, c: number, d: number, e: number, f: number, g: number, h: number): number
    return 2 + (a + b + c + d + e + f + g + h) * 0
end
)lua")},
        Formulas[1],
    };
    auto Boot = [&](FGASTestWorld& TestWorld, TConstArrayView<TPair<FString, FString>> Scripts)
    {
        auto* GAS = TestWorld.World->GetSubsystem<ULuauFlowGASSubsystem>();
        return GAS && GAS->RegisterExecutionCalculation(ULuauFlowGASTestNumericCalculation::StaticClass()) &&
            GAS->RegisterExecutionCalculation(ULuauFlowGASTestFailingCalculation::StaticClass()) &&
            TestWorld.Boot(Entry, false, false, ELuauFlowVMNodePolicy::AuthorityOnly, Scripts);
    };
    FGASTestWorld First(EWorldType::PIE);
    FGASTestWorld Second(EWorldType::PIE);
    if (!TestTrue(TEXT("Boot first PIE world with numeric execution"), Boot(First, Formulas)) ||
        !TestTrue(TEXT("Boot second PIE world with a different formula at the same module path"), Boot(Second, OtherFormulas)))
    {
        return false;
    }
    TestNotEqual(TEXT("PIE runtime identities are distinct"), First.Flow->GetRuntimeId(), Second.Flow->GetRuntimeId());

    const auto Health = ULuauFlowGASTestAttributes::GetHealthAttribute();
    const auto Attack = ULuauFlowGASTestAttributes::GetAttackAttribute();
    const auto Armor = ULuauFlowGASTestAttributes::GetArmorAttribute();
    FTestGASActor Source(*First.World, true);
    FTestGASActor Target(*First.World, true);
    FTestGASActor OtherSource(*Second.World, true);
    FTestGASActor OtherTarget(*Second.World, true);
    auto ReadHealth = [Health](const UAbilitySystemComponent* ASC) { return ASC->GetNumericAttribute(Health); };
    const auto MakeSpec = [](UAbilitySystemComponent* From, TSubclassOf<UGameplayEffect> Effect, float Level, float Bonus,
        double OriginX = 3.0)
    {
        FGameplayEffectContextHandle Context = From->MakeEffectContext();
        Context.AddOrigin(FVector(OriginX, 0, 0));
        FGameplayEffectSpecHandle Spec = From->MakeOutgoingSpec(Effect, Level, Context);
        Spec.Data->SetSetByCallerMagnitude(TAG_LuauFlowGASTestNumericBonus, Bonus);
        return Spec;
    };
    const auto ApplyInstant = [&](const FTestGASActor& From, const FTestGASActor& To, float Bonus, double OriginX)
    {
        const auto Spec = MakeSpec(From.ASC, ULuauFlowGASTestNumericInstant::StaticClass(), 2, Bonus, OriginX);
        From.ASC->ApplyGameplayEffectSpecToTarget(*Spec.Data, To.ASC);
    };

    ApplyInstant(Source, Target, 2, 4);
    TestEqual(TEXT("Instant execution combines captures, SetByCaller, spec metadata, constant and context"), ReadHealth(Target.ASC), 59.0f);
    ApplyInstant(Source, Target, 100, 4);
    TestEqual(TEXT("Instant modifier is clamped to 25"), ReadHealth(Target.ASC), 84.0f);
    ApplyInstant(OtherSource, OtherTarget, 100, 4);
    TestEqual(TEXT("Second PIE uses its own formula"), ReadHealth(OtherTarget.ASC), 44.0f);

    Source.Bridge->EffectMap.Add(TEXT("NumericImpact"), ULuauFlowGASTestNumericInstant::StaticClass());
    Source.Bridge->AllowedSetByCallerTags.Add(TAG_LuauFlowGASTestNumericBonus);
    if (!TestTrue(TEXT("Bind effect and SetByCaller whitelist"), Source.Bridge->BindToFlowEntity()) ||
        !TestTrue(TEXT("Spawn the scripted entities"), First.Driver.Step()))
    {
        return false;
    }
    Source.Flow->PostSignal(TEXT("NumericImpact"), 0, Target.Actor);
    TestTrue(TEXT("Dispatch ApplyEffectToTarget"), First.Driver.Step());
    TestEqual(TEXT("The execution modifier is present in the same dispatch frame"), ReadHealth(Target.ASC), 101.0f);
    TestTrue(TEXT("The next frame delivers the action result"), First.Driver.Step());

    uint64 TimerFrames = 0;
    const auto TickTimers = [&](float Delta)
    {
        const TGuardValue<uint64> FrameCounter(GFrameCounter, GFrameCounter + ++TimerFrames);
        First.World->GetTimerManager().Tick(Delta);
    };
    const auto Ongoing = MakeSpec(Source.ASC, ULuauFlowGASTestNumericPeriodic::StaticClass(), 1, 2);
    const auto Periodic = Source.ASC->ApplyGameplayEffectSpecToTarget(*Ongoing.Data, Target.ASC);
    if (!TestTrue(TEXT("Apply the periodic GE"), Periodic.IsValid()))
    {
        return false;
    }
    TestEqual(TEXT("Periodic application waits for the first timer"), ReadHealth(Target.ASC), 101.0f);
    TickTimers(0.0f);
    TickTimers(0.51f);
    TestEqual(TEXT("First periodic tick includes the period metadata"), ReadHealth(Target.ASC), 116.5f);
    Source.ASC->SetNumericAttributeBase(Attack, 100);
    Target.ASC->SetNumericAttributeBase(Armor, 8);
    TickTimers(0.5f);
    TestEqual(TEXT("Next periodic tick retains the source snapshot and uses current target armor"), ReadHealth(Target.ASC), 129.0f);
    Target.ASC->RemoveActiveGameplayEffect(Periodic);
    Source.ASC->SetNumericAttributeBase(Attack, 12);
    Target.ASC->SetNumericAttributeBase(Armor, 5);

    AddExpectedError(TEXT("failed with status -7"), EAutomationExpectedErrorFlags::Contains, 1);
    AddExpectedError(TEXT("failed with status -6"), EAutomationExpectedErrorFlags::Contains, 1);
    AddExpectedError(TEXT("failed with status -8"), EAutomationExpectedErrorFlags::Contains, 1);
    for (int32 Mode = 1; Mode <= 3; ++Mode)
    {
        const auto Failure = MakeSpec(Source.ASC, ULuauFlowGASTestNumericFailure::StaticClass(), static_cast<float>(Mode), 0);
        FGameplayEffectCustomExecutionParameters Params(*Failure.Data, {}, Target.ASC, {}, {});
        FGameplayEffectCustomExecutionOutput Output;
        GetDefault<ULuauFlowGASTestFailingCalculation>()->Execute_Implementation(Params, Output);
        TestEqual(TEXT("A failed formula produces zero modifiers"), Output.GetOutputModifiers().Num(), 0);
        TestTrue(TEXT("Main Luau orchestration continues after evaluation failure"), First.Driver.Step());
    }

    OtherTarget.Actor->SetReplicates(true);
    OtherTarget.ASC->SetIsReplicated(true);
    OtherTarget.Actor->SetRole(ROLE_SimulatedProxy);
    OtherTarget.ASC->CacheIsNetSimulated();
    TestFalse(TEXT("The simulated target ASC lacks authority"), OtherTarget.ASC->IsOwnerActorAuthoritative());
    const auto Predicted = MakeSpec(OtherSource.ASC, ULuauFlowGASTestNumericFailure::StaticClass(), 1, 0);
    FGameplayEffectCustomExecutionParameters PredictedParams(*Predicted.Data, {}, OtherTarget.ASC, {}, {});
    FGameplayEffectCustomExecutionOutput PredictedOutput;
    GetDefault<ULuauFlowGASTestFailingCalculation>()->Execute_Implementation(PredictedParams, PredictedOutput);
    TestEqual(TEXT("Non-authoritative execution skips the failing formula and emits nothing"),
        PredictedOutput.GetOutputModifiers().Num(), 0);

    const auto Instant = MakeSpec(Source.ASC, ULuauFlowGASTestNumericInstant::StaticClass(), 2, 2);
    constexpr int32 NumImmediate = 200;
    TArray<double, TInlineAllocator<NumImmediate>> Samples;
    const double ImmediateStart = FPlatformTime::Seconds();
    for (int32 Index = 0; Index < NumImmediate; ++Index)
    {
        const double Start = FPlatformTime::Seconds();
        Source.ASC->ApplyGameplayEffectSpecToTarget(*Instant.Data, Target.ASC);
        Samples.Add((FPlatformTime::Seconds() - Start) * 1.e6);
    }
    const double ImmediateMs = (FPlatformTime::Seconds() - ImmediateStart) * 1.e3;
    Samples.Sort();
    AddInfo(FString::Printf(TEXT("%d instant GEs total %.3f ms, mean %.3f us, P95 %.3f us, P99 %.3f us"),
        NumImmediate, ImmediateMs, ImmediateMs * 1000 / NumImmediate, Samples[189], Samples[197]));
    TestEqual(TEXT("All 200 instant executions apply their modifier"), ReadHealth(Target.ASC), 129.0f + 16.0f * NumImmediate);

    constexpr int32 NumPeriodic = 500;
    TArray<UAbilitySystemComponent*> PeriodicTargets;
    PeriodicTargets.Reserve(NumPeriodic);
    for (int32 Index = 0; Index < NumPeriodic; ++Index)
    {
        AActor* Actor = First.World->SpawnActor<AActor>();
        auto* ASC = NewObject<UAbilitySystemComponent>(Actor);
        Actor->AddInstanceComponent(ASC);
        ASC->RegisterComponent();
        ASC->InitAbilityActorInfo(Actor, Actor);
        ASC->AddAttributeSetSubobject(NewObject<ULuauFlowGASTestAttributes>(Actor));
        const auto Handle = Source.ASC->ApplyGameplayEffectSpecToTarget(*Ongoing.Data, ASC);
        if (!TestTrue(TEXT("Activate each periodic benchmark GE"), Handle.IsValid()))
        {
            return false;
        }
        PeriodicTargets.Add(ASC);
    }
    TickTimers(0.0f);
    const double PeriodicStart = FPlatformTime::Seconds();
    TickTimers(0.51f);
    const double PeriodicMs = (FPlatformTime::Seconds() - PeriodicStart) * 1.e3;
    TestEqual(TEXT("All 500 periodic GEs execute in one timer tick"),
        PeriodicTargets.FilterByPredicate([&](const UAbilitySystemComponent* ASC) { return ReadHealth(ASC) == 57.5f; }).Num(),
        NumPeriodic);
    AddInfo(FString::Printf(TEXT("%d periodic GEs in one timer tick total %.3f ms, mean %.3f us"),
        NumPeriodic, PeriodicMs, PeriodicMs * 1000 / NumPeriodic));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuauFlowActorGASExecutionIdentity, "LuauFlow.ActorGAS.InstancedPerExecution",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FLuauFlowActorGASExecutionIdentity::RunTest(const FString&)
{
    FGASTestWorld TestWorld;
    if (!TestTrue(TEXT("Boot GAS instance lifecycle script"), TestWorld.Boot(InstanceLifecycleScript)))
    {
        return false;
    }
    FTestGASActor Actor(*TestWorld.World, true, ULuauFlowGASTestExecutionAbility::StaticClass());
    if (!TestTrue(TEXT("Start an external activation"), Actor.ASC->TryActivateAbility(Actor.Held)))
    {
        return false;
    }
    const auto Initial = Actor.GetHeldInstances();
    if (!TestEqual(TEXT("One external instance before the script step"), Initial.Num(), 1) ||
        !TestTrue(TEXT("Activate the same spec from Luau"), TestWorld.Driver.Step()))
    {
        return false;
    }
    const auto Concurrent = Actor.GetHeldInstances();
    if (!TestEqual(TEXT("Same spec has two concurrent instances"), Concurrent.Num(), 2) ||
        !TestTrue(TEXT("The first external instance is still tracked by GAS"), Concurrent.Contains(Initial[0])))
    {
        return false;
    }
    auto* ScriptInstance = Concurrent[0] == Initial[0] ? Concurrent[1] : Concurrent[0];
    CastChecked<ULuauFlowGASTestAbility>(Initial[0])->Finish();
    TestTrue(TEXT("Step after external completion"), TestWorld.Driver.Step());
    TestTrue(TEXT("External completion cannot consume the script ticket"), Actor.Executor->Reports.IsEmpty());
    TestTrue(TEXT("Script instance continues running"), Actor.GetHeldInstances().Contains(ScriptInstance));

    if (!TestTrue(TEXT("Start another external activation"), Actor.ASC->TryActivateAbility(Actor.Held)))
    {
        return false;
    }
    const auto BeforeCancel = Actor.GetHeldInstances();
    TestEqual(TEXT("Request cancellation of the scripted activation"), Actor.Flow->PostSignal(TEXT("Cancel")),
        lf::BufferStatus::Ok);
    TestTrue(TEXT("Dispatch cancellation"), TestWorld.Driver.Step());
    const auto AfterCancel = Actor.GetHeldInstances();
    TestEqual(TEXT("Two instances were running before cancellation"), BeforeCancel.Num(), 2);
    TestEqual(TEXT("Only the external instance remains after cancellation"), AfterCancel.Num(), 1);
    TestFalse(TEXT("The script instance was cancelled"), AfterCancel.Contains(ScriptInstance));
    TestTrue(TEXT("Deliver the script cancellation"), TestWorld.Driver.Step());
    TestEqual(TEXT("Luau gets exactly one Cancelled result"), Actor.Executor->Reports, TArray<uint8>{12});
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuauFlowActorGASPausedCompletion, "LuauFlow.ActorGAS.DebugPausedCompletion",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FLuauFlowActorGASPausedCompletion::RunTest(const FString&)
{
    FGASTestWorld TestWorld;
    if (!TestTrue(TEXT("Boot GAS script with a debug break"), TestWorld.Boot(InstanceLifecycleScript, true)))
    {
        return false;
    }
    FTestGASActor Actor(*TestWorld.World, true);
    if (!TestTrue(TEXT("Activate from Luau"), TestWorld.Driver.Step()) ||
        !TestTrue(TEXT("Run the next frame until the debug break"), TestWorld.Driver.Step()) ||
        !TestEqual(TEXT("VM is paused"), TestWorld.Flow->GetVMState(), ELuauFlowVMState::DebugPaused))
    {
        return false;
    }
    const auto Instances = Actor.GetHeldInstances();
    if (!TestEqual(TEXT("One held ability while paused"), Instances.Num(), 1))
    {
        return false;
    }
    CastChecked<ULuauFlowGASTestAbility>(Instances[0])->Finish();
    TestTrue(TEXT("Resume the paused frame"), TestWorld.Flow->ResumeDebugStep());
    TestTrue(TEXT("The sealed frame did not contain the completion"), Actor.Executor->Reports.IsEmpty());
    TestTrue(TEXT("Deliver completion on the following frame"), TestWorld.Driver.Step());
    TestEqual(TEXT("Luau receives Succeeded"), Actor.Executor->Reports, TArray<uint8>{10});
    TestTrue(TEXT("Advance another logical frame"), TestWorld.Driver.Step());
    TestEqual(TEXT("The script has one result"), Actor.Executor->Reports, TArray<uint8>{10});
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuauFlowActorGASUnbindNonCancelable, "LuauFlow.ActorGAS.UnbindNonCancelable",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FLuauFlowActorGASUnbindNonCancelable::RunTest(const FString&)
{
    FGASTestWorld TestWorld;
    if (!TestTrue(TEXT("Boot GAS instance lifecycle script"), TestWorld.Boot(InstanceLifecycleScript)))
    {
        return false;
    }
    FTestGASActor Actor(*TestWorld.World, true);
    TestTrue(TEXT("Activate from Luau"), TestWorld.Driver.Step());
    const auto Instances = Actor.GetHeldInstances();
    if (!TestEqual(TEXT("One held ability before unbind"), Instances.Num(), 1))
    {
        return false;
    }
    auto* Ability = CastChecked<ULuauFlowGASTestAbility>(Instances[0]);
    Ability->SetCanBeCanceled(false);
    const auto* GAS = TestWorld.World->GetSubsystem<ULuauFlowGASSubsystem>();
    Actor.Bridge->UnbindFromFlowEntity();
    TestTrue(TEXT("The ability remains active after detach"), Actor.IsHeldActive());
    TestFalse(TEXT("The ASC no longer owns the bridge delegate"), Actor.ASC->OnAbilityEnded.IsBoundToObject(Actor.Bridge));
    TestTrue(TEXT("The subsystem listens for the detached ability"), Actor.ASC->OnAbilityEnded.IsBoundToObject(GAS));
    TestTrue(TEXT("Step after unbind"), TestWorld.Driver.Step());
    TestTrue(TEXT("Luau did not receive a false cancellation"), Actor.Executor->Reports.IsEmpty());
    Ability->Finish();
    TestFalse(TEXT("The subsystem removes its delegate after the last ability ends"),
        Actor.ASC->OnAbilityEnded.IsBoundToObject(GAS));
    TestTrue(TEXT("Step after the detached ability ends"), TestWorld.Driver.Step());
    TestEqual(TEXT("Luau receives Succeeded for the original activation"), Actor.Executor->Reports, TArray<uint8>{10});
    TestTrue(TEXT("Advance another logical frame"), TestWorld.Driver.Step());
    TestEqual(TEXT("Luau has exactly one result"), Actor.Executor->Reports, TArray<uint8>{10});
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuauFlowActorGASWorldOptIn, "LuauFlow.ActorGAS.WorldOptIn",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FLuauFlowActorGASWorldOptIn::RunTest(const FString&)
{
    const auto CheckWorld = [this](const TCHAR* Entry, ELuauFlowCompletionAuthority Authority, bool bExpectGAS)
    {
        FGASTestWorld TestWorld;
        FLuauFlowWorldConfig Config;
        Config.EntryModule = Entry;
        Config.CompletionAuthority = Authority;
        Config.StepDriverMode = ELuauFlowStepDriver::ExternalLogicFrame;
        Config.bEnableNativeCodegen = false;
        Config.ScriptWatchdogMs = 0;
        if (!TestTrue(TEXT("Register an external step driver"), TestWorld.Flow->RegisterStepDriverProvider(TestWorld.Driver)) ||
            !TestTrue(FString::Printf(TEXT("Boot %s with authority %d"), Entry, static_cast<int32>(Authority)),
                TestWorld.Flow->BootWithConfig(Config)))
        {
            return;
        }
        FTestGASActor Actor(*TestWorld.World, true);
        TestEqual(TEXT("Local GAS bridge availability"), Actor.Bridge->BindToFlowEntity(), bExpectGAS);
    };

    CheckWorld(TEXT("@luauflow/boot"), ELuauFlowCompletionAuthority::HostExecutor, false);
    CheckWorld(TEXT("@luauflow-actor-gas/boot"), ELuauFlowCompletionAuthority::HostExecutor, true);
    CheckWorld(TEXT("@luauflow-actor-gas/boot"), ELuauFlowCompletionAuthority::ProjectSimulation, false);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuauFlowActorGASRejectsNonAuthoritativeSource,
    "LuauFlow.ActorGAS.ApplyEffectRejectsNonAuthoritativeSource",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FLuauFlowActorGASRejectsNonAuthoritativeSource::RunTest(const FString&)
{
    using lf::gen::Core::ActionResult;
    FGASTestWorld TestWorld;
    if (!TestTrue(TEXT("Boot with AllSimulationNodes"),
            TestWorld.Boot(NonAuthoritativeSourceScript, false, false, ELuauFlowVMNodePolicy::AllSimulationNodes)))
    {
        return false;
    }
    TestEqual(TEXT("Completion flows through HostExecutor"), TestWorld.Flow->GetCompletionAuthority(),
        ELuauFlowCompletionAuthority::HostExecutor);

    FTestGASActor Source(*TestWorld.World, true);
    FTestGASActor Target(*TestWorld.World, true);
    Source.Actor->SetReplicates(true);
    Source.ASC->SetIsReplicated(true);
    Source.Actor->SetRole(ROLE_SimulatedProxy);
    Source.ASC->CacheIsNetSimulated();
    if (!TestFalse(TEXT("The replicated source ASC lacks authority"), Source.ASC->IsOwnerActorAuthoritative()) ||
        !TestTrue(TEXT("The local target ASC has authority"), Target.ASC->IsOwnerActorAuthoritative()) ||
        !TestTrue(TEXT("Spawn both scripted entities"), TestWorld.Driver.Step()))
    {
        return false;
    }

    const auto Health = ULuauFlowGASTestAttributes::GetHealthAttribute();
    const float SourceHealth = Source.ASC->GetNumericAttribute(Health);
    const float TargetHealth = Target.ASC->GetNumericAttribute(Health);
    Source.Flow->PostSignal(TEXT("TargetEffect"), 1, Target.Actor);
    TestTrue(TEXT("Dispatch self and target effects"), TestWorld.Driver.Step());
    TestTrue(TEXT("Deliver exactly one ActionDone"), TestWorld.Driver.Step());
    TestTrue(TEXT("No later ActionDone"), TestWorld.Driver.Step());
    TestEqual(TEXT("The Actor script receives Failed"), Source.Executor->Reports,
        (TArray<uint8>{50 + static_cast<uint8>(ActionResult::Failed)}));
    TestEqual(TEXT("The source retains its health"), Source.ASC->GetNumericAttribute(Health), SourceHealth);
    TestEqual(TEXT("The target retains its health"), Target.ASC->GetNumericAttribute(Health), TargetHealth);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FLuauFlowActorGASApplyEffectToTargetMatrix, "LuauFlow.ActorGAS.ApplyEffectToTargetMatrix",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FLuauFlowActorGASApplyEffectToTargetMatrix::RunTest(const FString&)
{
    using lf::gen::Core::ActionResult;
    using lf::gen::ActorGAS::Id::ApplyEffectToTarget;
    FGASTestWorld TestWorld;
    if (!TestTrue(TEXT("Boot the target-effect matrix with the world tick driver"), TestWorld.Boot(TargetEffectScript, false, true)))
    {
        return false;
    }
    UWorld& World = *TestWorld.World;
    uint64 Ticks = 0;
    const auto Tick = [&]
    {
        const TGuardValue<uint64> FrameCounter(GFrameCounter, GFrameCounter + ++Ticks);
        World.Tick(LEVELTICK_All, 0.016f);
    };

    FTestGASActor Source(World, true);
    FTestGASActor EntityTarget(World, true);
    FTestGASActor PooledSlot(World, true);
    FGASTestWorld OtherWorld;
    AActor* CrossWorldActor = OtherWorld.World->SpawnActor<AActor>();
    AActor* Avatar = World.SpawnActor<AActor>();
    AActor* Weapon = World.SpawnActor<AActor>();
    AActor* ExpiringSlotActor = World.SpawnActor<AActor>();
    auto* ExpiringSlotASC = NewObject<UAbilitySystemComponent>(ExpiringSlotActor);
    ExpiringSlotASC->RegisterComponent();
    ExpiringSlotASC->InitAbilityActorInfo(ExpiringSlotActor, ExpiringSlotActor);
    ExpiringSlotASC->AddAttributeSetSubobject(NewObject<ULuauFlowGASTestAttributes>(ExpiringSlotActor));
    AActor* ActorWithoutASC = World.SpawnActor<AActor>();
    AActor* HitActor = World.SpawnActor<AActor>();
    UAbilitySystemComponent* HitASC = NewObject<UAbilitySystemComponent>(HitActor);
    HitASC->RegisterComponent();
    HitASC->InitAbilityActorInfo(HitActor, HitActor);
    HitASC->AddAttributeSetSubobject(NewObject<ULuauFlowGASTestAttributes>(HitActor));
    TestNull(TEXT("The hit slot target has no LuauFlow component"), HitActor->FindComponentByClass<ULuauFlowComponent>());

    const auto Health = ULuauFlowGASTestAttributes::GetHealthAttribute();
    Source.ASC->InitAbilityActorInfo(Source.Actor, Avatar);
    Source.ASC->SetNumericAttributeBase(Health, 77.0f);
    Source.Bridge->EffectMap.Add(TEXT("TargetInstant"), ULuauFlowGASTestTargetEffect::StaticClass());
    TestTrue(TEXT("Register the Actor-bound effect whitelist"), Source.Bridge->BindToFlowEntity());

    const auto Immunity = EntityTarget.ASC->ApplyGameplayEffectToSelf(GetDefault<ULuauFlowGASTestImmunityEffect>(),
        1.0f, EntityTarget.ASC->MakeEffectContext());
    TestTrue(TEXT("The entity target has active immunity to the designated effect"), Immunity.IsValid());
    int32 ImmunityBlocks = 0;
    const FDelegateHandle ImmunityObserver = EntityTarget.ASC->OnImmunityBlockGameplayEffectDelegate.AddLambda(
        [&](const FGameplayEffectSpec&, const FActiveGameplayEffect*) { ++ImmunityBlocks; });
    ON_SCOPE_EXIT { EntityTarget.ASC->OnImmunityBlockGameplayEffectDelegate.Remove(ImmunityObserver); };

    struct FApplication
    {
        UAbilitySystemComponent* Target;
        UAbilitySystemComponent* Source;
        FGameplayEffectContextHandle Context;
        FActiveGameplayEffectHandle Handle;
        float Power;
        float Bonus;
        float Level;
        float Period;
    };
    TArray<FApplication> Applications;
    const auto Observe = [&](UAbilitySystemComponent* Target)
    {
        return Target->OnGameplayEffectAppliedDelegateToSelf.AddLambda(
            [&, Target](UAbilitySystemComponent* From, const FGameplayEffectSpec& Spec, FActiveGameplayEffectHandle Handle)
            {
                Applications.Add({Target, From, Spec.GetContext(), Handle,
                    Spec.GetSetByCallerMagnitude(TAG_LuauFlowGASTestWatched, false),
                    Spec.GetSetByCallerMagnitude(TAG_LuauFlowGASTestIgnored, false), Spec.GetLevel(), Spec.GetPeriod()});
            });
    };
    const FDelegateHandle EntityObserver = Observe(EntityTarget.ASC);
    const FDelegateHandle HitObserver = Observe(HitASC);
    ON_SCOPE_EXIT
    {
        EntityTarget.ASC->OnGameplayEffectAppliedDelegateToSelf.Remove(EntityObserver);
        HitASC->OnGameplayEffectAppliedDelegateToSelf.Remove(HitObserver);
    };

    TArray<uint64> EmittingSubjects;
    uint64 GhostDrops = 0;
    const FDelegateHandle OutboundObserver = TestWorld.Flow->OnOutboundReadyDelegate.AddLambda(
        [&](const uint8* Data, uint32 Size, uint32 Count, uint32)
        {
            GhostDrops = TestWorld.Flow->GetDebugGhostDrops();
            std::size_t Offset = sizeof(lf::FrameHeader);
            for (uint32 Index = 0; Index < Count && Offset + sizeof(lf::MessageHeader) <= Size; ++Index)
            {
                const auto Header = lf::ReadUnaligned<lf::MessageHeader>(Data + Offset);
                if (Header.MessageId == ApplyEffectToTarget)
                {
                    EmittingSubjects.Add(Header.GetTarget().GetEntityId());
                }
                Offset += sizeof(lf::MessageHeader) + Header.PayloadSize;
            }
        });
    ON_SCOPE_EXIT { TestWorld.Flow->OnOutboundReadyDelegate.Remove(OutboundObserver); };

    const FGameplayAbilitySpecHandle ParentSpec = Source.ASC->GiveAbility(
        FGameplayAbilitySpec(ULuauFlowGASTestAbility::StaticClass(), 3, INDEX_NONE, Weapon));
    const auto ActivateParent = [&]() -> ULuauFlowGASTestAbility*
    {
        UGameplayAbility* Parent = nullptr;
        TestTrue(TEXT("Activate the source ability"), Source.ASC->InternalTryActivateAbility(ParentSpec, {}, &Parent));
        return Cast<ULuauFlowGASTestAbility>(Parent);
    };

    FLuauFlowAbilityScriptParams Params;
    Params.ScriptModule = TEXT("TargetEffectAbility");
    Params.TargetActor = EntityTarget.Actor;
    Params.Magnitude = 1.0f;
    Params.EffectMap.Add(TEXT("TargetInstant"), ULuauFlowGASTestTargetEffect::StaticClass());
    Params.EffectMap.Add(TEXT("TargetImmune"), ULuauFlowGASTestEffect::StaticClass());
    Params.EffectMap.Add(TEXT("TargetRequiresTag"), ULuauFlowGASTestRequiredTagEffect::StaticClass());
    Params.EffectMap.Add(TEXT("TargetPeriodic"), ULuauFlowGASTestPeriodicEffect::StaticClass());
    Params.AllowedSetByCallerTags = {TAG_LuauFlowGASTestWatched, TAG_LuauFlowGASTestIgnored};
    Params.DefaultSetByCaller.Add(TAG_LuauFlowGASTestWatched, 1.0f);
    Params.DefaultSetByCaller.Add(TAG_LuauFlowGASTestIgnored, 2.0f);
    auto* FirstArray = new FGameplayAbilityTargetData_ActorArray;
    FirstArray->TargetActorArray = {TWeakObjectPtr<AActor>{}, ExpiringSlotActor};
    Params.TargetData.Add(FirstArray);
    const FVector Impact(10.0, 20.0, 30.0);
    auto* HitData = new FGameplayAbilityTargetData_SingleTargetHit(FHitResult(HitActor, nullptr, Impact, FVector::UpVector));
    Params.TargetData.Add(HitData);
    auto* NoASCArray = new FGameplayAbilityTargetData_ActorArray;
    NoASCArray->TargetActorArray.Add(ActorWithoutASC);
    Params.TargetData.Add(NoASCArray);
    Params.TargetData.Add(new FGameplayAbilityTargetData_LocationInfo);
    auto* MixedWorldArray = new FGameplayAbilityTargetData_ActorArray;
    MixedWorldArray->TargetActorArray = {CrossWorldActor, PooledSlot.Actor};
    Params.TargetData.Add(MixedWorldArray);
    Params.TargetData.Add(nullptr);
    auto* TailArray = new FGameplayAbilityTargetData_ActorArray;
    TailArray->TargetActorArray.SetNum(23); // Empty slots 9 through 31.
    TailArray->TargetActorArray.Add(EntityTarget.Actor);
    TailArray->TargetActorArray.Add(HitActor);
    Params.TargetData.Add(TailArray);

    Tick();
    auto* Parent = ActivateParent();
    if (!TestNotNull(TEXT("Find the source ability instance"), Parent)) return false;
    auto* Task = UAbilityTask_RunLuauScript::RunLuauScript(Parent, NAME_None, Params);
    auto* Result = NewObject<ULuauFlowAbilityScriptResultProbe>();
    Task->OnCompleted.AddDynamic(Result, &ULuauFlowAbilityScriptResultProbe::Completed);
    Task->OnFailed.AddDynamic(Result, &ULuauFlowAbilityScriptResultProbe::Failed);
    Task->ReadyForActivation();
    HitData->HitResult.ImpactPoint = FVector::ZeroVector;
    Tick();
    TestEqual(TEXT("Invalid arguments and buffer overflow return before the first valid intent"), EmittingSubjects.Num(), 1);
    TestEqual(TEXT("First frame applies the instant effect to the entity target"), Applications.Num(), 1);
    Tick();
    TestEqual(TEXT("Slot 7 applies to the bound entity before pool reuse"), PooledSlot.ASC->GetNumericAttribute(Health), 119.0f);
    const FLuauFlowHandle OriginalHandle = PooledSlot.Flow->GetHandle();
    PooledSlot.Flow->ResetForPoolReuse();
    TestFalse(TEXT("Pool reset clears the original binding"), PooledSlot.Flow->GetHandle().IsValid());
    PooledSlot.Flow->BindIntentExecutor(PooledSlot.Executor);
    const FLuauFlowHandle NewHandle = PooledSlot.Flow->RebindToNewEntity();
    if (!TestTrue(TEXT("The same Actor and ASC now belong to a new entity"), NewHandle.IsValid() && NewHandle != OriginalHandle))
    {
        return false;
    }
    PooledSlot.ASC->SetNumericAttributeBase(Health, 13.0f);
    const float ExpiringSlotHealth = ExpiringSlotASC->GetNumericAttribute(Health);
    Tick();
    TestEqual(TEXT("Slot 1 leaves the following live target unchanged"), ExpiringSlotASC->GetNumericAttribute(Health),
        ExpiringSlotHealth);
    TestTrue(TEXT("Destroy slot 2 before its intent dispatches"), ExpiringSlotActor->Destroy());
    for (int32 Frame = 0; Frame < 14; ++Frame)
    {
        Tick();
    }
    TestTrue(TEXT("The ability script observed all expected action results"), Result->Completions == 1 &&
        Result->Failures == 0 && Result->Outcome == 16);
    TestEqual(TEXT("The matrix dispatched sixteen valid wire intents"), EmittingSubjects.Num(), 16);
    TestEqual(TEXT("The old slot did not modify the rebound entity"), PooledSlot.ASC->GetNumericAttribute(Health), 13.0f);
    TestEqual(TEXT("The immunity component rejected the matched instant effect"), ImmunityBlocks, 1);
    if (!TestEqual(TEXT("Only entity instant, slot instant and periodic applied"), Applications.Num(), 3)) return false;

    for (const FApplication& Applied : Applications)
    {
        TestTrue(TEXT("The effect retained the source ASC, owner, avatar, weapon and ability instance"),
            Applied.Source == Source.ASC && Applied.Context.GetInstigatorAbilitySystemComponent() == Source.ASC &&
            Applied.Context.GetInstigator() == Source.Actor && Applied.Context.GetEffectCauser() == Avatar &&
            Applied.Context.GetSourceObject() == Weapon && Applied.Context.GetAbilityInstance_NotReplicated() == Parent);
        TestEqual(TEXT("Effect level was passed to the outgoing spec"), Applied.Level, 2.0f);
    }
    TestTrue(TEXT("Instant sentinel is successful without an active handle"), Applications[0].Target == EntityTarget.ASC &&
        Applications[0].Handle.WasSuccessfullyApplied() && !Applications[0].Handle.IsValid());
    TestNull(TEXT("Entity application has no hit result"), Applications[0].Context.GetHitResult());
    const auto* Hit = Applications[1].Context.GetHitResult();
    TestTrue(TEXT("Slot 3 retained its ASC-only target and the original value copy of the hit"),
        Applications[1].Target == HitASC && Hit && Hit->GetActor() == HitActor && Hit->ImpactPoint == Impact);
    for (int32 Index = 0; Index < 2; ++Index)
    {
        TestEqual(TEXT("Dynamic SetByCaller overrides activation power"), Applications[Index].Power, 7.5f);
        TestEqual(TEXT("Dynamic SetByCaller overrides activation bonus"), Applications[Index].Bonus, 3.25f);
    }
    TestEqual(TEXT("The entity target modifier captured source health"), EntityTarget.ASC->GetNumericAttribute(Health), 119.0f);
    TestEqual(TEXT("The slot target modifier captured source health"), HitASC->GetNumericAttribute(Health), 119.0f);
    TestTrue(TEXT("The duration and periodic effect joined the active container"), Applications[2].Handle.IsValid() &&
        Applications[2].Handle.WasSuccessfullyApplied() && Applications[2].Period == 0.5f &&
        EntityTarget.ASC->GetActiveGameplayEffect(Applications[2].Handle));
    TestNull(TEXT("The slot hit did not leak to another application"), Applications[2].Context.GetHitResult());
    TestEqual(TEXT("The empty wire map retains activation power"), Applications[2].Power, 1.0f);
    TestEqual(TEXT("The empty wire map retains activation bonus"), Applications[2].Bonus, 2.0f);
    Parent->Finish();

    Source.Flow->PostSignal(TEXT("TargetEffect"), 1, EntityTarget.Actor);
    Tick();
    Tick();
    TestTrue(TEXT("The Actor-bound Entity branch applies with the bound source ASC context"), Applications.Num() == 4 &&
        Applications.Last().Target == EntityTarget.ASC && Applications.Last().Source == Source.ASC &&
        Applications.Last().Context.GetInstigator() == Source.Actor && Applications.Last().Context.GetEffectCauser() == Avatar);
    Source.Flow->PostSignal(TEXT("TargetEffect"), 2);
    Tick();
    Tick();
    TestEqual(TEXT("The Actor bridge reports Entity success and Slot rejection"), Source.Executor->Reports,
        (TArray<uint8>{50 + static_cast<uint8>(ActionResult::Succeeded), 50 + static_cast<uint8>(ActionResult::Failed)}));

    FTestGASActor ExpiredSubject(World, true);
    ExpiredSubject.Bridge->EffectMap.Add(TEXT("TargetInstant"), ULuauFlowGASTestTargetEffect::StaticClass());
    TestTrue(TEXT("Bind the subject that will expire during dispatch"), ExpiredSubject.Bridge->BindToFlowEntity());
    Tick();
    const auto ExpiringId = ExpiredSubject.Flow->GetHandle().GetEntityId();
    const auto DestroySubject = EntityTarget.ASC->OnGameplayEffectAppliedDelegateToSelf.AddLambda(
        [&](UAbilitySystemComponent*, const FGameplayEffectSpec&, FActiveGameplayEffectHandle) { ExpiredSubject.Actor->Destroy(); });
    const uint64 GhostsBeforeDestruction = GhostDrops;
    EmittingSubjects.Reset();
    Source.Flow->PostSignal(TEXT("TargetEffect"), 1, EntityTarget.Actor);
    ExpiredSubject.Flow->PostSignal(TEXT("TargetEffect"), 1, EntityTarget.Actor);
    Tick();
    // The next frame processes the despawn and can emit its own stale CancelAction.
    TestEqual(TEXT("Core dropped the stale intent once in the dispatch frame"), GhostDrops - GhostsBeforeDestruction, uint64{1});
    EntityTarget.ASC->OnGameplayEffectAppliedDelegateToSelf.Remove(DestroySubject);
    Tick();
    TestEqual(TEXT("Both intents were emitted before the first application destroyed the second subject"), EmittingSubjects,
        (TArray<uint64>{Source.Flow->GetHandle().GetEntityId(), ExpiringId}));
    TestTrue(TEXT("The expired subject was dropped with no application or result"), Applications.Num() == 5 &&
        ExpiredSubject.Executor->Reports.IsEmpty() && !TestWorld.Flow->ResolveHandleById(ExpiringId).IsValid());

    Parent = ActivateParent();
    if (!TestNotNull(TEXT("Reactivate the source ability"), Parent)) return false;
    Params.Magnitude = 2.0f;
    Params.TargetData.Clear();
    Task = UAbilityTask_RunLuauScript::RunLuauScript(Parent, NAME_None, Params);
    Task->ReadyForActivation();
    int32 ReentrantEnds = 0;
    const auto EndParent = EntityTarget.ASC->OnGameplayEffectAppliedDelegateToSelf.AddLambda(
        [&](UAbilitySystemComponent*, const FGameplayEffectSpec&, FActiveGameplayEffectHandle) { ++ReentrantEnds; Parent->Finish(); });
    const uint64 GhostsBeforeCompletion = GhostDrops;
    EmittingSubjects.Reset();
    Tick();
    TestEqual(TEXT("The effect submitted the expired ticket once in the dispatch frame"), GhostDrops - GhostsBeforeCompletion, uint64{1});
    EntityTarget.ASC->OnGameplayEffectAppliedDelegateToSelf.Remove(EndParent);
    Tick();
    TestTrue(TEXT("The apply callback synchronously ended the parent and released the task binding"), ReentrantEnds == 1 &&
        Applications.Num() == 6 && !Parent->IsActive() && Task->GetState() == EGameplayTaskState::Finished &&
        EmittingSubjects.Num() == 1 && !TestWorld.Flow->ResolveHandleById(EmittingSubjects.Last()).IsValid());
    TestEqual(TEXT("The runtime survived both synchronous teardown paths"), TestWorld.Flow->GetVMState(), ELuauFlowVMState::Running);
    return true;
}

#endif
