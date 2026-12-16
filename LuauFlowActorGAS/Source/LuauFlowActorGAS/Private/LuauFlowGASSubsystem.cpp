// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#include "LuauFlowGASSubsystem.h"

#include "Abilities/GameplayAbility.h"
#include "Abilities/GameplayAbilityTypes.h"
#include "AbilitySystemComponent.h"
#include "Engine/World.h"
#include "Generated/ActorGAS.buffer.gen.hpp"
#include "LuauFlowActorInterfaces.h"
#include "LuauFlowActorSubsystem.h"
#include "LuauFlowComponent.h"
#include "LuauFlowDispatcher.h"
#include "LuauFlowGASBridge.h"
#include "LuauFlowGameplayEffectExecutionCalculation.h"
#include "LuauFlowSubsystem.h"
#include "LuauFlowUEConvert.h"
#include "Math/UnrealMathUtility.h"
#include "Misc/Paths.h"
#include "Subsystems/SubsystemCollection.h"
#include "UObject/UObjectGlobals.h"
#include "luauflow/buffer.hpp"

#include UE_INLINE_GENERATED_CPP_BY_NAME(LuauFlowGASSubsystem)

namespace
{
namespace ActorGAS = lf::gen::ActorGAS;
namespace Core = lf::gen::Core;

void RemoveAbilityEndedDelegate(const TObjectKey<UAbilitySystemComponent>& ComponentKey, FDelegateHandle Delegate)
{
    if (UAbilitySystemComponent* Component = ComponentKey.ResolveObjectPtrEvenIfGarbage())
    {
        Component->OnAbilityEnded.Remove(Delegate);
    }
}

lf::NameId ReadNameId(lua_State* State, const FLuauFlowQueryContext& Context)
{
    double Value = 0;
    if (Context.GetNumber(State, 2, Value) && Value >= 1 && Value <= MAX_uint32 &&
        FMath::FloorToDouble(Value) == Value)
    {
        return static_cast<lf::NameId>(Value);
    }
    return 0;
}
}

class FLuauFlowGASQueryProvider final : public ILuauFlowActorQueryProvider
{
public:
    explicit FLuauFlowGASQueryProvider(ULuauFlowGASSubsystem& Subsystem)
        : Functions{
            {"gasGetAttribute", "(handle: any, attrNameId: number) -> number?", &GetAttribute, &Subsystem},
            {"gasHasTag", "(handle: any, tagNameId: number) -> boolean", &HasTag, &Subsystem}}
    {
    }

    const FLuauFlowQueryFnMeta* GetFunctions(std::size_t& Count) const override
    {
        Count = UE_ARRAY_COUNT(Functions);
        return Functions;
    }

private:
    static const ULuauFlowGASBridge* Resolve(lua_State* State, const FLuauFlowQueryContext& Context, void* UserData)
    {
        const auto Handle = Context.CheckHandle(State, 1).Handle;
        return static_cast<ULuauFlowGASSubsystem*>(UserData)->FindBridge(LuauFlow::ToUE(Handle));
    }

    static int GetAttribute(lua_State* State, const FLuauFlowQueryContext& Context, void* UserData)
    {
        const ULuauFlowGASBridge* Bridge = Resolve(State, Context, UserData);
        float Value = 0;
        if (Bridge && Bridge->ReadAttribute(ReadNameId(State, Context), Value))
        {
            Context.PushNumber(State, Value);
        }
        else
        {
            Context.PushNil(State);
        }
        return 1;
    }

    static int HasTag(lua_State* State, const FLuauFlowQueryContext& Context, void* UserData)
    {
        const ULuauFlowGASBridge* Bridge = Resolve(State, Context, UserData);
        Context.PushBool(State, Bridge && Bridge->HasTag(ReadNameId(State, Context)));
        return 1;
    }

    FLuauFlowQueryFnMeta Functions[2];
};

class FLuauFlowGASDispatcher final : public ILuauFlowBufferDispatcher
{
public:
    explicit FLuauFlowGASDispatcher(ULuauFlowGASSubsystem& InGAS) : GAS(InGAS) {}

