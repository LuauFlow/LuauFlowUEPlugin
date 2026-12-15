// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#include "AbilityTask_RunLuauScript.h"

#include "Abilities/GameplayAbility.h"
#include "AbilitySystemComponent.h"
#include "Async/Async.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameplayEffect.h"
#include "Generated/ActorGAS.buffer.gen.hpp"
#include "LuauFlowActorSubsystem.h"
#include "LuauFlowComponent.h"
#include "LuauFlowGASBridge.h"
#include "LuauFlowGASSubsystem.h"
#include "LuauFlowSubsystem.h"
#include "LuauFlowUEConvert.h"
#include "UObject/UnrealType.h"
#include "luauflow/buffer.hpp"

#include UE_INLINE_GENERATED_CPP_BY_NAME(AbilityTask_RunLuauScript)

namespace
{
namespace ActorGAS = lf::gen::ActorGAS;
using lf::gen::Core::ActionResult;

bool IsActiveAbilityInstance(const UGameplayAbility& Ability, const FGameplayAbilitySpec& Spec)
{
    if (!Spec.IsActive())
    {
        return false;
    }
    if (Ability.GetInstancingPolicy() != EGameplayAbilityInstancingPolicy::InstancedPerExecution)
    {
        return Ability.IsActive();
    }

    // UE broadcasts ASC OnAbilityEnded before removing the instance from the spec.
    // IsActive() tests UObject validity for this policy, so read the reflected activation state.
    static const FBoolProperty* Active = FindFProperty<FBoolProperty>(UGameplayAbility::StaticClass(), TEXT("bIsActive"));
    static const FBoolProperty* Ending = FindFProperty<FBoolProperty>(UGameplayAbility::StaticClass(), TEXT("bIsAbilityEnding"));
    return Active && Active->GetPropertyValue_InContainer(&Ability) &&
        Ending && !Ending->GetPropertyValue_InContainer(&Ability) && Spec.GetAbilityInstances().Contains(&Ability);
}
}

class FLuauFlowAbilityScriptExecutor final : public ILuauFlowVirtualIntentExecutor
{
public:
    explicit FLuauFlowAbilityScriptExecutor(UAbilityTask_RunLuauScript& InTask) : Task(&InTask) {}

    bool SupportsIntent(uint16 MessageId) const override
    {
        return MessageId == ActorGAS::Id::TryActivateAbility || MessageId == ActorGAS::Id::CancelAbility ||
            MessageId == ActorGAS::Id::ApplyEffect || MessageId == ActorGAS::Id::ApplyEffectToTarget ||
            MessageId == ActorGAS::Id::AbilityScriptFinished;
    }

    bool ExecuteIntent(FLuauFlowHandle Handle, const lf::MessageView& Msg,
        const FLuauFlowActionTicket* Ticket) override
    {
        UAbilityTask_RunLuauScript* Owner = Task.Get();
        if (!Owner || Owner->bFinished || !Owner->Binding || !Owner->Binding->IsActive() ||
            Handle != Owner->Binding->GetHandle())
        {
            return false;
        }
        if (!Owner->IsSourceCurrent())
        {
            Owner->Finish(ActionResult::Failed);
            return false;
        }
        ULuauFlowGASBridge& Bridge = *Owner->ExecutionBridge;
        if (const auto Finish = Msg.ReadAs<ActorGAS::AbilityScriptFinished>())
        {
            const auto* Flow = ULuauFlowSubsystem::Find(Owner->GetWorld(), Owner->InstanceKey);
            const FString Reason = Finish->ReasonTag ? Flow->ResolveName(Finish->ReasonTag) : FString{};
            const FGameplayTag Tag = Reason.IsEmpty() ? FGameplayTag{} :
                FGameplayTag::RequestGameplayTag(FName(*Reason, FNAME_Find), false);
            Owner->Finish(Finish->Result, Tag, Finish->OutcomeCode);
            return true;
        }
        if (const auto Activate = Msg.ReadAs<ActorGAS::TryActivateAbility>(); Activate && Ticket)
        {
            return Bridge.TryActivate(Activate->AbilityTag, *Ticket);
        }
        if (const auto Cancel = Msg.ReadAs<ActorGAS::CancelAbility>())
        {
            return Bridge.CancelByTag(Cancel->AbilityTag);
        }
        if (const auto Effect = Msg.ReadAs<ActorGAS::ApplyEffect>())
        {
            return Bridge.ApplyEffect(Effect->EffectName, Effect->Level);
        }
        if (Msg.MessageId == ActorGAS::Id::ApplyEffectToTarget && Ticket)
        {
            return Owner->ApplyEffectToTarget(Msg, *Ticket);
        }
        return false;
    }

