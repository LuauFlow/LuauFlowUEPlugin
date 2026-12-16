// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#include "LuauFlowActorSubsystem.h"

#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "LuauFlowComponent.h"
#include "LuauFlowRuntimeModule.h"
#include "LuauFlowSubsystem.h"
#include "Misc/Paths.h"
#include "luauflow/generated/CorePresentation.buffer.gen.hpp"
#include <algorithm>
#include <string>
#include <utility>
#include <vector>

#include UE_INLINE_GENERATED_CPP_BY_NAME(LuauFlowActorSubsystem)

namespace Core = lf::gen::Core;
namespace Presentation = lf::gen::CorePresentation;

namespace
{
bool IsCanonicalScriptModule(const FString& Path)
{
    int32 Slash = INDEX_NONE;
    if (!Path.StartsWith(TEXT("@"), ESearchCase::CaseSensitive) || !Path.FindChar(TEXT('/'), Slash) ||
        Slash < 2 || Path.Contains(TEXT("\\")) || Path.EndsWith(TEXT("/")) ||
        Path.EndsWith(TEXT(".luau"), ESearchCase::CaseSensitive) || Path.EndsWith(TEXT(".luauc"), ESearchCase::CaseSensitive))
    {
        return false;
    }

    TArray<FString> Segments;
    Path.ParseIntoArray(Segments, TEXT("/"), false);
    for (const FString& Segment : Segments)
    {
        if (Segment.IsEmpty() || Segment == TEXT(".") || Segment == TEXT(".."))
        {
            return false;
        }
    }
    return true;
}
}

class ULuauFlowActorSubsystem::FActorQueryProvider final : public ILuauFlowActorQueryProvider
{
public:
    explicit FActorQueryProvider(ULuauFlowActorSubsystem& Actors)
        : Functions{
            {"isValid", "(handle: number) -> boolean", &IsValid, &Actors, false},
            {"getPosition", "(handle: number) -> vector?", &GetPosition, &Actors, false},
            {"distance", "(a: number, b: number) -> number?", &Distance, &Actors, false}}
    {
    }

    const FLuauFlowQueryFnMeta* GetFunctions(std::size_t& Count) const override
    {
        Count = UE_ARRAY_COUNT(Functions);
        return Functions;
    }

private:
    static const AActor* ResolveActor(lua_State* State, int Index, const FLuauFlowQueryContext& Context,
        void* UserData)
    {
        const lf::ResolvedHandle Resolved = Context.CheckHandle(State, Index);
        return Resolved.Handle.GetHostType() == lf::HostType::Actor
            ? static_cast<const ULuauFlowActorSubsystem*>(UserData)->ResolveActorByEntityId(Resolved.Handle.GetEntityId())
            : nullptr;
    }

    // These callbacks hold only pointers and trivially destructible values across Luau APIs.
    static int IsValid(lua_State* State, const FLuauFlowQueryContext& Context, void* UserData)
    {
        const lf::ResolvedHandle Resolved = Context.CheckHandle(State, 1);
        const auto* Actors = static_cast<const ULuauFlowActorSubsystem*>(UserData);
        Context.PushBool(State, Resolved.Handle.GetHostType() == lf::HostType::Actor &&
            Actors->FindLiveRecord(LuauFlow::ToUE(Resolved.Handle)) != nullptr);
        return 1;
    }

    static int GetPosition(lua_State* State, const FLuauFlowQueryContext& Context, void* UserData)
    {
        const AActor* Actor = ResolveActor(State, 1, Context, UserData);
        if (Actor)
        {
            const lf::Vec3f Position = LuauFlow::FromUE(Actor->GetActorLocation());
            Context.PushVector(State, Position.X, Position.Y, Position.Z);
        }
        else
        {
            Context.PushNil(State);
        }
        return 1;
    }

    static int Distance(lua_State* State, const FLuauFlowQueryContext& Context, void* UserData)
    {
        const AActor* A = ResolveActor(State, 1, Context, UserData);
        const AActor* B = ResolveActor(State, 2, Context, UserData);
        if (A && B)
        {
            Context.PushNumber(State, FVector::Dist(A->GetActorLocation(), B->GetActorLocation()));
        }
        else
        {
            Context.PushNil(State);
        }
        return 1;
    }