    bool Dispatch(const lf::MessageView& Message, FLuauFlowHandle Target,
        const FLuauFlowActionTicket* Ticket) override
    {
        check(IsInGameThread());
        if (!GAS.IsRunning())
        {
            return false;
        }

        if (Target.GetHostType() == ELuauFlowHostType::Virtual)
        {
            const ULuauFlowScriptBinding* Binding = GAS.Flow->FindScriptBinding(Target);
            const auto Executor = Binding ? Binding->GetExecutor() : nullptr;
            return Executor && Executor->SupportsIntent(Message.MessageId) &&
                Executor->ExecuteIntent(Target, Message, Ticket);
        }

        ULuauFlowGASBridge* Bridge = GAS.FindBridge(Target);
        if (Bridge)
        {
            GAS.SynchronizeBinding(*Bridge);
            if (GAS.FindBridge(Target) == Bridge)
            {
                switch (Message.MessageId)
                {
                case ActorGAS::Id::TryActivateAbility:
                    if (const auto Payload = Message.ReadAs<ActorGAS::TryActivateAbility>(); Payload && Ticket)
                    {
                        return Bridge->TryActivate(Payload->AbilityTag, *Ticket);
                    }
                    break;
                case ActorGAS::Id::CancelAbility:
                    if (const auto Payload = Message.ReadAs<ActorGAS::CancelAbility>())
                    {
                        return Bridge->CancelByTag(Payload->AbilityTag);
                    }
                    break;
                case ActorGAS::Id::ApplyEffect:
                    if (const auto Payload = Message.ReadAs<ActorGAS::ApplyEffect>())
                    {
                        return Bridge->ApplyEffect(Payload->EffectName, Payload->Level);
                    }
                    break;
                case ActorGAS::Id::ApplyEffectToTarget:
                {
                    ActorGAS::ApplyEffectToTargetView Effect;
                    ActorGAS::ApplyEffectToTargetPrefixEffectTargetChoice Choice;
                    lf::Handle Entity;
                    return Ticket && ActorGAS::ApplyEffectToTargetView::TryOpen({Message.Payload, Message.PayloadSize}, Effect) &&
                        Effect.TryGetEffectTarget(Choice) && Choice.TryGetEntity(Entity) &&
                        Bridge->ApplyEffectToTarget(Effect, GAS.ResolveEffectTarget(Entity), *Ticket);
                }
                }
            }
        }

        // Reject a live subject through Runtime's ticket path. Expired subjects are silent.
        return !GAS.Flow || LuauFlow::ResolveHandle(*GAS.Flow, Target.GetEntityId()).Handle.Raw != Target.Raw;
    }

private:
    ULuauFlowGASSubsystem& GAS;
};

ULuauFlowGASSubsystem::ULuauFlowGASSubsystem() = default;
ULuauFlowGASSubsystem::~ULuauFlowGASSubsystem() = default;

bool ULuauFlowGASSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
    const UWorld* World = Cast<UWorld>(Outer);
    return World && (World->WorldType == EWorldType::Game || World->WorldType == EWorldType::PIE) &&
        Super::ShouldCreateSubsystem(Outer);
}

void ULuauFlowGASSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
    Super::Initialize(Collection);
    Flow = Collection.InitializeDependency<ULuauFlowSubsystem>();
    Actors = Collection.InitializeDependency<ULuauFlowActorSubsystem>();
    if (Flow && Actors) ObserveRuntimes();
}

void ULuauFlowGASSubsystem::ObserveRuntimes()
{
    Flow->ObserveInstances(
        FOnLuauFlowInstance::FDelegate::CreateUObject(this, &ULuauFlowGASSubsystem::AddInstance),
        FOnLuauFlowInstance::FDelegate::CreateUObject(this, &ULuauFlowGASSubsystem::RemoveInstance));
}

ULuauFlowGASSubsystem* ULuauFlowGASSubsystem::Find(const UWorld* World, uint32 Key)
{
    auto* Root = World ? World->GetSubsystem<ULuauFlowGASSubsystem>() : nullptr;
    if (!Root || !Key) return Root;
    return Root->Instances.FindRef(Key).Get();
}

