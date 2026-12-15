// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#include "LuauFlowGASBridge.h"

#include "AbilitySystemComponent.h"
#include "AbilitySystemGlobals.h"
#include "Abilities/GameplayAbility.h"
#include "Abilities/GameplayAbilityTypes.h"
#include "ActiveGameplayEffectHandle.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameplayAbilitySpec.h"
#include "GameplayEffect.h"
#include "GameplayEffectTypes.h"
#include "Generated/ActorGAS.buffer.gen.hpp"
#include "LuauFlowActorSubsystem.h"
#include "LuauFlowComponent.h"
#include "LuauFlowGASSubsystem.h"
#include "LuauFlowSubsystem.h"
#include "LuauFlowUEConvert.h"
#include "Math/UnrealMathUtility.h"
#include "Templates/UnrealTemplate.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(LuauFlowGASBridge)

namespace
{
namespace ActorGAS = lf::gen::ActorGAS;
}

void ULuauFlowGASBridge::BeginPlay()
{
    Super::BeginPlay();
    BindToFlowEntity();
}

void ULuauFlowGASBridge::EndPlay(EEndPlayReason::Type EndPlayReason)
{
    UnbindFromFlowEntity();
    Super::EndPlay(EndPlayReason);
}

void ULuauFlowGASBridge::OnComponentDestroyed(bool bDestroyingHierarchy)
{
    UnbindFromFlowEntity();
    Super::OnComponentDestroyed(bDestroyingHierarchy);
}

bool ULuauFlowGASBridge::BindToFlowEntity()
{
    check(IsInGameThread());
    if (bDetachingASC)
    {
        return false;
    }
    UnbindFromFlowEntity();
    UWorld* World = GetWorld();
    AActor* Owner = GetOwner();
    ULuauFlowComponent* Component = nullptr;
    if (!ULuauFlowComponent::ResolveOwnerBinding(Owner, Component)) return false;
    auto* Subsystem = Component ? ULuauFlowGASSubsystem::Find(World, Component->GetBindingRuntimeKey()) : nullptr;
    return Subsystem && Component && Subsystem->RegisterBridge(*Component, *this);
}

void ULuauFlowGASBridge::UnbindFromFlowEntity()
{
    check(IsInGameThread());
    if (ULuauFlowGASSubsystem* Subsystem = GAS.Get())
    {
        Subsystem->UnregisterBridge(*this);
    }
}
void ULuauFlowGASBridge::AttachASC(UAbilitySystemComponent* SourceASC)
{
    if (ASC.IsValid() || bDetachingASC || !GAS.IsValid())
    {
        return;
    }
    UAbilitySystemComponent* Component = SourceASC ? SourceASC : UAbilitySystemGlobals::GetAbilitySystemComponentFromActor(GetOwner());
    if (!IsValid(Component))
    {
        return;
    }

    ASC = Component;
    ULuauFlowSubsystem& Flow = *GAS->Flow;
    for (const auto& Pair : AttributeMap)
    {
        if (!Pair.Key.IsNone() && Pair.Value.IsValid() && !Pair.Value.IsSystemAttribute())
        {
            Attributes.Add(Flow.InternName(Pair.Key.ToString()), Pair.Value);
        }
    }
    for (const auto& Pair : EffectMap)
    {
        if (!Pair.Key.IsNone() && Pair.Value)
        {
            Effects.Add(Flow.InternName(Pair.Key.ToString()), Pair.Value.Get());
        }
    }
    for (const FGameplayTag Tag : AllowedSetByCallerTags)
    {
        if (Tag.IsValid())
        {
            if (const lf::NameId Name = Flow.InternName(Tag.ToString()))
            {
                SetByCallerTags.Add(Name, Tag);
            }
        }
    }

    const auto CacheAbilityTag = [&Flow, this](FGameplayTag Tag)
    {
        if (Tag.IsValid())
        {
            Abilities.Add(Flow.InternName(Tag.ToString()), Tag);
        }
    };
    for (const FGameplayTag Tag : AbilityTags)
    {
        CacheAbilityTag(Tag);
    }
    for (const FGameplayAbilitySpec& Spec : Component->GetActivatableAbilities())
    {
        if (Spec.Ability)
        {
            for (const FGameplayTag Tag : Spec.Ability->GetAssetTags())
            {
                CacheAbilityTag(Tag);
            }
            for (const FGameplayTag Tag : Spec.GetDynamicSpecSourceTags())
            {
                CacheAbilityTag(Tag);
            }
        }
    }

    for (const FGameplayTag Tag : WatchedTags)
    {
        if (Tag.IsValid() && !TagNames.Contains(Tag))
        {
            const lf::NameId Name = Flow.InternName(Tag.ToString());
            TagNames.Add(Tag, Name);
            Tags.Add(Name, Tag);
            TagDelegates.Add(Tag, Component->RegisterGameplayTagEvent(Tag, EGameplayTagEventType::AnyCountChange)
                .AddUObject(this, &ULuauFlowGASBridge::OnTagChanged, ASCGeneration));
        }
    }
    for (const FGameplayTag Tag : WatchedEventTags)
    {
        if (Tag.IsValid() && !EventNames.Contains(Tag))
        {
            EventNames.Add(Tag, Flow.InternName(Tag.ToString()));
            EventFilter.AddTag(Tag);
        }
    }
    if (!EventFilter.IsEmpty())
    {
        EventDelegate = Component->AddGameplayEventTagContainerDelegate(EventFilter,
            FGameplayEventTagMulticastDelegate::FDelegate::CreateUObject(
                this, &ULuauFlowGASBridge::OnGameplayEvent, ASCGeneration));
    }
    // Completion still belongs to this Runtime while ASC delegates run during detach.
    EndedDelegate = Component->OnAbilityEnded.AddUObject(this, &ULuauFlowGASBridge::OnAbilityEnded, ASCGeneration, GAS);
}