    FLuauFlowQueryFnMeta Functions[3];
};

class ULuauFlowActorSubsystem::FRegisteredQueryProvider final : public ILuauFlowQueryProvider
{
public:
    bool Initialize(const ILuauFlowQueryProvider& Provider,
        const TArray<TUniquePtr<FRegisteredQueryProvider>>& RegisteredProviders)
    {
        std::size_t Count = 0;
        const FLuauFlowQueryFnMeta* Source = Provider.GetFunctions(Count);
        if (!Source || Count == 0)
        {
            return false;
        }

        NamesAndSignatures.reserve(Count);
        Functions.reserve(Count);
        for (std::size_t Index = 0; Index < Count; ++Index)
        {
            const FLuauFlowQueryFnMeta& Function = Source[Index];
            if (!Function.Name || !*Function.Name || !Function.Signature || !Function.Function ||
                ContainsName(Function.Name) ||
                RegisteredProviders.ContainsByPredicate([&Function](const auto& Registered)
                {
                    return Registered->ContainsName(Function.Name);
                }))
            {
                return false;
            }

            const auto& Strings = NamesAndSignatures.emplace_back(Function.Name, Function.Signature);
            Functions.push_back({Strings.first.c_str(), Strings.second.c_str(), Function.Function,
                Function.UserData, Function.bDeterministic});
        }
        return true;
    }

    const FLuauFlowQueryFnMeta* GetFunctions(std::size_t& Count) const override
    {
        Count = Functions.size();
        return Functions.data();
    }

    bool IsDeterministic() const
    {
        return std::all_of(Functions.begin(), Functions.end(), [](const auto& Function)
        {
            return Function.bDeterministic;
        });
    }

private:
    bool ContainsName(std::string_view Name) const
    {
        return std::any_of(Functions.begin(), Functions.end(), [Name](const auto& Function)
        {
            return Name == Function.Name;
        });
    }

    std::vector<std::pair<std::string, std::string>> NamesAndSignatures;
    std::vector<FLuauFlowQueryFnMeta> Functions;
};

class FLuauFlowActorDispatcher final : public ILuauFlowBufferDispatcher
{
public:
    explicit FLuauFlowActorDispatcher(ULuauFlowActorSubsystem& InActors) : Actors(InActors) {}

    bool Dispatch(const lf::MessageView& Msg, FLuauFlowHandle ResolvedTarget,
        const FLuauFlowActionTicket* OptionalTicket) override
    {
        check(IsInGameThread());
        const ULuauFlowSubsystem* Flow = Actors.FlowSubsystem;
        if (!Flow)
        {
            return true;
        }

        // The core can reject with the current ticket even if ExecuteIntent rebinds the entity.
        const bool bIgnoreRejection =
            Flow->GetCompletionAuthority() == ELuauFlowCompletionAuthority::CoreDeterministicSim;
        const FLuauFlowActorEntityRecord* Record = Actors.FindLiveRecord(ResolvedTarget);
        if (!Record)
        {
            return bIgnoreRejection || LuauFlow::ResolveHandle(*Flow, ResolvedTarget.GetEntityId()).Handle.Raw != ResolvedTarget.Raw;
        }

        ULuauFlowComponent* Visual = Record->VisualComponent.Get();
        if (Msg.MessageId == Presentation::Id::SetSyncedState)
        {
            const auto Wire = Msg.ReadAs<Presentation::SetSyncedState>();
            lf::Handle LookAt;
            if (Wire && Msg.ReadField(offsetof(Presentation::SetSyncedState, LookAt), LookAt))
            {
                Actors.UpdateSyncedState(Actors.Entities.FindChecked(ResolvedTarget.GetEntityId()),
                    LuauFlow::ToUE(lf::SyncedState{static_cast<uint32>(Wire->StateFlags), Wire->Stance,
                        Wire->ActionId, Wire->ActionCounter, Wire->Reserved, LookAt}));
            }
            return true;
        }

        // Keep the executor alive if it destroys, pools or migrates the entity in a callback.
        const TSharedPtr<ILuauFlowActorIntentExecutor> Executor = Record->Executor;
        switch (Msg.MessageId)
        {
        case Core::Id::CancelAction:
            if (const auto Cancel = Msg.ReadAs<Core::CancelAction>())
            {
                if (Executor)
                {
                    Executor->CancelAction(ResolvedTarget, Visual, Cancel->Token);
                }
                Actors.OnCancelActionDelegate.Broadcast(ResolvedTarget, Cancel->Token);
            }
            return true;
        case Core::Id::RequestDespawn:
            if (const auto Request = Msg.ReadAs<Core::RequestDespawn>(); Request && Executor)
            {
                Executor->HandleRequestDespawn(ResolvedTarget, Visual, Request->Reason);
            }
            return true;
        default:
            return (Executor && Executor->SupportsIntent(Msg.MessageId) &&
                Executor->ExecuteIntent(ResolvedTarget, Visual, Msg, OptionalTicket)) || bIgnoreRejection;
        }
    }

private:
    ULuauFlowActorSubsystem& Actors;
};