void ULuauFlowGASSubsystem::AddInstance(ULuauFlowSubsystem& RuntimeContext)
{
    const uint32 Key = RuntimeContext.GetRuntimeKey();
    if (Flow->FindRuntime(Key) != &RuntimeContext) return;
    if (!Key)
    {
        if (!Dispatcher) AttachInstance();
        return;
    }
    if (Instances.Contains(Key)) return;
    auto* Child = NewObject<ULuauFlowGASSubsystem>(GetWorld(), NAME_None, RF_Transient);
    Child->InstanceKey = Key;
    Child->Flow = &RuntimeContext;
    // Multicast delegates need not notify the Actor adapter before GAS.
    Child->Actors = Actors->EnsureInstance(RuntimeContext);
    if (!Child->Actors) return;
    Instances.Add(Key, Child);
    Child->AttachInstance();
}

void ULuauFlowGASSubsystem::RemoveInstance(ULuauFlowSubsystem& RuntimeContext)
{
    const auto* Existing = Instances.Find(RuntimeContext.GetRuntimeKey());
    if (!Existing || (*Existing)->Flow != &RuntimeContext) return;
    TObjectPtr<ULuauFlowGASSubsystem> Child;
    if (Instances.RemoveAndCopyValue(RuntimeContext.GetRuntimeKey(), Child)) Child->Deinitialize();
}

void ULuauFlowGASSubsystem::AttachInstance()
{
    if (bEnableForWorld || Flow->GetWorldConfig().EntryModule == TEXT("@luauflow-actor-gas/boot"))
        Flow->ReportMissedBoot(TEXT("ActorGAS protocol, dispatcher and queries"));
    Dispatcher = MakeUnique<FLuauFlowGASDispatcher>(*this);
    ConfigureDelegate = Flow->OnConfigureRuntimeDelegate.AddUObject(this, &ULuauFlowGASSubsystem::ConfigureRuntime);
    RuntimeResetDelegate = Flow->OnRuntimeResetDelegate.AddUObject(this, &ULuauFlowGASSubsystem::InvalidateExecutionFormulas);
    RuntimeUnavailableDelegate = Flow->OnRuntimeUnavailableDelegate.AddUObject(this, &ULuauFlowGASSubsystem::OnRuntimeUnavailable);
    OutboundDelegate = Flow->OnOutboundReadyDelegate.AddUObject(this, &ULuauFlowGASSubsystem::OnOutboundReady);
    CancelDelegate = Actors->OnCancelActionDelegate.AddUObject(this, &ULuauFlowGASSubsystem::OnCancelAction);
    PostGarbageCollectDelegate = FCoreUObjectDelegates::GetPostGarbageCollect()
        .AddUObject(this, &ULuauFlowGASSubsystem::PruneDetachedAbilities);
}

void ULuauFlowGASSubsystem::Deinitialize()
{
    if (!InstanceKey && Flow)
    {
        Flow->OnInstanceAdded.RemoveAll(this);
        Flow->OnInstanceRemoving.RemoveAll(this);
        for (auto& Pair : Instances) Pair.Value->Deinitialize();
        Instances.Reset();
    }
    if (Flow)
    {
        Flow->OnConfigureRuntimeDelegate.Remove(ConfigureDelegate);
        Flow->OnRuntimeResetDelegate.Remove(RuntimeResetDelegate);
        Flow->OnRuntimeUnavailableDelegate.Remove(RuntimeUnavailableDelegate);
        Flow->OnOutboundReadyDelegate.Remove(OutboundDelegate);
    }
    if (Actors) Actors->OnCancelActionDelegate.Remove(CancelDelegate);
    FCoreUObjectDelegates::GetPostGarbageCollect().Remove(PostGarbageCollectDelegate);
    ClearBridges();
    InvalidateExecutionFormulas();
    ExecutionCalculations.Reset();
    Actors = nullptr;
    Flow = nullptr;
    if (!InstanceKey) Super::Deinitialize();
}

void ULuauFlowGASSubsystem::SetEnabledForWorld(bool bEnabled)
{
    check(IsInGameThread());
    bEnableForWorld = bEnabled;
}