void ULuauFlowGASBridge::DetachVirtualASC()
{
    if (bDetachingASC)
    {
        return;
    }
    DetachASC(GAS.Get());
    VirtualBinding.Reset();
    BoundHandle = {};
    BoundEpoch = 0;
}

void ULuauFlowGASBridge::DetachASC(ULuauFlowGASSubsystem* Subsystem)
{
    if (bDetachingASC)
    {
        return;
    }
    TGuardValue<bool> Detaching(bDetachingASC, true);
    TArray<uint32, TInlineAllocator<1>> Tokens;
    for (const FActiveAbility& Active : ActiveAbilities)
    {
        Tokens.Add(Active.Ticket.GetToken());
    }
    for (const uint32 Token : Tokens)
    {
        CancelByToken(Token);
    }

    UAbilitySystemComponent* Component = ASC.Get();
    if (Component && IsValid(Subsystem))
    {
        // Synchronous endings already consumed their tickets through OnAbilityEnded.
        for (const FActiveAbility& Active : ActiveAbilities)
        {
            Subsystem->TrackDetachedAbility(*Component, Active.SpecHandle, Active.Instance, Active.Ticket);
        }
    }

    ++ASCGeneration;
    ASC.Reset();
    if (Component)
    {
        Component->OnAbilityEnded.Remove(EndedDelegate);
        if (EventDelegate.IsValid())
        {
            Component->RemoveGameplayEventTagContainerDelegate(EventFilter, EventDelegate);
        }
        for (const auto& Pair : TagDelegates)
        {
            Component->UnregisterGameplayTagEvent(Pair.Value, Pair.Key, EGameplayTagEventType::AnyCountChange);
        }
    }
    EndedDelegate.Reset();
    EventDelegate.Reset();
    EventFilter.Reset();
    TagDelegates.Reset();
    Attributes.Reset();
    Tags.Reset();
    Abilities.Reset();
    Effects.Reset();
    SetByCallerTags.Reset();
    TagNames.Reset();
    EventNames.Reset();
    ActiveAbilities.Reset();
}