    void CancelAction(FLuauFlowHandle Handle, uint32 Token) override
    {
        if (UAbilityTask_RunLuauScript* Owner = Task.Get(); Owner && Owner->ExecutionBridge)
        {
            Owner->ExecutionBridge->CancelByToken(Token);
        }
    }

    void OnBindingStopping(FLuauFlowHandle Handle) override
    {
        // Cleanup can run while the task is being destroyed by its ability owner.
        if (UAbilityTask_RunLuauScript* Owner = Task.GetEvenIfUnreachable(); Owner && Owner->ExecutionBridge)
        {
            Owner->ExecutionBridge->DetachVirtualASC();
            if (const UWorld* World = Owner->GetWorld(); !Owner->bFinished && World)
            {
                const auto* Flow = ULuauFlowSubsystem::Find(Owner->GetWorld(), Owner->InstanceKey);
                if (Flow && (Flow->GetVMState() == ELuauFlowVMState::Running ||
                    Flow->GetVMState() == ELuauFlowVMState::DebugPaused))
                {
                    Owner->Finish(ActionResult::Cancelled);
                }
            }
        }
    }

    void HandleRequestDespawn(FLuauFlowHandle Handle, uint8 Reason) override
    {
        if (UAbilityTask_RunLuauScript* Owner = Task.Get())
        {
            Owner->Finish(ActionResult::Cancelled, {}, Reason);
        }
    }

    void OnRuntimeUnavailable(uint64 OldRuntimeId, ELuauFlowRuntimeUnavailableReason Reason) override
    {
        if (UAbilityTask_RunLuauScript* Owner = Task.Get())
        {
            Owner->Finish(ActionResult::Failed);
        }
    }

private:
    TWeakObjectPtr<UAbilityTask_RunLuauScript> Task;
};

UAbilityTask_RunLuauScript* UAbilityTask_RunLuauScript::RunLuauScript(UGameplayAbility* OwningAbility,
    FName TaskInstanceName, const FLuauFlowAbilityScriptParams& InParams)
{
    if (!OwningAbility)
    {
        return nullptr;
    }
    UAbilityTask_RunLuauScript* Task = NewAbilityTask<UAbilityTask_RunLuauScript>(OwningAbility, TaskInstanceName);
    Task->Params = InParams;
    return Task;
}