bool ULuauFlowGASSubsystem::RegisterExecutionCalculation(
    TSubclassOf<ULuauFlowGameplayEffectExecutionCalculation> Calculation)
{
    if (!IsInGameThread() || !Flow || !Calculation || Calculation->HasAnyClassFlags(CLASS_Abstract) ||
        Flow->GetVMState() != ELuauFlowVMState::Uninitialized)
    {
        return false;
    }
    ExecutionCalculations.AddUnique(Calculation);
    return true;
}

void ULuauFlowGASSubsystem::InvalidateExecutionFormulas()
{
    ExecutionFormulas.Reset();
}

void ULuauFlowGASSubsystem::OnRuntimeUnavailable(uint64, ELuauFlowRuntimeUnavailableReason)
{
    InvalidateExecutionFormulas();
    if (bDrainingCompletions) bClearAfterDrain = true;
    else ClearBridges();
}

lf::NumericFormulaHandle ULuauFlowGASSubsystem::FindExecutionFormula(
    const ULuauFlowGameplayEffectExecutionCalculation& Calculation, uint32 Arity) const
{
    const FExecutionFormula* Formula = ExecutionFormulas.Find(TObjectKey<UClass>(Calculation.GetClass()));
    return Formula && Flow && Formula->Handle.RuntimeId == Flow->GetRuntimeId() &&
        Formula->Path.Equals(Calculation.FormulaModulePath, ESearchCase::CaseSensitive) &&
        Formula->Arity == Arity && Formula->Budget == Calculation.SafepointBudgetOverride
        ? Formula->Handle : lf::NumericFormulaHandle{};
}

void ULuauFlowGASSubsystem::ConfigureExecutionFormulas(FLuauFlowRuntimeBootContext& Context)
{
    for (const auto Class : ExecutionCalculations)
    {
        const auto* Calculation = Class.GetDefaultObject();
        uint32 Arity = 0;
        lf::NumericFormulaHandle Handle;
        const lf::NumericEvalStatus Status = Calculation->GetFormulaArity(Arity)
            ? Context.RegisterNumericFormula(Calculation->FormulaModulePath, Arity, Handle, Calculation->SafepointBudgetOverride)
            : lf::NumericEvalStatus::InvalidArgument;
        if (Status == lf::NumericEvalStatus::Ok)
        {
            ExecutionFormulas.Add(TObjectKey<UClass>(Calculation->GetClass()),
                {Handle, Calculation->FormulaModulePath, Arity, Calculation->SafepointBudgetOverride});
        }
        else
        {
            UE_LOG(LogTemp, Error, TEXT("LuauFlowActorGAS could not register numeric formula '%s' for %s (status %d)"),
                *Calculation->FormulaModulePath, *GetNameSafe(Calculation), static_cast<int32>(Status));
        }
    }
}

void ULuauFlowGASSubsystem::ClearBridges()
{
    bRegistered = false;
    PendingCompletions.Reset();
    for (const auto& Pair : DetachedAbilitiesByASC)
    {
        RemoveAbilityEndedDelegate(Pair.Key, Pair.Value.EndedDelegate);
    }
    DetachedAbilitiesByASC.Reset();
    const auto OldBridges = MoveTemp(Bridges);
    for (const auto& Pair : OldBridges)
    {
        if (ULuauFlowGASBridge* Bridge = Pair.Value.Get())
        {
            UnregisterBridge(*Bridge);
        }
    }
    BoundBridges.Reset();
}

