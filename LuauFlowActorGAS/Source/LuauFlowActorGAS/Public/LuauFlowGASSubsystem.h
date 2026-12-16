// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#pragma once

#include "Containers/Array.h"
#include "Containers/Map.h"
#include "Delegates/IDelegateInstance.h"
#include "GameplayAbilitySpecHandle.h"
#include "LuauFlowTypes.h"
#include "Subsystems/WorldSubsystem.h"
#include "Templates/SubclassOf.h"
#include "Templates/UniquePtr.h"
#include "UObject/ObjectKey.h"
#include "UObject/ObjectPtr.h"
#include "UObject/WeakObjectPtr.h"
#include "UObject/WeakObjectPtrTemplates.h"
#include "luauflow/generated/Core.buffer.gen.hpp"
#include "luauflow/numeric_formula.hpp"
#include "LuauFlowGASSubsystem.generated.h"

class FLuauFlowGASDispatcher;
class FLuauFlowGASQueryProvider;
class FLuauFlowRuntimeBootContext;
class UAbilitySystemComponent;
class ULuauFlowActorSubsystem;
class ULuauFlowComponent;
class ULuauFlowGASBridge;
class ULuauFlowGameplayEffectExecutionCalculation;
class ULuauFlowSubsystem;
class UAbilityTask_RunLuauScript;
struct FAbilityEndedData;
enum class ELuauFlowRuntimeUnavailableReason : uint8;

UCLASS()
class LUAUFLOWACTORGAS_API ULuauFlowGASSubsystem : public UWorldSubsystem
{
    GENERATED_BODY()

public:
    ULuauFlowGASSubsystem();
    ~ULuauFlowGASSubsystem() override;

    bool ShouldCreateSubsystem(UObject* Outer) const override;
    void Initialize(FSubsystemCollectionBase& Collection) override;
    void Deinitialize() override;
    static ULuauFlowGASSubsystem* Find(const UWorld* World, uint32 Key);
    uint32 GetRuntimeKey() const { return InstanceKey; }
private:
    friend class FLuauFlowGASInstanceIsolation;
    void ObserveRuntimes();
    void AttachInstance();
    void AddInstance(ULuauFlowSubsystem& RuntimeContext);
    void RemoveInstance(ULuauFlowSubsystem& RuntimeContext);
    UPROPERTY(Transient)
    TMap<uint32, TObjectPtr<ULuauFlowGASSubsystem>> Instances;
    uint32 InstanceKey = 0;
public:

    // Set before boot when a project entry module loads the GAS boot script.
    void SetEnabledForWorld(bool bEnabled);
    // Declare native or Blueprint execution classes before this World's LuauFlow Boot.
    bool RegisterExecutionCalculation(TSubclassOf<ULuauFlowGameplayEffectExecutionCalculation> Calculation);
    bool IsRunning() const;

private:
    friend class FLuauFlowGASDispatcher;
    friend class FLuauFlowGASQueryProvider;
    friend class ULuauFlowGASBridge;
    friend class ULuauFlowGameplayEffectExecutionCalculation;
    friend class UAbilityTask_RunLuauScript;

    void ConfigureRuntime(FLuauFlowRuntimeBootContext& Context);
    void ConfigureExecutionFormulas(FLuauFlowRuntimeBootContext& Context);
    void InvalidateExecutionFormulas();
    void OnRuntimeUnavailable(uint64 RuntimeId, ELuauFlowRuntimeUnavailableReason Reason);
    lf::NumericFormulaHandle FindExecutionFormula(
        const ULuauFlowGameplayEffectExecutionCalculation& Calculation, uint32 Arity) const;
    void OnOutboundReady(const uint8* Data, uint32 Size, uint32 Count, uint32 Frame);
    void OnCancelAction(FLuauFlowHandle Handle, uint32 Token);
    void SubmitCompletion(const FLuauFlowActionTicket& Ticket, bool bWasCancelled);
    void SubmitCompletion(const FLuauFlowActionTicket& Ticket, lf::gen::Core::ActionResult Result);
    AActor* ResolveEffectTarget(lf::Handle Handle) const;
    bool TrackDetachedAbility(UAbilitySystemComponent& Component, FGameplayAbilitySpecHandle SpecHandle,
        FObjectKey Instance, const FLuauFlowActionTicket& Ticket);
    void OnDetachedAbilityEnded(const FAbilityEndedData& Data, TObjectKey<UAbilitySystemComponent> ComponentKey);
    void PruneDetachedAbilities();
    void ClearBridges();
    bool RegisterBridge(ULuauFlowComponent& Component, ULuauFlowGASBridge& Bridge);
    void UnregisterBridge(ULuauFlowGASBridge& Bridge);
    void SynchronizeBinding(ULuauFlowGASBridge& Bridge);
    FLuauFlowHandle GetLiveHandle(const ULuauFlowGASBridge& Bridge) const;
    ULuauFlowGASBridge* FindBridge(FLuauFlowHandle Handle) const;

    struct FPendingCompletion
    {
        FLuauFlowActionTicket Ticket;
        lf::gen::Core::ActionResult Result;
    };

    struct FDetachedAbility
    {
        FGameplayAbilitySpecHandle SpecHandle;
        FObjectKey Instance;
        FLuauFlowActionTicket Ticket;
    };

    struct FDetachedAbilities
    {
        FDelegateHandle EndedDelegate;
        TArray<FDetachedAbility, TInlineAllocator<1>> Abilities;
    };

    UPROPERTY(Transient)
    TObjectPtr<ULuauFlowSubsystem> Flow;

    UPROPERTY(Transient)
    TObjectPtr<ULuauFlowActorSubsystem> Actors;

    UPROPERTY(Transient)
    TArray<TSubclassOf<ULuauFlowGameplayEffectExecutionCalculation>> ExecutionCalculations;

    struct FExecutionFormula
    {
        lf::NumericFormulaHandle Handle;
        FString Path;
        uint32 Arity;
        uint32 Budget;
    };
    TMap<TObjectKey<UClass>, FExecutionFormula> ExecutionFormulas;

    TMap<TObjectKey<ULuauFlowComponent>, TWeakObjectPtr<ULuauFlowGASBridge>> Bridges;
    TMap<uint64, TWeakObjectPtr<ULuauFlowGASBridge>> BoundBridges;
    TArray<TWeakObjectPtr<ULuauFlowGASBridge>> BridgeSnapshot;
    TArray<FPendingCompletion> PendingCompletions;
    TMap<TObjectKey<UAbilitySystemComponent>, FDetachedAbilities> DetachedAbilitiesByASC;
    TUniquePtr<FLuauFlowGASDispatcher> Dispatcher;
    FDelegateHandle ConfigureDelegate;
    FDelegateHandle RuntimeResetDelegate;
    FDelegateHandle RuntimeUnavailableDelegate;
    FDelegateHandle OutboundDelegate;
    FDelegateHandle CancelDelegate;
    FDelegateHandle PostGarbageCollectDelegate;
    bool bEnableForWorld = false;
    bool bDrainingCompletions = false;
    bool bClearAfterDrain = false;
    bool bRegistered = false;
};
