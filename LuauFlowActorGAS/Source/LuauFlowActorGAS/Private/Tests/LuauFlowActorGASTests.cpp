// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#include "LuauFlowGASTestTypes.h"

#include "AbilitySystemComponent.h"
#include "GameplayEffectExtension.h"
#include "NativeGameplayTags.h"
#include "ScalableFloat.h"
#include "UObject/UnrealType.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(LuauFlowGASTestTypes)

namespace
{
UE_DEFINE_GAMEPLAY_TAG_STATIC(TAG_LuauFlowGASTestBlocksHeal, "LuauFlow.Test.GAS.State.BlocksHeal");
}

FGameplayAttribute ULuauFlowGASTestAttributes::GetHealthAttribute()
{
    return FGameplayAttribute(FindFProperty<FProperty>(StaticClass(),
        GET_MEMBER_NAME_CHECKED(ULuauFlowGASTestAttributes, Health)));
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

#if WITH_DEV_AUTOMATION_TESTS

#include "Abilities/GameplayAbilityTypes.h"
#include "Containers/Array.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameplayAbilitySpec.h"
#include "GameplayEffectTypes.h"
#include "HAL/FileManager.h"
#include "LuauFlowActorInterfaces.h"
#include "LuauFlowComponent.h"
#include "LuauFlowGASBridge.h"
#include "LuauFlowGASSubsystem.h"
#include "LuauFlowStepDriver.h"
#include "LuauFlowSubsystem.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Guid.h"
#include "Misc/Paths.h"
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
local expected = { 0, 2, 0, 1, 1, 1, 0, 1, 1, 0 }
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
            assert(receipts == expected[frame], "Unexpected ActionDone count at frame " .. frame)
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
    FGASTestWorld()
    {
        const auto Values = UWorld::InitializationValues().InitializeScenes(false).CreatePhysicsScene(false)
            .CreateNavigation(false).CreateAISystem(false).ShouldSimulatePhysics(false);
        World = UWorld::CreateWorld(EWorldType::Game, false, NAME_None, nullptr, true, ERHIFeatureLevel::Num, &Values);
        GEngine->CreateNewWorldContext(World->WorldType).SetCurrentWorld(World);
        Flow = World->GetSubsystem<ULuauFlowSubsystem>();
    }

    ~FGASTestWorld()
    {
        World->DestroyWorld(false);
        GEngine->DestroyWorldContext(World);
        IFileManager::Get().Delete(*Path);
    }

    bool Boot(const TCHAR* Script = RoundtripScript, bool bPause = false)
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
        Config.StepDriverMode = ELuauFlowStepDriver::ExternalLogicFrame;
        Config.bEnableNativeCodegen = false;
        Config.ScriptWatchdogMs = 0;
        return IFileManager::Get().MakeDirectory(*Directory, true) &&
            FFileHelper::SaveStringToFile(Script, *Path, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM) &&
            Flow->RegisterStepDriverProvider(Driver) && Flow->BootWithConfig(Config);
    }

    FGASTestDriver Driver;
    UWorld* World = nullptr;
    ULuauFlowSubsystem* Flow = nullptr;
    FString Path;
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

#endif