bool ULuauFlowGASBridge::ReadAttribute(lf::NameId Name, float& Value) const
{
    const UAbilitySystemComponent* Component = ASC.Get();
    const FGameplayAttribute* Attribute = Attributes.Find(Name);
    if (!Component || !Attribute || !Component->HasAttributeSetForAttribute(*Attribute))
    {
        return false;
    }
    Value = Component->GetNumericAttribute(*Attribute);
    return true;
}

bool ULuauFlowGASBridge::HasTag(lf::NameId Name) const
{
    const UAbilitySystemComponent* Component = ASC.Get();
    const FGameplayTag* Tag = Name != 0 ? Tags.Find(Name) : nullptr;
    return Component && Tag && Component->GetTagCount(*Tag) > 0;
}

bool ULuauFlowGASBridge::TryActivate(lf::NameId Name, const FLuauFlowActionTicket& Ticket)
{
    const FGameplayTag* Found = Abilities.Find(Name);
    UAbilitySystemComponent* Component = ASC.Get();
    if (!Found || !Component || Ticket.GetHandle() != BoundHandle || Ticket.GetStartEpoch() != BoundEpoch)
    {
        return false;
    }

    const FGameplayTag Tag = *Found;
    const uint64 Generation = ASCGeneration;
    // A newer token supersedes any remaining activation owned by this bridge.
    TArray<uint32, TInlineAllocator<1>> PreviousTokens;
    for (const FActiveAbility& Active : ActiveAbilities)
    {
        PreviousTokens.Add(Active.Ticket.GetToken());
    }
    for (const uint32 Token : PreviousTokens)
    {
        CancelByToken(Token);
    }
    if (GetEventTarget(Generation) != Ticket.GetHandle())
    {
        return false;
    }

    const TWeakObjectPtr<ULuauFlowGASSubsystem> CompletionGAS = GAS;
    // Snapshot spec handles because attempting activation can mutate the granted spec list.
    TArray<FGameplayAbilitySpecHandle, TInlineAllocator<4>> Candidates;
    for (const FGameplayAbilitySpec& Spec : Component->GetActivatableAbilities())
    {
        if (Spec.Ability &&
            (Spec.Ability->GetAssetTags().HasTagExact(Tag) || Spec.GetDynamicSpecSourceTags().HasTagExact(Tag)))
        {
            Candidates.Add(Spec.Handle);
        }
    }

    for (const FGameplayAbilitySpecHandle Handle : Candidates)
    {
        const FGameplayAbilitySpec* Spec = Component->FindAbilitySpecFromHandle(Handle);
        if (!Spec || !Spec->Ability || Spec->PendingRemove || Spec->RemoveAfterActivation)
        {
            continue;
        }

        const auto Policy = Spec->Ability->GetInstancingPolicy();
        if (Policy == EGameplayAbilityInstancingPolicy::InstancedPerExecution)
        {
            const TArray<UGameplayAbility*> PreviousInstances = Spec->GetAbilityInstances();
            FPendingActivation Activation;
            Activation.SpecHandle = Handle;
            UGameplayAbility* Instance = nullptr;
            bool bActivated;
            {
                TGuardValue<FPendingActivation*> Capture(PendingActivation, &Activation);
                // A project callback can activate another instance of the same spec.
                // GAS returns the instance created by this exact activation call.
                bActivated = Component->InternalTryActivateAbility(Handle, FPredictionKey(), &Instance);
            }
            if (bActivated)
            {
                if (!Instance || PreviousInstances.Contains(Instance))
                {
                    return false;
                }
                const FObjectKey Key(Instance);
                const auto* Ended = Activation.EndedInstances.FindByPredicate([&Key](const auto& End)
                {
                    return End.Key == Key;
                });
                if (Generation != ASCGeneration)
                {
                    if (!Ended && IsValid(Component))
                    {
                        CancelAbility(*Component, {Handle, Key, Ticket, Tag});
                        // Unbind can run inside ActivateAbility before GAS returns the new instance.
                        if (ULuauFlowGASSubsystem* Subsystem = CompletionGAS.Get();
                            Subsystem && IsValid(Component))
                        {
                            return Subsystem->TrackDetachedAbility(*Component, Handle, Key, Ticket);
                        }
                    }
                    return false;
                }
                if (Ended)
                {
                    if (ULuauFlowGASSubsystem* Subsystem = CompletionGAS.Get())
                    {
                        Subsystem->SubmitCompletion(Ticket, Ended->Value);
                    }
                }
                else
                {
                    ActiveAbilities.Add({Handle, Key, Ticket, Tag});
                }
                return true;
            }
        }
        else if (!Spec->IsActive())
        {
            UGameplayAbility* Instance = Spec->GetPrimaryInstance();
            if (Policy == EGameplayAbilityInstancingPolicy::InstancedPerActor && !Instance)
            {
                continue;
            }
            // The primary instance (or CDO spec) is known even for synchronous endings.
            ActiveAbilities.Add({Handle, FObjectKey(Instance), Ticket, Tag});
            if (Component->TryActivateAbility(Handle, /*bAllowRemoteActivation=*/false))
            {
                return true;
            }
            ActiveAbilities.RemoveAll([&Ticket](const FActiveAbility& Active)
            {
                return Active.Ticket.GetToken() == Ticket.GetToken();
            });
        }
        if (GetEventTarget(Generation) != Ticket.GetHandle())
        {
            return false;
        }
    }
    return false;
}