void ULuauFlowGASSubsystem::ConfigureRuntime(FLuauFlowRuntimeBootContext& Context)
{
    ClearBridges();
    InvalidateExecutionFormulas();
    const FLuauFlowWorldConfig& Config = Context.GetWorldConfig();
    const bool bEnableIntents = bEnableForWorld || Config.EntryModule == TEXT("@luauflow-actor-gas/boot");
    const bool bEnableFormulas = Config.bEnableNumericFormulaEval && GetWorld()->GetNetMode() != NM_Client &&
        !ExecutionCalculations.IsEmpty();
    if (!bEnableIntents && !bEnableFormulas)
    {
        return;
    }

    const FString Root = FPaths::ProjectPluginsDir() / TEXT("LuauFlowActorGAS/Scripts");
    if (!Context.RegisterScriptRoot(TEXT("@luauflow-actor-gas"), Root))
    {
        UE_LOG(LogTemp, Error, TEXT("LuauFlowActorGAS script root registration failed"));
        return;
    }
    if (bEnableFormulas)
    {
        ConfigureExecutionFormulas(Context);
    }
    if (!bEnableIntents || Config.bDeterministicExecution.GetValue() ||
        Config.CompletionAuthority.GetValue() != ELuauFlowCompletionAuthority::HostExecutor)
    {
        return;
    }

    FLuauFlowGASQueryProvider Queries(*this);
    if (!Context.RegisterQueryProvider(&Queries))
    {
        UE_LOG(LogTemp, Error, TEXT("LuauFlowActorGAS query registration failed"));
        return;
    }

    bRegistered = Context.RegisterSchema("ActorGAS", ActorGAS::SchemaHash, ActorGAS::Imports,
        false, ActorGAS::Messages, ActorGAS::FlagExtensions) == lf::SchemaStatus::Ok &&
        Context.RegisterRangeDispatcher(0x1200, 0x12FF, Dispatcher.Get());
    if (!bRegistered)
    {
        UE_LOG(LogTemp, Error, TEXT("LuauFlowActorGAS schema or dispatcher registration failed"));
    }
}

bool ULuauFlowGASSubsystem::IsRunning() const
{
    return bRegistered && Flow && Flow->ShouldRunVM() &&
        Flow->GetCompletionAuthority() == ELuauFlowCompletionAuthority::HostExecutor &&
        Flow->GetVMState() == ELuauFlowVMState::Running;
}

bool ULuauFlowGASSubsystem::RegisterBridge(ULuauFlowComponent& Component, ULuauFlowGASBridge& Bridge)
{
    if (!IsRunning())
    {
        return false;
    }

    const TObjectKey<ULuauFlowComponent> Key(&Component);
    if (const auto* Existing = Bridges.Find(Key); Existing && Existing->IsValid())
    {
        return Existing->Get() == &Bridge;
    }
    Bridges.Add(Key, &Bridge);
    Bridge.GAS = this;
    Bridge.FlowComponent = &Component;
    SynchronizeBinding(Bridge);
    // Allow either component's BeginPlay to run first. Callbacks still require a live handle.
    if (!Bridge.BoundHandle.IsValid())
    {
        Bridge.AttachASC();
    }
    return Bridge.GAS.Get() == this;
}

void ULuauFlowGASSubsystem::UnregisterBridge(ULuauFlowGASBridge& Bridge)
{
    if (ULuauFlowComponent* Component = Bridge.FlowComponent.Get())
    {
        Bridges.Remove(TObjectKey<ULuauFlowComponent>(Component));
    }
    if (const auto* Existing = BoundBridges.Find(Bridge.BoundHandle.GetEntityId());
        Existing && Existing->Get() == &Bridge)
    {
        BoundBridges.Remove(Bridge.BoundHandle.GetEntityId());
    }
    Bridge.BoundHandle = {};
    Bridge.BoundEpoch = 0;
    Bridge.FlowComponent.Reset();
    Bridge.GAS.Reset();
    Bridge.DetachASC(this);
}

FLuauFlowHandle ULuauFlowGASSubsystem::GetLiveHandle(const ULuauFlowGASBridge& Bridge) const
{
    const ULuauFlowComponent* Component = Bridge.FlowComponent.Get();
    if (IsRunning() && Component)
    {
        const FLuauFlowHandle Handle = Component->GetHandle();
        if (Handle.IsValid() && Actors->ResolveComponentByEntityId(Handle.GetEntityId()) == Component)
        {
            return Handle;
        }
    }
    return {};
}