ULuauFlowActorSubsystem::ULuauFlowActorSubsystem() = default;
ULuauFlowActorSubsystem::~ULuauFlowActorSubsystem() = default;

bool ULuauFlowActorSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
    const UWorld* World = Cast<UWorld>(Outer);
    return World && (World->WorldType == EWorldType::Game || World->WorldType == EWorldType::PIE) &&
        Super::ShouldCreateSubsystem(Outer);
}

void ULuauFlowActorSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
    Super::Initialize(Collection);
    FlowSubsystem = Collection.InitializeDependency<ULuauFlowSubsystem>();
    if (FlowSubsystem) ObserveRuntimes();
}

void ULuauFlowActorSubsystem::ObserveRuntimes()
{
    FlowSubsystem->ObserveInstances(
        FOnLuauFlowInstance::FDelegate::CreateUObject(this, &ULuauFlowActorSubsystem::AddInstance),
        FOnLuauFlowInstance::FDelegate::CreateUObject(this, &ULuauFlowActorSubsystem::RemoveInstance));
}

ULuauFlowActorSubsystem* ULuauFlowActorSubsystem::Find(const UWorld* World, uint32 Key)
{
    auto* Root = World ? World->GetSubsystem<ULuauFlowActorSubsystem>() : nullptr;
    if (!Root || !Key) return Root;
    return Root->Instances.FindRef(Key).Get();
}

ULuauFlowActorSubsystem* ULuauFlowActorSubsystem::EnsureInstance(ULuauFlowSubsystem& RuntimeContext)
{
    if (InstanceKey || ULuauFlowSubsystem::Find(GetWorld(), RuntimeContext.GetRuntimeKey()) != &RuntimeContext)
        return nullptr;
    AddInstance(RuntimeContext);
    return Find(GetWorld(), RuntimeContext.GetRuntimeKey());
}

void ULuauFlowActorSubsystem::AddInstance(ULuauFlowSubsystem& RuntimeContext)
{
    const uint32 Key = RuntimeContext.GetRuntimeKey();
    if (FlowSubsystem->FindRuntime(Key) != &RuntimeContext) return;
    if (!Key)
    {
        if (!Dispatcher) AttachInstance();
        return;
    }
    if (Instances.Contains(Key)) return;
    auto* Child = NewObject<ULuauFlowActorSubsystem>(GetWorld(), NAME_None, RF_Transient);
    Child->InstanceKey = Key;
    Child->FlowSubsystem = &RuntimeContext;
    Child->ExecutorFactories = ExecutorFactories;
    Instances.Add(Key, Child);
    Child->AttachInstance();
}

void ULuauFlowActorSubsystem::RemoveInstance(ULuauFlowSubsystem& RuntimeContext)
{
    const auto* Existing = Instances.Find(RuntimeContext.GetRuntimeKey());
    if (!Existing || (*Existing)->FlowSubsystem != &RuntimeContext) return;
    TObjectPtr<ULuauFlowActorSubsystem> Child;
    if (Instances.RemoveAndCopyValue(RuntimeContext.GetRuntimeKey(), Child)) Child->Deinitialize();
}