void UAbilityTask_RunLuauScript::Activate()
{
    if (!IsInGameThread())
    {
        AsyncTask(ENamedThreads::GameThread, [WeakThis = TWeakObjectPtr<UAbilityTask_RunLuauScript>(this)]
        {
            if (auto* Self = WeakThis.Get(); Self && !Self->IsFinished() && !Self->Binding)
            {
                Self->Finish(ActionResult::Failed);
            }
        });
        return;
    }
    if (bFinished || Binding || IsFinished())
    {
        return;
    }
    if (!IsValid(Ability) || !Ability->IsInstantiated())
    {
        Finish(ActionResult::Failed);
        return;
    }

    const FGameplayAbilityActorInfo* ActorInfo = Ability->GetCurrentActorInfo();
    UAbilitySystemComponent* ASC = ActorInfo ? ActorInfo->AbilitySystemComponent.Get() : nullptr;
    const FGameplayAbilitySpec* Spec = ASC ? ASC->FindAbilitySpecFromHandle(Ability->GetCurrentAbilitySpecHandle()) : nullptr;
    if (!Spec || !IsActiveAbilityInstance(*Ability, *Spec))
    {
        Finish(ActionResult::Failed);
        return;
    }

    const FGameplayAbilityActivationInfo ActivationInfo = Ability->GetCurrentActivationInfo();
    UWorld* World = GetWorld();
    auto* Avatar = Ability->GetAvatarActorFromActorInfo();
    ULuauFlowComponent* Component = nullptr;
    if (!ULuauFlowComponent::ResolveOwnerBinding(Avatar, Component))
    {
        Finish(ActionResult::Failed);
        return;
    }
    InstanceKey = Component ? Component->GetBindingRuntimeKey() : Params.RuntimeKey;
    ULuauFlowSubsystem* Flow = ULuauFlowSubsystem::Find(World, InstanceKey);
    ULuauFlowGASSubsystem* GAS = ULuauFlowGASSubsystem::Find(World, InstanceKey);
    if ((Params.RuntimeKey != 0 && Params.RuntimeKey != InstanceKey) ||
        !Ability->HasAuthority(&ActivationInfo) || !Flow || ASC->GetWorld() != World || !GAS || !GAS->IsRunning() ||
        Flow->GetVMState() != ELuauFlowVMState::Running ||
        Flow->GetEntitySpawnPolicy() != ELuauFlowEntitySpawnPolicy::HostLifecycleAuto ||
        Flow->IsDeterministicExecution() || Flow->GetCompletionAuthority() != ELuauFlowCompletionAuthority::HostExecutor ||
        (Flow->GetStepDriverMode() != ELuauFlowStepDriver::DefaultWorldTick &&
         Flow->GetStepDriverMode() != ELuauFlowStepDriver::MassPhase))
    {
        Finish(ActionResult::Failed);
        return;
    }

    SourceASC = ASC;
    SourceBinding.TargetActor = Avatar;
    SourceBinding.BindingRuntimeId = Flow->GetRuntimeId();
    SourceBinding.BindingComponent = Component;
    if (Component)
    {
        SourceBinding.BindingHandle = Component->GetHandle();
        SourceBinding.BindingHostEpoch = Component->GetHostEpoch();
    }
    FlattenTargetData(*World, Flow->GetRuntimeId());
    Params.TargetData.Clear();
    SourceSpecHandle = Ability->GetCurrentAbilitySpecHandle();

    // The unregistered adapter owns just this activation's delegates and child abilities.
    ExecutionBridge = NewObject<ULuauFlowGASBridge>(this);
    for (const AActor* Actor : {Ability->GetAvatarActorFromActorInfo(), Ability->GetOwningActorFromActorInfo()})
    {
        if (const auto* Source = Actor ? Actor->FindComponentByClass<ULuauFlowGASBridge>() : nullptr)
        {
            ExecutionBridge->EffectMap = Source->EffectMap;
            ExecutionBridge->AllowedSetByCallerTags = Source->AllowedSetByCallerTags;
            ExecutionBridge->DefaultSetByCaller = Source->DefaultSetByCaller;
            ExecutionBridge->AbilityTags = Source->AbilityTags;
            break;
        }
    }
    if (!Params.EffectMap.IsEmpty())
    {
        ExecutionBridge->EffectMap = MoveTemp(Params.EffectMap);
    }
    if (!Params.AllowedSetByCallerTags.IsEmpty())
    {
        ExecutionBridge->AllowedSetByCallerTags = MoveTemp(Params.AllowedSetByCallerTags);
    }
    ExecutionBridge->DefaultSetByCaller.Append(MoveTemp(Params.DefaultSetByCaller));

    Binding = NewObject<ULuauFlowScriptBinding>(this);
    Binding->RuntimeKey = InstanceKey;
    Binding->ScriptModule = Params.ScriptModule;
    Binding->SpawnFlags = static_cast<uint32>(Params.SpawnFlags);
    Binding->Seed = static_cast<uint32>(Params.Seed);
    Binding->Executor = MakeShared<FLuauFlowAbilityScriptExecutor>(*this);
    if (!Binding->Start(World))
    {
        Finish(ActionResult::Failed);
        return;
    }

    ExecutionBridge->GAS = GAS;
    ExecutionBridge->VirtualBinding = Binding.Get();
    ExecutionBridge->bVirtualBinding = true;
    ExecutionBridge->BoundHandle = Binding->GetHandle();
    ExecutionBridge->BoundEpoch = 1;
    ExecutionBridge->AttachASC(ASC);
    const bool bStarted = PostStarted(*Flow);
    Params.TargetActor = nullptr;
    if (!bStarted)
    {
        Finish(ActionResult::Failed);
    }
}

bool UAbilityTask_RunLuauScript::IsSourceCurrent() const
{
    const auto* Flow = ULuauFlowSubsystem::Find(GetWorld(), InstanceKey);
    const auto* Info = IsValid(Ability) ? Ability->GetCurrentActorInfo() : nullptr;
    if (!Flow || Flow->GetRuntimeId() != SourceBinding.BindingRuntimeId || !Info ||
        !SourceASC.IsValid() || Info->AbilitySystemComponent.Get() != SourceASC.Get() ||
        SourceBinding.TargetActor.IsStale() || SourceBinding.TargetActor.Get() != Ability->GetAvatarActorFromActorInfo())
        return false;
    auto* Avatar = SourceBinding.TargetActor.Get();
    ULuauFlowComponent* Component = nullptr;
    if (!ULuauFlowComponent::ResolveOwnerBinding(Avatar, Component)) return false;
    if (SourceBinding.BindingComponent.IsExplicitlyNull()) return !Component;
    return Component && Component == SourceBinding.BindingComponent.Get() &&
        Component->GetBindingRuntimeKey() == InstanceKey && Component->GetHandle() == SourceBinding.BindingHandle &&
        Component->GetHostEpoch() == SourceBinding.BindingHostEpoch;
}