ULuauFlowGASBridge* ULuauFlowGASSubsystem::FindBridge(FLuauFlowHandle Handle) const
{
    if (!IsRunning() || Handle.GetHostType() != ELuauFlowHostType::Actor)
    {
        return nullptr;
    }
    ULuauFlowComponent* Component = Actors->ResolveComponentByEntityId(Handle.GetEntityId());
    if (!Component || Component->GetHandle() != Handle)
    {
        return nullptr;
    }
    if (const auto* Bound = BoundBridges.Find(Handle.GetEntityId()))
    {
        if (ULuauFlowGASBridge* Bridge = Bound->Get(); Bridge && Bridge->FlowComponent.Get() == Component)
        {
            return Bridge;
        }
    }
    // Covers the first frame after Actor binds or rebinds the component.
    const auto* Found = Bridges.Find(TObjectKey<ULuauFlowComponent>(Component));
    return Found ? Found->Get() : nullptr;
}

void ULuauFlowGASSubsystem::SynchronizeBinding(ULuauFlowGASBridge& Bridge)
{
    if (Bridge.GAS.Get() != this || Bridge.bDetachingASC)
    {
        return;
    }
    FLuauFlowHandle Handle = GetLiveHandle(Bridge);
    uint16 Epoch = Handle.IsValid() ? Bridge.FlowComponent->GetHostEpoch() : 0;
    if (Bridge.BoundHandle == Handle && Bridge.BoundEpoch == Epoch)
    {
        return;
    }
    if (Bridge.BoundHandle.IsValid())
    {
        if (const auto* Existing = BoundBridges.Find(Bridge.BoundHandle.GetEntityId());
            Existing && Existing->Get() == &Bridge)
        {
            BoundBridges.Remove(Bridge.BoundHandle.GetEntityId());
        }
        Bridge.BoundHandle = {};
        Bridge.BoundEpoch = 0;
        Bridge.DetachASC(this);
        if (Bridge.GAS.Get() != this)
        {
            return;
        }
        // Cancellation can execute project callbacks that rebind the component.
        Handle = GetLiveHandle(Bridge);
        Epoch = Handle.IsValid() ? Bridge.FlowComponent->GetHostEpoch() : 0;
    }

    Bridge.BoundHandle = Handle;
    Bridge.BoundEpoch = Epoch;
    if (Handle.IsValid())
    {
        BoundBridges.Add(Handle.GetEntityId(), &Bridge);
        Bridge.AttachASC();
    }
}

void ULuauFlowGASSubsystem::OnCancelAction(FLuauFlowHandle Handle, uint32 Token)
{
    if (ULuauFlowGASBridge* Bridge = FindBridge(Handle);
        Bridge && Bridge->GetEventTarget(Bridge->ASCGeneration) == Handle)
    {
        Bridge->CancelByToken(Token);
    }
}

bool ULuauFlowGASSubsystem::TrackDetachedAbility(UAbilitySystemComponent& Component,
    FGameplayAbilitySpecHandle SpecHandle, FObjectKey Instance, const FLuauFlowActionTicket& Ticket)
{
    const auto* Ability = Cast<UGameplayAbility>(Instance.ResolveObjectPtr());
    if (!bRegistered || !Ability || !Ability->IsActive())
    {
        return false;
    }

    const TObjectKey<UAbilitySystemComponent> ComponentKey(&Component);
    FDetachedAbilities& Detached = DetachedAbilitiesByASC.FindOrAdd(ComponentKey);
    if (!Detached.EndedDelegate.IsValid())
    {
        Detached.EndedDelegate = Component.OnAbilityEnded.AddUObject(
            this, &ULuauFlowGASSubsystem::OnDetachedAbilityEnded, ComponentKey);
    }
    Detached.Abilities.Add({SpecHandle, Instance, Ticket});
    return true;
}