bool ULuauFlowGASBridge::CancelByTag(lf::NameId Name)
{
    const FGameplayTag* Tag = Abilities.Find(Name);
    if (!Tag || !ASC.IsValid())
    {
        return false;
    }

    TArray<uint32, TInlineAllocator<1>> Tokens;
    for (const FActiveAbility& Active : ActiveAbilities)
    {
        if (Active.Tag == *Tag)
        {
            Tokens.Add(Active.Ticket.GetToken());
        }
    }
    for (const uint32 Token : Tokens)
    {
        CancelByToken(Token);
    }
    return true;
}

void ULuauFlowGASBridge::CancelByToken(uint32 Token)
{
    UAbilitySystemComponent* Component = ASC.Get();
    const FActiveAbility* Active = ActiveAbilities.FindByPredicate([Token](const FActiveAbility& Candidate)
    {
        return Candidate.Ticket.GetToken() == Token;
    });
    if (Component && Active)
    {
        CancelAbility(*Component, *Active);
    }
}

void ULuauFlowGASBridge::CancelAbility(UAbilitySystemComponent& Component, const FActiveAbility& Active)
{
    const FGameplayAbilitySpecHandle Handle = Active.SpecHandle;
    if (Active.Instance == FObjectKey())
    {
        Component.CancelAbilityHandle(Handle);
    }
    else if (auto* Instance = Cast<UGameplayAbility>(Active.Instance.ResolveObjectPtr());
        Instance && Instance->IsActive() && Component.AbilityActorInfo.IsValid())
    {
        Instance->CancelAbility(Handle, Component.AbilityActorInfo.Get(), Instance->GetCurrentActivationInfo(), true);
    }
}

bool ULuauFlowGASBridge::ApplyEffect(lf::NameId Name, float Level)
{
    const TWeakObjectPtr<UClass>* Effect = Effects.Find(Name);
    UClass* EffectClass = Effect ? Effect->Get() : nullptr;
    UAbilitySystemComponent* Component = ASC.Get();
    if (!Component || !Component->IsOwnerActorAuthoritative() || !EffectClass || !FMath::IsFinite(Level))
    {
        return false;
    }

    const FGameplayEffectSpecHandle Spec = Component->MakeOutgoingSpec(
        TSubclassOf<UGameplayEffect>(EffectClass), Level, Component->MakeEffectContext());
    return Spec.IsValid() && Component->ApplyGameplayEffectSpecToSelf(*Spec.Data).WasSuccessfullyApplied();
}