void UAbilityTask_RunLuauScript::FlattenTargetData(const UWorld& World, uint64 RuntimeId)
{
    constexpr int32 MaxTargetSlots = 32;
    const auto AddSlot = [this, &World, RuntimeId](AActor* Actor, const FHitResult* Hit)
    {
        FLuauFlowTargetSlot& Slot = TargetSlots.AddDefaulted_GetRef();
        if (!IsValid(Actor) || Actor->GetWorld() != &World)
        {
            return;
        }
        Slot.TargetActor = Actor;
        ULuauFlowComponent* Component = nullptr;
        if (!ULuauFlowComponent::ResolveOwnerBinding(Actor, Component)) { Slot.TargetActor = nullptr; return; }
        if (Component)
        {
            if (Component->GetBindingRuntimeKey() != InstanceKey) { Slot.TargetActor = nullptr; return; }
            Slot.BindingComponent = Component;
            Slot.BindingHandle = Component->GetHandle();
            Slot.BindingRuntimeId = RuntimeId;
            Slot.BindingHostEpoch = Component->GetHostEpoch();
        }
        if (Hit)
        {
            Slot.CachedHitResult = *Hit;
            Slot.bHasHitResult = true;
        }
    };
    for (int32 I = 0; I < Params.TargetData.Num() && TargetSlots.Num() < MaxTargetSlots; ++I)
    {
        const FGameplayAbilityTargetData* Data = Params.TargetData.Get(I);
        if (const FHitResult* Hit = Data ? Data->GetHitResult() : nullptr)
        {
            AddSlot(Hit->GetActor(), Hit);
            continue;
        }
        const auto Actors = Data ? Data->GetActors() : TArray<TWeakObjectPtr<AActor>>{};
        if (Actors.IsEmpty())
        {
            AddSlot(nullptr, nullptr);
            continue;
        }
        for (const TWeakObjectPtr<AActor>& Actor : Actors)
        {
            AddSlot(Actor.Get(), nullptr);
            if (TargetSlots.Num() == MaxTargetSlots)
            {
                break;
            }
        }
    }
}

bool UAbilityTask_RunLuauScript::ApplyEffectToTarget(const lf::MessageView& Message, const FLuauFlowActionTicket& Ticket)
{
    auto* GAS = ExecutionBridge->GAS.Get();
    const UWorld* World = GAS ? GAS->GetWorld() : nullptr;
    if (!World || !IsValid(Ability) || Ability->GetWorld() != World || Ability->GetCurrentAbilitySpecHandle() != SourceSpecHandle)
    {
        return false;
    }
    const FGameplayAbilityActorInfo* ActorInfo = Ability->GetCurrentActorInfo();
    UAbilitySystemComponent* ASC = ActorInfo ? ActorInfo->AbilitySystemComponent.Get() : nullptr;
    if (!ASC || ASC != ExecutionBridge->ASC.Get() || ASC->GetWorld() != World)
    {
        return false;
    }
    const FGameplayAbilitySpec* Spec = ASC->FindAbilitySpecFromHandle(SourceSpecHandle);
    if (!Spec || !IsActiveAbilityInstance(*Ability, *Spec))
    {
        return false;
    }

    ActorGAS::ApplyEffectToTargetView Effect;
    ActorGAS::ApplyEffectToTargetPrefixEffectTargetChoice Choice;
    if (!ActorGAS::ApplyEffectToTargetView::TryOpen({Message.Payload, Message.PayloadSize}, Effect) ||
        !Effect.TryGetEffectTarget(Choice))
    {
        return false;
    }
    lf::Handle Entity;
    if (Choice.TryGetEntity(Entity))
    {
        return ExecutionBridge->ApplyEffectToTarget(Effect, GAS->ResolveEffectTarget(Entity), Ticket, Ability);
    }
    uint16 SlotNumber = 0;
    if (!Choice.TryGetSlot(SlotNumber) || SlotNumber == 0 || SlotNumber > TargetSlots.Num())
    {
        return false;
    }
    const FLuauFlowTargetSlot& Slot = TargetSlots[SlotNumber - 1];
    // A stale weak reference still identifies a slot captured with a LuauFlow binding.
    if (!Slot.BindingComponent.IsExplicitlyNull())
    {
        const ULuauFlowComponent* Component = Slot.BindingComponent.Get();
        if (!Component || Component->GetBindingRuntimeKey() != InstanceKey || !Slot.BindingHandle.IsValid() || Component->GetHandle() != Slot.BindingHandle ||
            Component->GetHostEpoch() != Slot.BindingHostEpoch || Ticket.GetRuntimeId() != Slot.BindingRuntimeId)
        {
            return false;
        }
    }
    return ExecutionBridge->ApplyEffectToTarget(Effect, Slot.TargetActor.Get(), Ticket, Ability,
        Slot.bHasHitResult ? &Slot.CachedHitResult : nullptr);
}