void ULuauFlowActorSubsystem::AttachInstance()
{
    FlowSubsystem->ReportMissedBoot(TEXT("Actor dispatcher, cleanup and queries"));
    Dispatcher = MakeUnique<FLuauFlowActorDispatcher>(*this);
    ConfigureRuntimeHandle = FlowSubsystem->OnConfigureRuntimeDelegate.AddUObject(
        this, &ULuauFlowActorSubsystem::ConfigureRuntime);
    UnavailableHandle = FlowSubsystem->OnRuntimeUnavailableDelegate.AddWeakLambda(
        this, [this](uint64, ELuauFlowRuntimeUnavailableReason) { ClearRecords(); });
}

void ULuauFlowActorSubsystem::Deinitialize()
{
    if (!InstanceKey && FlowSubsystem)
    {
        FlowSubsystem->OnInstanceAdded.RemoveAll(this);
        FlowSubsystem->OnInstanceRemoving.RemoveAll(this);
        for (auto& Pair : Instances) Pair.Value->Deinitialize();
        Instances.Reset();
    }
    if (FlowSubsystem)
    {
        FlowSubsystem->OnConfigureRuntimeDelegate.Remove(ConfigureRuntimeHandle);
        FlowSubsystem->OnRuntimeUnavailableDelegate.Remove(UnavailableHandle);
    }
    ClearRecords();
    QueryProviders.Reset();
    ExecutorFactories.Reset();
    FlowSubsystem = nullptr;
    if (!InstanceKey) Super::Deinitialize();
}

void ULuauFlowActorSubsystem::ClearRecords()
{
    bHostConfigured = false;
    TGuardValue<bool> Clearing(bClearingRecords, true);
    const TMap<uint64, FLuauFlowActorEntityRecord> OldRecords = MoveTemp(Entities);
    LookAtObservers.Reset();
    for (const auto& Pair : OldRecords)
    {
        const FLuauFlowActorEntityRecord& Record = Pair.Value;
        if (Record.Executor && !Record.bUnbinding)
        {
            Record.Executor->OnEntityUnbinding(Record.Handle, Record.VisualComponent.Get());
        }
        if (ULuauFlowComponent* Component = Record.VisualComponent.Get())
        {
            Component->ClearBinding();
        }
    }
}

void ULuauFlowActorSubsystem::ConfigureRuntime(FLuauFlowRuntimeBootContext& BootContext)
{
    ClearRecords();
    if (!BootContext.RegisterHostCleanup(ELuauFlowHostType::Actor,
        FOnLuauFlowBeforeDestroyEntity::CreateUObject(this, &ULuauFlowActorSubsystem::BeforeDestroyEntity)))
    {
        BootContext.RejectConfiguration(TEXT("LuauFlowActor could not register its entity cleanup callback"));
        return;
    }
    if (!BootContext.RegisterHostDispatcher(lf::HostType::Actor, Dispatcher.Get()))
    {
        BootContext.RejectConfiguration(TEXT("LuauFlowActor could not register its Actor dispatcher"));
        return;
    }

    const FString ScriptRoot = FPaths::ProjectPluginsDir() / TEXT("LuauFlowActor/Scripts");
    if (FPaths::DirectoryExists(ScriptRoot) &&
        !BootContext.RegisterScriptRoot(TEXT("@luauflow-actor"), ScriptRoot))
    {
        UE_LOG(LogLuauFlow, Error, TEXT("LuauFlowActor could not register @luauflow-actor at %s"), *ScriptRoot);
    }

    const bool bDeterministic = BootContext.GetWorldConfig().bDeterministicExecution.GetValue();
    if (!bDeterministic)
    {
        FActorQueryProvider ActorQueries(*this);
        if (!BootContext.RegisterQueryProvider(&ActorQueries))
        {
            BootContext.RejectConfiguration(TEXT("LuauFlowActor could not register its built-in queries"));
            return;
        }
    }
    for (const TUniquePtr<FRegisteredQueryProvider>& Provider : QueryProviders)
    {
        if (bDeterministic && !Provider->IsDeterministic())
        {
            UE_LOG(LogLuauFlow, Warning, TEXT("LuauFlowActor rejected a nondeterministic query provider"));
            continue;
        }
        if (!BootContext.RegisterQueryProvider(Provider.Get()))
        {
            UE_LOG(LogLuauFlow, Warning, TEXT("LuauFlowActor rejected an invalid or duplicate query provider"));
        }
    }
    bHostConfigured = true;
}