bool ULuauFlowGASBridge::ApplyEffectToTarget(const ActorGAS::ApplyEffectToTargetView& Effect, AActor* Target,
    const FLuauFlowActionTicket& Ticket, const UGameplayAbility* SourceAbility, const FHitResult* Hit)
{
    ULuauFlowGASSubsystem* Subsystem = GAS.Get();
    UAbilitySystemComponent* SourceASC = ASC.Get();
    const UWorld* World = Subsystem ? Subsystem->GetWorld() : nullptr;
    // GAS checks the target ASC when applying the spec. Validate the source before building it.
    if (!World || !SourceASC || !SourceASC->IsOwnerActorAuthoritative() || SourceASC->GetWorld() != World ||
        !IsValid(Target) || Target->GetWorld() != World)
    {
        return false;
    }
    ULuauFlowComponent* Binding = nullptr;
    if (!ULuauFlowComponent::ResolveOwnerBinding(Target, Binding) ||
        (Binding && Binding->GetBindingRuntimeKey() != Subsystem->GetRuntimeKey())) return false;
    UAbilitySystemComponent* TargetASC = UAbilitySystemGlobals::GetAbilitySystemComponentFromActor(Target);
    if (!IsValid(TargetASC) || TargetASC->GetWorld() != World)
    {
        return false;
    }

    lf::NameId Name = 0;
    float Level = 0.0f;
    if (!Effect.TryGetEffectName(Name) || Name == 0 || !Effect.TryGetLevel(Level) || !FMath::IsFinite(Level))
    {
        return false;
    }
    const TWeakObjectPtr<UClass>* EffectClassEntry = Effects.Find(Name);
    UClass* EffectClass = EffectClassEntry ? EffectClassEntry->Get() : nullptr;
    if (!EffectClass)
    {
        return false;
    }

    TArray<TPair<FGameplayTag, float>, TInlineAllocator<64>> Magnitudes;
    for (const auto& Pair : DefaultSetByCaller)
    {
        if (!Pair.Key.IsValid() || !AllowedSetByCallerTags.Contains(Pair.Key) || !FMath::IsFinite(Pair.Value))
        {
            return false;
        }
        Magnitudes.Emplace(Pair.Key, Pair.Value);
    }
    for (uint16 Index = 0; Index < Effect.SetByCallerCount(); ++Index)
    {
        lf::NameId Key = 0;
        float Value = 0.0f;
        if (!Effect.TryGetSetByCaller(Index, Key, Value) || !FMath::IsFinite(Value))
        {
            return false;
        }
        const FGameplayTag* Tag = SetByCallerTags.Find(Key);
        if (!Tag)
        {
            return false;
        }
        Magnitudes.Emplace(*Tag, Value);
    }

    // GAS delegates can end the source ability and release its binding during application.
    const FLuauFlowActionTicket CopiedTicket = Ticket;
    const TWeakObjectPtr<ULuauFlowSubsystem> CompletionFlow(Subsystem->Flow.Get());
    const TWeakObjectPtr<ULuauFlowGASSubsystem> CompletionGAS(Subsystem);
    FGameplayEffectContextHandle Context;
    if (SourceAbility)
    {
        const TOptional<FHitResult> HitCopy = Hit ? TOptional<FHitResult>(*Hit) : TOptional<FHitResult>();
        Context = SourceAbility->MakeEffectContext(SourceAbility->GetCurrentAbilitySpecHandle(),
            SourceAbility->GetCurrentActorInfo()).Duplicate();
        if (!Context.IsValid())
        {
            return false;
        }
        if (HitCopy.IsSet())
        {
            Context.AddHitResult(HitCopy.GetValue(), true);
        }
    }
    else
    {
        Context = SourceASC->MakeEffectContext();
    }
    const FGameplayEffectSpecHandle Spec = SourceASC->MakeOutgoingSpec(EffectClass, Level, Context);
    if (!Spec.IsValid())
    {
        return false;
    }
    for (const auto& Pair : Magnitudes)
    {
        Spec.Data->SetSetByCallerMagnitude(Pair.Key, Pair.Value);
    }

    const FActiveGameplayEffectHandle Applied = SourceASC->ApplyGameplayEffectSpecToTarget(*Spec.Data, TargetASC);
    if (ULuauFlowGASSubsystem* LiveGAS = CompletionGAS.Get(); LiveGAS && CompletionFlow.IsValid() &&
        LiveGAS->Flow == CompletionFlow.Get())
    {
        using lf::gen::Core::ActionResult;
        LiveGAS->SubmitCompletion(CopiedTicket,
            Applied.WasSuccessfullyApplied() ? ActionResult::Succeeded : ActionResult::Failed);
    }
    return true;
}