bool UAbilityTask_RunLuauScript::PostStarted(ULuauFlowSubsystem& Flow)
{
    constexpr int32 MaxScalars = 64;
    if (Params.CustomScalars.Num() > MaxScalars || !FMath::IsFinite(Params.Magnitude))
    {
        return false;
    }

    TArray<TPair<lf::NameId, float>, TInlineAllocator<MaxScalars>> Sorted;
    for (const auto& Pair : Params.CustomScalars)
    {
        if (!Pair.Key.IsValid() || !FMath::IsFinite(Pair.Value))
        {
            return false;
        }
        const lf::NameId Key = Flow.InternName(Pair.Key.ToString());
        if (Key == 0)
        {
            return false;
        }
        Sorted.Emplace(Key, Pair.Value);
    }
    Sorted.Sort([](const auto& A, const auto& B) { return A.Key < B.Key; });
    lf::NameId Keys[MaxScalars];
    float Values[MaxScalars];
    for (int32 I = 0; I < Sorted.Num(); ++I)
    {
        Keys[I] = Sorted[I].Key;
        Values[I] = Sorted[I].Value;
    }

    const UWorld* World = GetWorld();
    const auto* Actors = ULuauFlowActorSubsystem::Find(World, InstanceKey);
    const auto Resolve = [World, Actors](const AActor* Actor)
    {
        return Actors && IsValid(Actor) && Actor->GetWorld() == World ?
            LuauFlow::FromUE(Actors->ResolveHandleForActor(Actor)) : lf::Handle{};
    };
    const ActorGAS::AbilityScriptStartedPrefix Prefix{
        Resolve(Ability->GetOwningActorFromActorInfo()), Resolve(Ability->GetAvatarActorFromActorInfo()),
        Resolve(Params.TargetActor), static_cast<uint16>(TargetSlots.Num()),
        Params.ParamTag.IsValid() ? Flow.InternName(Params.ParamTag.ToString()) : 0,
        static_cast<float>(Ability->GetAbilityLevel()), Params.Magnitude};
    using Wire = ActorGAS::AbilityScriptStartedView;
    uint8 Payload[Wire::MaxWireSize];
    const auto Count = static_cast<std::size_t>(Sorted.Num());
    uint16 Size = 0;
    return Wire::TryWrite(Payload, Prefix, {Keys, Count}, {Values, Count}, Size) &&
        Binding->WriteInboundRaw(Wire::MessageId, Payload, Size);
}

void UAbilityTask_RunLuauScript::ReleaseBinding()
{
    if (ULuauFlowScriptBinding* ActiveBinding = Binding.Get())
    {
        Binding = nullptr;
        ActiveBinding->Stop();
    }
    ExecutionBridge = nullptr;
    TargetSlots.Reset();
}

void UAbilityTask_RunLuauScript::Finish(ActionResult Result, FGameplayTag Reason, int32 Outcome)
{
    if (bFinished)
    {
        return;
    }
    bFinished = true;
    ReleaseBinding();
    BroadcastResult(Result, Reason, Outcome);
    EndTask();
}

void UAbilityTask_RunLuauScript::BroadcastResult(ActionResult Result, FGameplayTag Reason, int32 Outcome)
{
    if (!IsValid(Ability) || !ShouldBroadcastAbilityTaskDelegates())
    {
        return;
    }
    switch (Result)
    {
    case ActionResult::Succeeded:
        OnCompleted.Broadcast(Reason, Outcome);
        break;
    case ActionResult::Cancelled:
    case ActionResult::Interrupted:
        OnCancelled.Broadcast(Reason, Outcome);
        break;
    default:
        OnFailed.Broadcast(Reason, Outcome);
        break;
    }
}

void UAbilityTask_RunLuauScript::OnDestroy(bool bInOwnerFinished)
{
    if (!bFinished)
    {
        bFinished = true;
        ReleaseBinding();
        BroadcastResult(ActionResult::Cancelled, {}, 0);
    }
    Super::OnDestroy(bInOwnerFinished);
}