bool ULuauFlowActorSubsystem::RegisterExecutorFactory(FName ExecutorId, FLuauFlowActorExecutorFactory Factory)
{
    check(IsInGameThread());
    if (ExecutorId.IsNone() || !Factory.IsBound() || ExecutorFactories.Contains(ExecutorId))
    {
        return false;
    }
    ExecutorFactories.Add(ExecutorId, MoveTemp(Factory));
    return true;
}

bool ULuauFlowActorSubsystem::RegisterQueryProvider(ILuauFlowQueryProvider* Provider)
{
    check(IsInGameThread());
    if (!Provider || !FlowSubsystem)
    {
        return false;
    }
    const ELuauFlowVMState State = FlowSubsystem->GetVMState();
    if (State != ELuauFlowVMState::Uninitialized && State != ELuauFlowVMState::Faulted)
    {
        return false;
    }
    auto Registered = MakeUnique<FRegisteredQueryProvider>();
    if (!Registered->Initialize(*Provider, QueryProviders))
    {
        return false;
    }
    QueryProviders.Add(MoveTemp(Registered));
    return true;
}

TSharedPtr<ILuauFlowActorIntentExecutor> ULuauFlowActorSubsystem::ResolveExecutor(ULuauFlowComponent& Component) const
{
    if (Component.BoundExecutor)
    {
        return Component.BoundExecutor;
    }
    if (const FLuauFlowActorExecutorFactory* Factory = ExecutorFactories.Find(Component.ExecutorId))
    {
        const FLuauFlowActorExecutorFactory FactoryCopy = *Factory;
        if (FactoryCopy.IsBound())
        {
            return FactoryCopy.Execute(Component);
        }
    }
    return nullptr;
}

bool ULuauFlowActorSubsystem::CanOwnComponent(const ULuauFlowComponent& Component, uint32 Key)
{
    if (Component.GetBindingRuntimeKey() != Key) return false;
    if (const AActor* Owner = Component.GetOwner())
    {
        TInlineComponentArray<ULuauFlowComponent*> Components;
        Owner->GetComponents(Components);
        for (const auto* Other : Components)
            if (Other != &Component && Other->GetHandle().IsValid())
                return false;
    }
    return true;
}

FLuauFlowHandle ULuauFlowActorSubsystem::BindComponentToNewEntity(ULuauFlowComponent& Component, uint32 Seed)
{
    check(IsInGameThread());
    if (!bHostConfigured || bClearingRecords || !FlowSubsystem || !FlowSubsystem->ShouldRunVM() ||
        FlowSubsystem->GetEntitySpawnPolicy() != ELuauFlowEntitySpawnPolicy::HostLifecycleAuto ||
        !CanOwnComponent(Component, InstanceKey) || Component.GetWorld() != GetWorld() || Component.Handle.IsValid())
    {
        return {};
    }
    TSharedPtr<ILuauFlowActorIntentExecutor> Executor = ResolveExecutor(Component);
    if (Component.Handle.IsValid() || !IsValid(&Component))
    {
        return {};
    }
    const FLuauFlowHandle Handle = CreateEntityRecord(Component.ScriptModule, Component.DefaultSpawnFlags,
        MoveTemp(Executor), Seed);
    if (Handle.IsValid())
    {
        if (!AttachVisualComponent(Handle, Component))
        {
            FlowSubsystem->DestroyEntity(Handle, 0);
            return {};
        }
    }
    return Handle;
}

FLuauFlowHandle ULuauFlowActorSubsystem::CreateLogicalEntity(const FString& ScriptModule, uint32 SpawnFlags,
    TSharedPtr<ILuauFlowActorIntentExecutor> Executor, uint32 Seed)
{
    check(IsInGameThread());
    if (!FlowSubsystem || FlowSubsystem->GetEntitySpawnPolicy() != ELuauFlowEntitySpawnPolicy::ExternalCommandOnly)
    {
        return {};
    }
    return CreateEntityRecord(ScriptModule, SpawnFlags, MoveTemp(Executor), Seed);
}

