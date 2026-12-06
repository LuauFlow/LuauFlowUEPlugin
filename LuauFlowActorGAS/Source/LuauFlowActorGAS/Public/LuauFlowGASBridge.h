// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#pragma once

#include "AttributeSet.h"
#include "Components/ActorComponent.h"
#include "Containers/Array.h"
#include "Containers/Map.h"
#include "Delegates/IDelegateInstance.h"
#include "GameplayAbilitySpecHandle.h"
#include "GameplayTagContainer.h"
#include "LuauFlowTypes.h"
#include "Templates/SubclassOf.h"
#include "UObject/ObjectKey.h"
#include "UObject/WeakObjectPtr.h"
#include "UObject/WeakObjectPtrTemplates.h"
#include "luauflow/types.hpp"
#include "LuauFlowGASBridge.generated.h"

class UAbilitySystemComponent;
class UGameplayAbility;
class UGameplayEffect;
class ULuauFlowComponent;
class ULuauFlowGASSubsystem;
class ULuauFlowScriptBinding;
struct FAbilityEndedData;
struct FGameplayEventData;
struct FHitResult;
namespace lf::gen::ActorGAS { class ApplyEffectToTargetView; }

UCLASS(ClassGroup = (LuauFlow), meta = (BlueprintSpawnableComponent))
class LUAUFLOWACTORGAS_API ULuauFlowGASBridge : public UActorComponent
{
    GENERATED_BODY()

public:
    UPROPERTY(EditAnywhere, Category = "LuauFlow|GAS")
    TMap<FName, FGameplayAttribute> AttributeMap;

    UPROPERTY(EditAnywhere, Category = "LuauFlow|GAS")
    TArray<FGameplayTag> WatchedTags;

    UPROPERTY(EditAnywhere, Category = "LuauFlow|GAS")
    TArray<FGameplayTag> WatchedEventTags;

    // Tags on already granted abilities are picked up automatically at bind time.
    UPROPERTY(EditAnywhere, Category = "LuauFlow|GAS")
    TArray<FGameplayTag> AbilityTags;

    UPROPERTY(EditAnywhere, Category = "LuauFlow|GAS")
    TMap<FName, TSubclassOf<UGameplayEffect>> EffectMap;

    UPROPERTY(EditAnywhere, Category = "LuauFlow|GAS")
    TArray<FGameplayTag> AllowedSetByCallerTags;

    UPROPERTY(EditAnywhere, Category = "LuauFlow|GAS")
    TMap<FGameplayTag, float> DefaultSetByCaller;

    // Bind again after replacing the ASC, changing the whitelist, or reusing a pooled owner.
    bool BindToFlowEntity();
    // Call before explicitly detaching or migrating the owner's LuauFlow component.
    void UnbindFromFlowEntity();

protected:
    void BeginPlay() override;
    void EndPlay(EEndPlayReason::Type EndPlayReason) override;
    void OnComponentDestroyed(bool bDestroyingHierarchy) override;

private:
    friend class ULuauFlowGASSubsystem;
    friend class FLuauFlowGASDispatcher;
    friend class FLuauFlowGASQueryProvider;
    friend class FLuauFlowAbilityScriptExecutor;
    friend class UAbilityTask_RunLuauScript;
    struct FActiveAbility
    {
        FGameplayAbilitySpecHandle SpecHandle;
        FObjectKey Instance; // Empty only for a non-instanced CDO.
        FLuauFlowActionTicket Ticket;
        FGameplayTag Tag;
    };

    struct FPendingActivation
    {
        FGameplayAbilitySpecHandle SpecHandle;
        TArray<TPair<FObjectKey, bool>, TInlineAllocator<1>> EndedInstances;
    };

    void AttachASC(UAbilitySystemComponent* SourceASC = nullptr);
    void DetachASC(ULuauFlowGASSubsystem* Subsystem);
    void DetachVirtualASC();
    bool ReadAttribute(lf::NameId Name, float& Value) const;
    bool HasTag(lf::NameId Name) const;
    bool TryActivate(lf::NameId Name, const FLuauFlowActionTicket& Ticket);
    bool CancelByTag(lf::NameId Name);
    void CancelByToken(uint32 Token);
    bool ApplyEffect(lf::NameId Name, float Level);
    bool ApplyEffectToTarget(const lf::gen::ActorGAS::ApplyEffectToTargetView& Effect, AActor* Target,
        const FLuauFlowActionTicket& Ticket, const UGameplayAbility* SourceAbility = nullptr,
        const FHitResult* Hit = nullptr);
    static void CancelAbility(UAbilitySystemComponent& Component, const FActiveAbility& Active);
    FLuauFlowHandle GetEventTarget(uint64 Generation) const;
    void OnTagChanged(FGameplayTag Tag, int32 Count, uint64 Generation);
    void OnGameplayEvent(FGameplayTag Tag, const FGameplayEventData* Event, uint64 Generation);
    void OnAbilityEnded(const FAbilityEndedData& Data, uint64 Generation,
        TWeakObjectPtr<ULuauFlowGASSubsystem> CompletionGAS);

    TWeakObjectPtr<ULuauFlowGASSubsystem> GAS;
    TWeakObjectPtr<ULuauFlowComponent> FlowComponent;
    TWeakObjectPtr<ULuauFlowScriptBinding> VirtualBinding;
    TWeakObjectPtr<UAbilitySystemComponent> ASC;
    FLuauFlowHandle BoundHandle;
    uint16 BoundEpoch = 0;

    TMap<lf::NameId, FGameplayAttribute> Attributes;
    TMap<lf::NameId, FGameplayTag> Tags;
    TMap<lf::NameId, FGameplayTag> Abilities;
    TMap<lf::NameId, TWeakObjectPtr<UClass>> Effects;
    TMap<lf::NameId, FGameplayTag> SetByCallerTags;
    TMap<FGameplayTag, lf::NameId> TagNames;
    TMap<FGameplayTag, lf::NameId> EventNames;
    FGameplayTagContainer EventFilter;
    TMap<FGameplayTag, FDelegateHandle> TagDelegates;
    FDelegateHandle EventDelegate;
    FDelegateHandle EndedDelegate;
    TArray<FActiveAbility, TInlineAllocator<1>> ActiveAbilities;
    FPendingActivation* PendingActivation = nullptr;
    uint64 ASCGeneration = 0;
    bool bDetachingASC = false;
    bool bVirtualBinding = false;
};