FLuauFlowHandle ULuauFlowGASBridge::GetEventTarget(uint64 Generation) const
{
    if (Generation != ASCGeneration || bDetachingASC || !ASC.IsValid() || !GAS.IsValid())
    {
        return {};
    }
    if (bVirtualBinding)
    {
        const ULuauFlowScriptBinding* Binding = VirtualBinding.Get();
        return Binding && Binding->IsActive() && GAS->IsRunning() &&
            Binding->GetRuntimeId() == GAS->Flow->GetRuntimeId() ? Binding->GetHandle() : FLuauFlowHandle{};
    }
    const FLuauFlowHandle Handle = GAS->GetLiveHandle(*this);
    if (BoundHandle.IsValid() &&
        (Handle != BoundHandle || FlowComponent->GetHostEpoch() != BoundEpoch))
    {
        return {};
    }
    return Handle;
}

void ULuauFlowGASBridge::OnTagChanged(FGameplayTag Tag, int32 Count, uint64 Generation)
{
    check(IsInGameThread());
    const FLuauFlowHandle Target = GetEventTarget(Generation);
    if (const lf::NameId* Name = TagNames.Find(Tag); Target.IsValid() && Name)
    {
        const ActorGAS::GameplayTagChanged Payload{*Name, Count};
        GAS->Flow->WriteInboundRaw(Payload.MessageId, Target, &Payload, Payload.WireSize);
    }
}

void ULuauFlowGASBridge::OnGameplayEvent(FGameplayTag Tag, const FGameplayEventData* Event, uint64 Generation)
{
    check(IsInGameThread());
    const FLuauFlowHandle Target = GetEventTarget(Generation);
    if (const lf::NameId* Name = EventNames.Find(Tag); Target.IsValid() && Name && Event)
    {
        const auto Instigator = GAS->Actors->ResolveHandleForActor(Event->Instigator.Get());
        const ActorGAS::GameplayEventReceived Payload{*Name, LuauFlow::FromUE(Instigator), Event->EventMagnitude};
        GAS->Flow->WriteInboundRaw(Payload.MessageId, Target, &Payload, Payload.WireSize);
    }
}

void ULuauFlowGASBridge::OnAbilityEnded(const FAbilityEndedData& Data, uint64 Generation,
    TWeakObjectPtr<ULuauFlowGASSubsystem> CompletionGAS)
{
    check(IsInGameThread());
    UGameplayAbility* Ability = Data.AbilityThatEnded.Get();
    if (Generation != ASCGeneration || !Ability)
    {
        return;
    }
    const bool bIsCDO = Ability->HasAnyFlags(RF_ClassDefaultObject);
    const FObjectKey Instance(bIsCDO ? nullptr : Ability);
    const int32 Index = ActiveAbilities.IndexOfByPredicate([&](const FActiveAbility& Active)
    {
        return Active.SpecHandle == Data.AbilitySpecHandle && Active.Instance == Instance;
    });
    if (Index != INDEX_NONE)
    {
        const FLuauFlowActionTicket Ticket = ActiveAbilities[Index].Ticket;
        ActiveAbilities.RemoveAt(Index);
        if (ULuauFlowGASSubsystem* Subsystem = CompletionGAS.Get())
        {
            Subsystem->SubmitCompletion(Ticket, Data.bWasCancelled);
        }
    }
    else if (!bIsCDO && PendingActivation && PendingActivation->SpecHandle == Data.AbilitySpecHandle)
    {
        PendingActivation->EndedInstances.Emplace(Instance, Data.bWasCancelled);
    }
}

