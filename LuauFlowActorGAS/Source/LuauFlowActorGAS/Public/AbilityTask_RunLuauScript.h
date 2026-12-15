// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#pragma once

#include "Abilities/GameplayAbilityTargetTypes.h"
#include "Abilities/Tasks/AbilityTask.h"
#include "Engine/HitResult.h"
#include "GameplayAbilitySpecHandle.h"
#include "GameplayTagContainer.h"
#include "LuauFlowTypes.h"
#include "Templates/SubclassOf.h"
#include "UObject/WeakObjectPtrTemplates.h"
#include "luauflow/generated/Core.buffer.gen.hpp"
#include "AbilityTask_RunLuauScript.generated.h"

class ULuauFlowComponent;
class ULuauFlowGASBridge;
class ULuauFlowScriptBinding;
class ULuauFlowSubsystem;
class UGameplayEffect;
namespace lf { struct MessageView; }

USTRUCT(BlueprintType)
struct LUAUFLOWACTORGAS_API FLuauFlowAbilityScriptParams
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "LuauFlow")
    FString ScriptModule;

    UPROPERTY(EditAnywhere, Category = "LuauFlow")
    uint32 RuntimeKey = 0;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "LuauFlow")
    FGameplayTag ParamTag;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "LuauFlow")
    float Magnitude = 0.0f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "LuauFlow")
    TObjectPtr<AActor> TargetActor;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "LuauFlow")
    FGameplayAbilityTargetDataHandle TargetData;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "LuauFlow")
    TMap<FGameplayTag, float> CustomScalars;

    // When supplied, this whitelist overrides the source bridge's EffectMap for this task.
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "LuauFlow|GAS")
    TMap<FName, TSubclassOf<UGameplayEffect>> EffectMap;

    // A nonempty list overrides the source bridge's SetByCaller whitelist.
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "LuauFlow|GAS")
    TArray<FGameplayTag> AllowedSetByCallerTags;

    // Activation values override bridge defaults. Dynamic values can then override these.
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "LuauFlow|GAS")
    TMap<FGameplayTag, float> DefaultSetByCaller;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "LuauFlow")
    int32 SpawnFlags = 0;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "LuauFlow")
    int32 Seed = 0;
};

DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FLuauFlowAbilityScriptResult, FGameplayTag, ReasonTag, int32, OutcomeCode);

UCLASS()
class LUAUFLOWACTORGAS_API UAbilityTask_RunLuauScript : public UAbilityTask
{
    GENERATED_BODY()

public:
    UFUNCTION(BlueprintCallable, Category = "Ability|Tasks", meta = (DisplayName = "Run Luau Script",
        HidePin = "OwningAbility", DefaultToSelf = "OwningAbility", BlueprintInternalUseOnly = "true"))
    static UAbilityTask_RunLuauScript* RunLuauScript(UGameplayAbility* OwningAbility, FName TaskInstanceName,
        const FLuauFlowAbilityScriptParams& Params);

    UPROPERTY(BlueprintAssignable)
    FLuauFlowAbilityScriptResult OnCompleted;

    UPROPERTY(BlueprintAssignable)
    FLuauFlowAbilityScriptResult OnFailed;

    UPROPERTY(BlueprintAssignable)
    FLuauFlowAbilityScriptResult OnCancelled;

    void Activate() override;

protected:
    void OnDestroy(bool bInOwnerFinished) override;

private:
    friend class FLuauFlowAbilityScriptExecutor;
    uint32 InstanceKey = 0;
    struct FLuauFlowTargetSlot
    {
        TWeakObjectPtr<AActor> TargetActor;
        TWeakObjectPtr<ULuauFlowComponent> BindingComponent;
        FLuauFlowHandle BindingHandle;
        uint64 BindingRuntimeId = 0;
        uint16 BindingHostEpoch = 0;
        bool bHasHitResult = false;
        FHitResult CachedHitResult;
    };

    FLuauFlowTargetSlot SourceBinding;
    TWeakObjectPtr<UAbilitySystemComponent> SourceASC;
    bool IsSourceCurrent() const;
    void FlattenTargetData(const UWorld& World, uint64 RuntimeId);
    bool ApplyEffectToTarget(const lf::MessageView& Message, const FLuauFlowActionTicket& Ticket);
    bool PostStarted(ULuauFlowSubsystem& Flow);
    void Finish(lf::gen::Core::ActionResult Result, FGameplayTag Reason = {}, int32 Outcome = 0);
    void BroadcastResult(lf::gen::Core::ActionResult Result, FGameplayTag Reason, int32 Outcome);
    void ReleaseBinding();

    UPROPERTY()
    FLuauFlowAbilityScriptParams Params;

    UPROPERTY()
    TObjectPtr<ULuauFlowScriptBinding> Binding;

    UPROPERTY()
    TObjectPtr<ULuauFlowGASBridge> ExecutionBridge;

    TArray<FLuauFlowTargetSlot> TargetSlots;
    FGameplayAbilitySpecHandle SourceSpecHandle;
    bool bFinished = false;
};