FLuauFlowHandle ULuauFlowActorSubsystem::CreateEntityRecord(const FString& ScriptModule, uint32 SpawnFlags,
    TSharedPtr<ILuauFlowActorIntentExecutor> Executor, uint32 Seed)
{
    if (!bHostConfigured || bClearingRecords || !FlowSubsystem || FlowSubsystem->GetVMState() != ELuauFlowVMState::Running)
    {
        return {};
    }
    if (!IsCanonicalScriptModule(ScriptModule))
    {
        UE_LOG(LogLuauFlow, Warning, TEXT("LuauFlowActor requires a canonical @alias/module path, got '%s'"),
            *ScriptModule);
        return {};
    }

    const lf::NameId Script = FlowSubsystem->InternName(ScriptModule);
    const FLuauFlowHandle Handle = FlowSubsystem->CreateEntity(ELuauFlowHostType::Actor, Script, SpawnFlags, 0, Seed);
    if (Handle.IsValid())
    {
        const auto Resolved = LuauFlow::ResolveHandle(*FlowSubsystem, Handle.GetEntityId());
        Entities.Add(Handle.GetEntityId(), {Handle, Resolved.HostEpoch, MoveTemp(Executor), {}});
    }
    return Handle;
}

const FLuauFlowActorEntityRecord* ULuauFlowActorSubsystem::FindLiveRecord(FLuauFlowHandle Handle) const
{
    const FLuauFlowActorEntityRecord* Record = Entities.Find(Handle.GetEntityId());
    if (!Record || Record->Handle != Handle || Record->bUnbinding)
    {
        return nullptr;
    }

    if (!FlowSubsystem)
    {
        return nullptr;
    }
    const auto Resolved = LuauFlow::ResolveHandle(*FlowSubsystem, Handle.GetEntityId());
    return Resolved.Handle.Raw == Handle.Raw && Resolved.HostEpoch == Record->HostEpoch ? Record : nullptr;
}

bool ULuauFlowActorSubsystem::AttachVisualComponent(FLuauFlowHandle Handle, ULuauFlowComponent& Component)
{
    check(IsInGameThread());
    const FLuauFlowActorEntityRecord* Live = FindLiveRecord(Handle);
    if (!bHostConfigured || !Live || !CanOwnComponent(Component, InstanceKey) || Component.GetWorld() != GetWorld() || (Component.Handle.IsValid() && Component.Handle != Handle) ||
        (Live->VisualComponent.IsValid() && Live->VisualComponent.Get() != &Component))
    {
        return false;
    }

    FLuauFlowActorEntityRecord& Record = Entities.FindChecked(Handle.GetEntityId());
    Record.VisualComponent = &Component;
    Component.BoundRuntimeKey = InstanceKey;
    Component.Handle = Handle;
    Component.HostEpoch = Record.HostEpoch;
    Component.BoundExecutor = Record.Executor;
    Component.bDetachedForMigration = false;
    if (Record.bHasSyncedState)
    {
        Component.SyncedState = Record.LastSyncedState;
        Component.ReplicatedLookAtActor = Record.LastLookAtActor;
    }
    RefreshLookAtReferences(Handle.GetEntityId());
    return true;
}

bool ULuauFlowActorSubsystem::DetachVisualComponent(FLuauFlowHandle Handle, ULuauFlowComponent& Component)
{
    check(IsInGameThread());
    if (!FlowSubsystem || FlowSubsystem->GetEntitySpawnPolicy() != ELuauFlowEntitySpawnPolicy::ExternalCommandOnly)
    {
        return false;
    }
    FLuauFlowActorEntityRecord* Record = Entities.Find(Handle.GetEntityId());
    if (!Record || Record->Handle != Handle ||
        !Record->VisualComponent.HasSameIndexAndSerialNumber(TWeakObjectPtr<ULuauFlowComponent>(&Component)))
    {
        return false;
    }
    Record->VisualComponent.Reset();
    Component.ClearBinding();
    RefreshLookAtReferences(Handle.GetEntityId());
    return true;
}