void ULuauFlowGASSubsystem::OnDetachedAbilityEnded(const FAbilityEndedData& Data,
    TObjectKey<UAbilitySystemComponent> ComponentKey)
{
    check(IsInGameThread());
    FDetachedAbilities* Detached = DetachedAbilitiesByASC.Find(ComponentKey);
    if (!Detached || !Data.AbilityThatEnded)
    {
        return;
    }

    const FObjectKey Instance(Data.AbilityThatEnded.Get());
    const int32 Index = Detached->Abilities.IndexOfByPredicate([&](const FDetachedAbility& Ability)
    {
        return Ability.SpecHandle == Data.AbilitySpecHandle && Ability.Instance == Instance;
    });
    if (Index == INDEX_NONE)
    {
        return;
    }

    const FLuauFlowActionTicket Ticket = Detached->Abilities[Index].Ticket;
    Detached->Abilities.RemoveAtSwap(Index);
    if (Detached->Abilities.IsEmpty())
    {
        RemoveAbilityEndedDelegate(ComponentKey, Detached->EndedDelegate);
        DetachedAbilitiesByASC.Remove(ComponentKey);
    }
    SubmitCompletion(Ticket, Data.bWasCancelled);
}

void ULuauFlowGASSubsystem::PruneDetachedAbilities()
{
    check(IsInGameThread());
    for (auto It = DetachedAbilitiesByASC.CreateIterator(); It; ++It)
    {
        if (It.Key().ResolveObjectPtr())
        {
            It.Value().Abilities.RemoveAllSwap([](const FDetachedAbility& Ability)
            {
                return !Ability.Instance.ResolveObjectPtr();
            });
            if (!It.Value().Abilities.IsEmpty())
            {
                continue;
            }
        }
        RemoveAbilityEndedDelegate(It.Key(), It.Value().EndedDelegate);
        It.RemoveCurrent();
    }
}

void ULuauFlowGASSubsystem::SubmitCompletion(const FLuauFlowActionTicket& Ticket, bool bWasCancelled)
{
    SubmitCompletion(Ticket, bWasCancelled ? Core::ActionResult::Cancelled : Core::ActionResult::Succeeded);
}

void ULuauFlowGASSubsystem::SubmitCompletion(const FLuauFlowActionTicket& Ticket, Core::ActionResult Result)
{
    if (!bRegistered || !Flow || Flow->GetCompletionAuthority() != ELuauFlowCompletionAuthority::HostExecutor)
    {
        return;
    }
    const ELuauFlowVMState State = Flow->GetVMState();
    if ((State == ELuauFlowVMState::Running || State == ELuauFlowVMState::DebugPaused) &&
        Flow->SubmitActionDone(Ticket, Result) == lf::BufferStatus::Busy)
    {
        PendingCompletions.Add({Ticket, Result});
    }
}

AActor* ULuauFlowGASSubsystem::ResolveEffectTarget(lf::Handle Handle) const
{
    return Actors ? Actors->ResolveActorByEntityId(Handle.GetEntityId()) : nullptr;
}

void ULuauFlowGASSubsystem::OnOutboundReady(const uint8*, uint32, uint32, uint32)
{
    if (!IsRunning())
    {
        return;
    }

    bDrainingCompletions = true;
    PendingCompletions.RemoveAll([this](const FPendingCompletion& Completion)
    {
        // Runtime discards expired or already completed tickets.
        return Flow->SubmitActionDone(Completion.Ticket, Completion.Result) != lf::BufferStatus::Busy ||
            Flow->GetVMState() != ELuauFlowVMState::Running;
    });

    bDrainingCompletions = false;
    if (bClearAfterDrain)
    {
        bClearAfterDrain = false;
        ClearBridges();
        return;
    }
    // Actor exposes no binding delegate. Reconcile at the logical frame boundary.
    BridgeSnapshot.Reset();
    for (auto It = Bridges.CreateIterator(); It; ++It)
    {
        if (It.Key().ResolveObjectPtr() && It.Value().IsValid())
        {
            BridgeSnapshot.Add(It.Value());
        }
        else
        {
            if (ULuauFlowGASBridge* Bridge = It.Value().Get())
            {
                BridgeSnapshot.Add(Bridge);
            }
            It.RemoveCurrent();
        }
    }
    for (const auto& WeakBridge : BridgeSnapshot)
    {
        if (!IsRunning()) break;
        if (ULuauFlowGASBridge* Bridge = WeakBridge.Get())
        {
            SynchronizeBinding(*Bridge);
        }
    }
}