bool ULuauFlowActorSubsystem::DestroyLogicalEntity(FLuauFlowHandle Handle, uint8 Reason)
{
    check(IsInGameThread());
    return FindLiveRecord(Handle) && FlowSubsystem->DestroyEntity(Handle, Reason);
}

bool ULuauFlowActorSubsystem::BeforeDestroyEntity(FLuauFlowHandle Handle)
{
    const FLuauFlowActorEntityRecord* Live = Entities.Find(Handle.GetEntityId());
    if (!Live)
    {
        // Native-only entities and a deferred destroy after a debug pause have no binding.
        return true;
    }
    if (Live->bUnbinding || Live->Handle != Handle || !FlowSubsystem)
    {
        return false;
    }

    const uint64 RuntimeId = FlowSubsystem->GetRuntimeId();
    const TSharedPtr<ILuauFlowActorIntentExecutor> Executor = Live->Executor;
    const TWeakObjectPtr<ULuauFlowComponent> Visual = Live->VisualComponent;
    RemoveLookAtObserver(*Live);
    Entities.FindChecked(Handle.GetEntityId()).bUnbinding = true;
    if (Executor)
    {
        Executor->OnEntityUnbinding(Handle, Visual.Get(/*bEvenIfPendingKill=*/true));
    }

    // A callback may have torn down or replaced the runtime, reusing the same entity id.
    if (!FlowSubsystem || RuntimeId != FlowSubsystem->GetRuntimeId())
    {
        return false;
    }
    Entities.Remove(Handle.GetEntityId());
    if (ULuauFlowComponent* Component = Visual.Get(/*bEvenIfPendingKill=*/true))
    {
        if (Component->Handle == Handle)
        {
            Component->ClearBinding();
        }
    }
    RefreshLookAtReferences(Handle.GetEntityId());
    return true;
}

ULuauFlowComponent* ULuauFlowActorSubsystem::ResolveComponentByEntityId(uint64 EntityId) const
{
    check(IsInGameThread());
    const FLuauFlowActorEntityRecord* Record = Entities.Find(EntityId);
    if (Record && FindLiveRecord(Record->Handle))
    {
        return Record->VisualComponent.Get();
    }
    return nullptr;
}

AActor* ULuauFlowActorSubsystem::ResolveActorByEntityId(uint64 EntityId) const
{
    const ULuauFlowComponent* Component = ResolveComponentByEntityId(EntityId);
    AActor* Actor = Component ? Component->GetOwner() : nullptr;
    return IsValid(Actor) ? Actor : nullptr;
}

FLuauFlowHandle ULuauFlowActorSubsystem::ResolveHandleForActor(const AActor* Actor) const
{
    check(IsInGameThread());
    if (IsValid(Actor) && Actor->GetWorld() == GetWorld())
    {
        TInlineComponentArray<ULuauFlowComponent*> Components(Actor);
        for (const ULuauFlowComponent* Component : Components)
        {
            const FLuauFlowHandle Handle = Component->GetHandle();
            if (ResolveComponentByEntityId(Handle.GetEntityId()) == Component)
            {
                return Handle;
            }
        }
    }
    return {};
}

Core::MigrationHandoffPolicy ULuauFlowActorSubsystem::GetMigrationHandoffPolicy(
    FLuauFlowHandle Handle, uint32 ActiveToken) const
{
    check(IsInGameThread());
    if (const FLuauFlowActorEntityRecord* Record = FindLiveRecord(Handle))
    {
        const TSharedPtr<ILuauFlowActorIntentExecutor> Executor = Record->Executor;
        if (Executor)
        {
            return Executor->GetMigrationHandoffPolicy(Handle, Record->VisualComponent.Get(), ActiveToken);
        }
    }
    return Core::MigrationHandoffPolicy::Cancel;
}

bool ULuauFlowActorSubsystem::RegisterMigratedComponent(FLuauFlowHandle Handle, uint16 Epoch,
    ULuauFlowComponent& Component, const FLuauFlowSyncedState* OptionalState)
{
    check(IsInGameThread());
    if (!bHostConfigured || bClearingRecords || !FlowSubsystem || Handle.GetHostType() != ELuauFlowHostType::Actor ||
        FlowSubsystem->IsDestroyPending(Handle.GetEntityId()) ||
        !CanOwnComponent(Component, InstanceKey) || Component.GetWorld() != GetWorld() || (Component.Handle.IsValid() && Component.Handle != Handle))
    {
        return false;
    }

    const auto Resolved = LuauFlow::ResolveHandle(*FlowSubsystem, Handle.GetEntityId());
    if (Resolved.Handle.Raw != Handle.Raw || Resolved.HostEpoch != Epoch)
    {
        return false;
    }

    if (FLuauFlowActorEntityRecord* Record = Entities.Find(Handle.GetEntityId()))
    {
        if (Record->bUnbinding || (Record->VisualComponent.IsValid() && Record->VisualComponent.Get() != &Component))
        {
            return false;
        }
        Record->Handle = Handle;
        Record->HostEpoch = Epoch;
    }
    else
    {
        Entities.Add(Handle.GetEntityId(), {Handle, Epoch, ResolveExecutor(Component), {}});
    }

    if (!AttachVisualComponent(Handle, Component))
    {
        return false;
    }
    if (OptionalState)
    {
        UpdateSyncedState(Entities.FindChecked(Handle.GetEntityId()), *OptionalState);
    }
    return true;
}

void ULuauFlowActorSubsystem::DetachMigratingComponent(FLuauFlowHandle Handle, const ULuauFlowComponent& Component)
{
    check(IsInGameThread());
    const FLuauFlowActorEntityRecord* Record = Entities.Find(Handle.GetEntityId());
    if (Record && Record->Handle == Handle && !Record->bUnbinding &&
        Record->VisualComponent.HasSameIndexAndSerialNumber(TWeakObjectPtr<const ULuauFlowComponent>(&Component)))
    {
        RemoveLookAtObserver(*Record);
        Entities.Remove(Handle.GetEntityId());
        RefreshLookAtReferences(Handle.GetEntityId());
    }
}

void ULuauFlowActorSubsystem::RefreshLookAtReferences(uint64 TargetId)
{
    auto Observer = LookAtObservers.CreateKeyIterator(TargetId);
    if (!Observer)
    {
        return;
    }
    AActor* Target = ResolveActorByEntityId(TargetId);
    for (; Observer; ++Observer)
    {
        FLuauFlowActorEntityRecord* Record = Entities.Find(Observer.Value());
        if (Record && !Record->bUnbinding && Record->LastSyncedState.LookAt.GetEntityId() == TargetId)
        {
            Record->LastLookAtActor = Target;
            if (ULuauFlowComponent* Component = Record->VisualComponent.Get())
            {
                Component->ReplicatedLookAtActor = Target;
            }
        }
        else
        {
            Observer.RemoveCurrent();
        }
    }
}

void ULuauFlowActorSubsystem::UpdateSyncedState(FLuauFlowActorEntityRecord& Record, const FLuauFlowSyncedState& State)
{
    const uint64 TargetId = State.LookAt.GetEntityId();
    if (Record.LastSyncedState.LookAt.GetEntityId() != TargetId)
    {
        RemoveLookAtObserver(Record);
        if (TargetId != 0)
        {
            LookAtObservers.AddUnique(TargetId, Record.Handle.GetEntityId());
        }
    }
    Record.bHasSyncedState = true;
    Record.LastSyncedState = State;
    Record.LastLookAtActor = TargetId != 0 ? ResolveActorByEntityId(TargetId) : nullptr;
    if (ULuauFlowComponent* Component = Record.VisualComponent.Get())
    {
        Component->SyncedState = Record.LastSyncedState;
        Component->ReplicatedLookAtActor = Record.LastLookAtActor;
    }
}

void ULuauFlowActorSubsystem::RemoveLookAtObserver(const FLuauFlowActorEntityRecord& Record)
{
    const uint64 TargetId = Record.LastSyncedState.LookAt.GetEntityId();
    if (TargetId != 0)
    {
        LookAtObservers.RemoveSingle(TargetId, Record.Handle.GetEntityId());
    }
}
