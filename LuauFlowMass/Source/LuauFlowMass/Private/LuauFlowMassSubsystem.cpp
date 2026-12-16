// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#include "LuauFlowMassSubsystem.h"

#include "Engine/EngineBaseTypes.h"
#include "Engine/World.h"
#include "LuauFlowMassAdapters.h"
#include "LuauFlowMassProcessors.h"
#include "LuauFlowRuntimeModule.h"
#include "LuauFlowSubsystem.h"
#include "Mass/EntityFragments.h"
#include "MassCommandBuffer.h"
#include "MassEntitySubsystem.h"
#include "MassProcessingPhaseManager.h"
#include "Containers/Ticker.h"
#include "MassRequirements.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(LuauFlowMassSubsystem)

namespace
{
bool IsMassScriptPath(const FString& Path)
{
    int32 FirstSlash = INDEX_NONE;
    if (!Path.StartsWith(TEXT("@")) || !Path.FindChar(TEXT('/'), FirstSlash) || FirstSlash < 2 ||
        Path.Contains(TEXT("\\")) || Path.EndsWith(TEXT(".luau")) || Path.EndsWith(TEXT(".luauc")))
    {
        return false;
    }

    TArray<FString> Segments;
    Path.ParseIntoArray(Segments, TEXT("/"), false);
    return !Segments.ContainsByPredicate([](const FString& Segment)
    {
        return Segment.IsEmpty() || Segment == TEXT(".") || Segment == TEXT("..");
    });
}
}

class ULuauFlowMassSubsystem::FPhaseDriver final : public ILuauFlowStepDriver
{
public:
    ELuauFlowStepDriver GetDriverMode() const override { return ELuauFlowStepDriver::MassPhase; }
    uint64 GetDriverId() const override { return 0x4C464D6173730001ull; }

    void OnSelected(ULuauFlowSubsystem*, FLuauFlowStepDriverToken InToken) override
    {
        Token = MoveTemp(InToken);
        bSelected = true;
        LastFrame = 0;
    }

    void OnDeselected() override
    {
        Token = {};
        bSelected = false;
    }

    FLuauFlowStepDriverToken Token;
    bool bSelected = false;
    uint32 LastFrame = 0;
};

ULuauFlowMassSubsystem::ULuauFlowMassSubsystem() = default;
ULuauFlowMassSubsystem::~ULuauFlowMassSubsystem() = default;

bool ULuauFlowMassSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
    const UWorld* World = Cast<UWorld>(Outer);
    return World && (World->WorldType == EWorldType::Game || World->WorldType == EWorldType::PIE) &&
        Super::ShouldCreateSubsystem(Outer);
}

void ULuauFlowMassSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
    Super::Initialize(Collection);
    Flow = Collection.InitializeDependency<ULuauFlowSubsystem>();
    Entities = Collection.InitializeDependency<UMassEntitySubsystem>();
    if (Flow && Entities) ObserveRuntimes();
}

void ULuauFlowMassSubsystem::ObserveRuntimes()
{
    Flow->ObserveInstances(
        FOnLuauFlowInstance::FDelegate::CreateUObject(this, &ULuauFlowMassSubsystem::AddInstance),
        FOnLuauFlowInstance::FDelegate::CreateUObject(this, &ULuauFlowMassSubsystem::RemoveInstance));
}

ULuauFlowMassSubsystem* ULuauFlowMassSubsystem::Find(const UWorld* World, uint32 Key)
{
    auto* Root = World ? World->GetSubsystem<ULuauFlowMassSubsystem>() : nullptr;
    if (!Root || !Key) return Root;
    return Root->Instances.FindRef(Key).Get();
}

void ULuauFlowMassSubsystem::AddInstance(ULuauFlowSubsystem& RuntimeContext)
{
    const uint32 Key = RuntimeContext.GetRuntimeKey();
    if (Flow->FindRuntime(Key) != &RuntimeContext) return;
    if (!Key)
    {
        if (!Dispatcher) AttachInstance();
        return;
    }
    if (Instances.Contains(Key)) return;
    auto* Child = NewObject<ULuauFlowMassSubsystem>(GetWorld(), NAME_None, RF_Transient);
    Child->InstanceKey = Key;
    Child->Flow = &RuntimeContext;
    Child->Entities = Entities;
    Child->AccessOwner = this;
    Instances.Add(Key, Child);
    Child->AttachInstance();
}

void ULuauFlowMassSubsystem::RemoveInstance(ULuauFlowSubsystem& RuntimeContext)
{
    const auto* Existing = Instances.Find(RuntimeContext.GetRuntimeKey());
    if (!Existing || (*Existing)->Flow != &RuntimeContext) return;
    TObjectPtr<ULuauFlowMassSubsystem> Child;
    if (Instances.RemoveAndCopyValue(RuntimeContext.GetRuntimeKey(), Child)) Child->Deinitialize();
}

void ULuauFlowMassSubsystem::RegisterPendingPhaseDriver()
{
    if (!bPhaseDriverPending || Flow->GetVMState() == ELuauFlowVMState::Booting) return;
    bPhaseDriverPending = false;
    if (!Flow->RegisterStepDriverProvider(*PhaseDriver))
    {
        UE_LOG(LogLuauFlow, Error, TEXT("RuntimeKey %u could not register the MassPhase step driver"), InstanceKey);
    }
}

void ULuauFlowMassSubsystem::AttachInstance()
{
    if (!Flow || !Entities)
    {
        return;
    }

    PhaseDriver = MakeUnique<FPhaseDriver>();
    Flow->ReportMissedBoot(TEXT("Mass dispatcher, lifecycle and queries"));
    Dispatcher = MakeUnique<FLuauFlowMassDispatcher>(*this);
    QueryProvider = MakeUnique<FLuauFlowMassQueryProvider>(*this);
    if (!InstanceKey) RegisterMassQueryFragment(*FTransformFragment::StaticStruct(), EMassFragmentAccessScope::Indirect);

    // A host initialized from a Boot callback cannot change the active driver selection.
    // Register on startup (or failed-boot cleanup) so the next boot can select MassPhase.
    if (Flow->GetVMState() == ELuauFlowVMState::Booting)
    {
        Flow->OnRuntimeStartedDelegate.AddUObject(this, &ULuauFlowMassSubsystem::RegisterPendingPhaseDriver);
        Flow->OnRuntimeResetDelegate.AddUObject(this, &ULuauFlowMassSubsystem::RegisterPendingPhaseDriver);
    }
    else RegisterPendingPhaseDriver();
    Flow->OnConfigureRuntimeDelegate.AddUObject(this, &ULuauFlowMassSubsystem::ConfigureRuntime);
    Flow->OnRuntimeStartedDelegate.AddUObject(this, &ULuauFlowMassSubsystem::BindExistingEntities);
    Flow->OnCheckHostIdle.AddWeakLambda(this, [this](bool& bIdle)
    {
        auto* Manager = TryGetEntityManager();
        if (PhaseContext || bInOutOfPhaseStep || (Manager && Manager->IsProcessing())) bIdle = false;
    });
    Flow->OnRuntimeUnavailableDelegate.AddWeakLambda(this, [this](uint64 Generation, ELuauFlowRuntimeUnavailableReason)
    {
        bHostConfigured = false;
        auto* Manager = TryGetEntityManager();
        if (!Manager || !Manager->IsProcessing() || PhaseContext)
        {
            ClearBindings();
            return;
        }
        // Outside the declared Mass phase, wait for producers to finish before touching fragments.
        FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateWeakLambda(this, [this, Generation](float)
        {
            if (!Flow || Flow->GetRuntimeId() != Generation) return false;
            auto* Current = TryGetEntityManager();
            if (Current && Current->IsProcessing()) return true;
            ClearBindings();
            return false;
        }));
    });
    Flow->OnRuntimeResetDelegate.AddUObject(this, &ULuauFlowMassSubsystem::ClearBindings);
    Flow->OnBeforeStepDelegate.AddUObject(this, &ULuauFlowMassSubsystem::PrepareFrame);
    Flow->OnAfterStepDelegate.AddUObject(this, &ULuauFlowMassSubsystem::FinishFrame);
}

void ULuauFlowMassSubsystem::OnWorldEndPlay(UWorld& InWorld)
{
    ClearBindings();
    Super::OnWorldEndPlay(InWorld);
}

void ULuauFlowMassSubsystem::Deinitialize()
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
        Flow->OnConfigureRuntimeDelegate.RemoveAll(this);
        Flow->OnRuntimeStartedDelegate.RemoveAll(this);
        Flow->OnCheckHostIdle.RemoveAll(this);
        Flow->OnRuntimeUnavailableDelegate.RemoveAll(this);
        Flow->OnRuntimeResetDelegate.RemoveAll(this);
        Flow->OnBeforeStepDelegate.RemoveAll(this);
        Flow->OnAfterStepDelegate.RemoveAll(this);
        if (PhaseDriver)
        {
            // A selected provider remains alive until the Runtime deselects it during its own teardown.
            Flow->UnregisterStepDriverProvider(*PhaseDriver);
        }
    }
    ClearBindings();
    Entities = nullptr;
    Executors.Reset();
    if (!InstanceKey) Super::Deinitialize();
}

void ULuauFlowMassSubsystem::ConfigureRuntime(FLuauFlowRuntimeBootContext& BootContext)
{
    bHostConfigured = false;
    if (!BootContext.RegisterHostDispatcher(lf::HostType::Mass, Dispatcher.Get()))
    {
        BootContext.RejectConfiguration(TEXT("LuauFlow Mass could not register its host dispatcher"));
        return;
    }
    if (!BootContext.RegisterBeforeDestroyEntity(ELuauFlowHostType::Mass,
        FOnLuauFlowBeforeDestroyEntity::CreateUObject(this, &ULuauFlowMassSubsystem::BeforeDestroyEntity)))
    {
        BootContext.RejectConfiguration(TEXT("LuauFlow Mass could not register its entity cleanup callback"));
        return;
    }
    if (!BootContext.GetWorldConfig().bDeterministicExecution.GetValue() &&
        !BootContext.RegisterQueryProvider(QueryProvider.Get()))
    {
        BootContext.RejectConfiguration(TEXT("LuauFlow Mass could not register its query provider"));
        return;
    }
    bHostConfigured = true;
}

bool ULuauFlowMassSubsystem::RegisterExecutor(FName ExecutorId, TSharedPtr<ILuauFlowMassIntentExecutor> Executor)
{
    check(IsInGameThread());
    if (InstanceKey || AccessRegistry.IsFrozen())
    {
        UE_LOG(LogLuauFlow, Error, TEXT("LuauFlow Mass executor registration is frozen"));
        return false;
    }
    if (ExecutorId.IsNone() || !Executor || Executors.Contains(ExecutorId))
    {
        return false;
    }
    Executor->RegisterFragmentAccess(AccessRegistry);
    Executors.Add(ExecutorId, MoveTemp(Executor));
    return true;
}

bool ULuauFlowMassSubsystem::RegisterMassQueryFragment(const UScriptStruct& FragmentType, EMassFragmentAccessScope Scope)
{
    return !InstanceKey && AccessRegistry.Register({&FragmentType, EMassFragmentAccess::ReadOnly, Scope});
}

bool ULuauFlowMassSubsystem::UnfreezeFragmentAccessForRebuild()
{
    check(IsInGameThread());
    FMassEntityManager* Manager = TryGetEntityManager();
    if (InstanceKey || !Manager || PhaseContext || bInOutOfPhaseStep || Manager->IsProcessing() ||
        Manager->Defer().HasPendingCommands())
    {
        return false;
    }
    AccessRegistry.UnfreezeForRebuild();
    return true;
}

FMassEntityManager* ULuauFlowMassSubsystem::TryGetEntityManager() const
{
    // The subsystem UObject can outlive its manager during world teardown.
    return Entities && Entities->GetInitializationState().bInitializeCalled
        ? &Entities->GetMutableEntityManager() : nullptr;
}

lf::InboundStaging* ULuauFlowMassSubsystem::GetInboundStaging() const
{
    return bHostConfigured && Flow ? Flow->GetInboundStaging() : nullptr;
}

const FMassLogicalEntityBinding* ULuauFlowMassSubsystem::FindBinding(FLuauFlowHandle Handle) const
{
    check(IsInGameThread());
    const FMassLogicalEntityBinding* Binding = Bindings.Find(Handle.GetEntityId());
    return Binding && Binding->LogicalHandle == Handle ? Binding : nullptr;
}

FMassLogicalEntityBinding* ULuauFlowMassSubsystem::FindBindingMutable(FLuauFlowHandle Handle)
{
    return const_cast<FMassLogicalEntityBinding*>(FindBinding(Handle));
}

bool ULuauFlowMassSubsystem::SupportsStaging(const ILuauFlowMassIntentExecutor& Executor) const
{
    const uint32 Required = Executor.GetRequiredStagingShards();
    if (!Required) return true;
    const auto* Staging = GetInboundStaging();
    if (Staging && Staging->GetShardCount() >= Required) return true;
    UE_LOG(LogLuauFlow, Warning, TEXT("RuntimeKey %u cannot bind Mass executor. Requires at least %u worker staging shards."),
        InstanceKey, Required);
    return false;
}

TSharedPtr<ILuauFlowMassIntentExecutor> ULuauFlowMassSubsystem::PrepareMigrationTarget(
    FMassEntityHandle Entity, FName ExecutorId, TSharedPtr<ILuauFlowMassIntentExecutor> DirectExecutor) const
{
    check(IsInGameThread());
    const FMassEntityManager* Manager = TryGetEntityManager();
    if (!bHostConfigured || bClearingBindings || !Manager || Manager->IsProcessing() || !Manager->IsEntityActive(Entity) ||
        !Manager->DoesEntityHaveElement<FMassLuauFlowTag>(Entity))
    {
        return nullptr;
    }

    const auto* Fragment = Manager->GetFragmentDataPtr<FMassLuauFlowFragment>(Entity);
    constexpr uint8 BusyFlags = FMassLuauFlowFragment::Spawned | FMassLuauFlowFragment::PendingDespawn;
    if (!Fragment || Fragment->Handle.IsValid() || (Fragment->Flags & BusyFlags) != 0)
    {
        return nullptr;
    }
    if (!DirectExecutor)
    {
        const auto Executor = (AccessOwner ? AccessOwner->Executors : Executors).FindRef(ExecutorId);
        return Executor && SupportsStaging(*Executor) ? Executor : nullptr;
    }
    if (!SupportsStaging(*DirectExecutor)) return nullptr;

    FLuauFlowMassAccessRegistry RequiredAccess;
    DirectExecutor->RegisterFragmentAccess(RequiredAccess);
    for (const auto& Required : RequiredAccess.GetEntries())
    {
        if (!GetAccessRegistry().GetEntries().ContainsByPredicate([&](const FMassFragmentAccessDesc& Registered)
        {
            return Registered.FragmentType == Required.FragmentType && Registered.Scope == Required.Scope &&
                (Registered.Access == Required.Access || Registered.Access == EMassFragmentAccess::ReadWrite);
        }))
        {
            return nullptr;
        }
    }
    return DirectExecutor;
}

bool ULuauFlowMassSubsystem::RemoveMigratedBinding(FLuauFlowHandle PreviousHandle, FMassEntityHandle Entity)
{
    check(IsInGameThread());
    FMassEntityManager* Manager = TryGetEntityManager();
    const FMassLogicalEntityBinding* Binding = FindBinding(PreviousHandle);
    if (bClearingBindings || !Flow || !Binding || Binding->OptionalVisualEntity != Entity ||
        !Manager || Manager->IsProcessing() || !Manager->IsEntityActive(Entity) ||
        !Manager->DoesEntityHaveElement<FMassLuauFlowMigratingTag>(Entity))
    {
        return false;
    }

    const auto Resolved = LuauFlow::ResolveHandle(*Flow, PreviousHandle.GetEntityId());
    auto* Fragment = Manager->GetFragmentDataPtr<FMassLuauFlowFragment>(Entity);
    if (!Fragment || Fragment->Handle != PreviousHandle || Resolved.Handle.GetHostType() != lf::HostType::Actor ||
        Resolved.HostEpoch == Binding->HostEpoch)
    {
        return false;
    }
    // The executor has already applied the handoff policy. Logical destruction would revoke a continued task.
    Bindings.Remove(PreviousHandle.GetEntityId());
    PendingSpawns.Remove(Entity);
    *Fragment = {};
    return true;
}

bool ULuauFlowMassSubsystem::InstallMigratedBinding(FLuauFlowHandle NewHandle, uint16 NewEpoch,
    FMassEntityHandle Entity, TSharedPtr<ILuauFlowMassIntentExecutor> Executor)
{
    check(IsInGameThread());
    FMassEntityManager* Manager = TryGetEntityManager();
    if (!bHostConfigured || bClearingBindings || !Flow || !Executor || !SupportsStaging(*Executor) || !Manager || Manager->IsProcessing() ||
        !Manager->IsEntityActive(Entity) || !Manager->DoesEntityHaveElement<FMassLuauFlowMigratingTag>(Entity) ||
        !Manager->DoesEntityHaveElement<FMassLuauFlowTag>(Entity) || Bindings.Contains(NewHandle.GetEntityId()))
    {
        return false;
    }
    const auto* Config = Manager->GetConstSharedFragmentDataPtr<FMassLuauFlowConfigSharedFragment>(Entity);
    if ((Config ? Config->RuntimeKey : 0u) != InstanceKey) return false;
    const auto Resolved = LuauFlow::ResolveHandle(*Flow, NewHandle.GetEntityId());
    auto* Fragment = Manager->GetFragmentDataPtr<FMassLuauFlowFragment>(Entity);
    constexpr uint8 BusyFlags = FMassLuauFlowFragment::Spawned | FMassLuauFlowFragment::PendingDespawn;
    if (!Fragment || Fragment->Handle.IsValid() || (Fragment->Flags & BusyFlags) != 0 ||
        NewHandle.GetHostType() != ELuauFlowHostType::Mass || Resolved.Handle.Raw != NewHandle.Raw ||
        Resolved.HostEpoch != NewEpoch || Resolved.HostUserData != Entity.AsNumber())
    {
        return false;
    }

    Bindings.Add(NewHandle.GetEntityId(), FMassLogicalEntityBinding{MoveTemp(Executor), Entity, NewHandle, NewEpoch});
    PendingSpawns.Remove(Entity);
    Fragment->RuntimeKey = InstanceKey;
    Fragment->RuntimeId = Flow->GetRuntimeId();
    Fragment->Handle = NewHandle;
    Fragment->HostEpoch = NewEpoch;
    Fragment->Flags = FMassLuauFlowFragment::Spawned;
    return true;
}

FLuauFlowHandle ULuauFlowMassSubsystem::CreateBinding(const FString& ScriptModule, uint32 SpawnFlags, FName ExecutorId,
    FMassEntityHandle VisualEntity, uint32 Seed)
{
    if (!bHostConfigured || bClearingBindings || !Flow || Flow->GetVMState() != ELuauFlowVMState::Running)
    {
        return {};
    }
    if (!IsMassScriptPath(ScriptModule))
    {
        UE_LOG(LogLuauFlow, Warning, TEXT("LuauFlow Mass requires a canonical @alias/module path, got '%s'"), *ScriptModule);
        return {};
    }

    const auto Executor = (AccessOwner ? AccessOwner->Executors : Executors).FindRef(ExecutorId);
    if (Executor && !SupportsStaging(*Executor)) return {};
    const lf::NameId Script = Flow->InternName(ScriptModule);
    const FLuauFlowHandle Handle = Flow->CreateEntity(ELuauFlowHostType::Mass, Script, SpawnFlags,
        VisualEntity.IsSet() ? VisualEntity.AsNumber() : 0, Seed);
    if (Handle.IsValid())
    {
        Bindings.Add(Handle.GetEntityId(), FMassLogicalEntityBinding{Executor, VisualEntity, Handle, 1});
    }
    return Handle;
}

FLuauFlowHandle ULuauFlowMassSubsystem::CreateLogicalEntity(const FString& ScriptModule, uint32 SpawnFlags,
    FName ExecutorId, uint32 Seed)
{
    check(IsInGameThread());
    if (!Flow || Flow->GetEntitySpawnPolicy() != ELuauFlowEntitySpawnPolicy::ExternalCommandOnly)
    {
        return {};
    }
    return CreateBinding(ScriptModule, SpawnFlags, ExecutorId, {}, Seed);
}

bool ULuauFlowMassSubsystem::Attach(FMassLogicalEntityBinding& Binding, FMassEntityHandle VisualEntity)
{
    FMassEntityManager* Manager = TryGetEntityManager();
    if (!Manager || Binding.OptionalVisualEntity.IsSet() || Manager->IsProcessing() ||
        !Manager->IsEntityActive(VisualEntity) ||
        !Manager->DoesEntityHaveElement<FMassLuauFlowTag>(VisualEntity) ||
        Manager->DoesEntityHaveElement<FMassLuauFlowMigratingTag>(VisualEntity))
    {
        return false;
    }
    FMassLuauFlowFragment* Fragment = Manager->GetFragmentDataPtr<FMassLuauFlowFragment>(VisualEntity);
    const auto* Settings = Manager->GetConstSharedFragmentDataPtr<FMassLuauFlowConfigSharedFragment>(VisualEntity);
    if (!Fragment || Fragment->Handle.IsValid() || (Settings ? Settings->RuntimeKey : 0u) != InstanceKey)
    {
        return false;
    }

    Binding.OptionalVisualEntity = VisualEntity;
    Fragment->RuntimeKey = InstanceKey;
    Fragment->RuntimeId = Flow->GetRuntimeId();
    Fragment->Handle = Binding.LogicalHandle;
    Fragment->HostEpoch = Binding.HostEpoch;
    Fragment->Flags |= FMassLuauFlowFragment::Spawned;
    return true;
}

bool ULuauFlowMassSubsystem::BindVisualEntity(FLuauFlowHandle Handle, FMassEntityHandle VisualEntity)
{
    check(IsInGameThread());
    FMassLogicalEntityBinding* Binding = FindBindingMutable(Handle);
    return bHostConfigured && !bClearingBindings && Flow && Flow->GetVMState() == ELuauFlowVMState::Running &&
        Flow->GetEntitySpawnPolicy() == ELuauFlowEntitySpawnPolicy::ExternalCommandOnly && Binding &&
        Attach(*Binding, VisualEntity);
}

bool ULuauFlowMassSubsystem::UnbindVisualEntity(FLuauFlowHandle Handle, FMassEntityHandle VisualEntity)
{
    check(IsInGameThread());
    FMassLogicalEntityBinding* Binding = FindBindingMutable(Handle);
    if (bClearingBindings || !Flow || Flow->GetEntitySpawnPolicy() != ELuauFlowEntitySpawnPolicy::ExternalCommandOnly ||
        !Binding || !VisualEntity.IsSet() || Binding->OptionalVisualEntity != VisualEntity)
    {
        return false;
    }
    FMassEntityManager* Manager = TryGetEntityManager();
    if (!Manager || Manager->IsProcessing())
    {
        return false;
    }

    Binding->OptionalVisualEntity = {};
    if (Manager->IsEntityActive(VisualEntity))
    {
        if (auto* Fragment = Manager->GetFragmentDataPtr<FMassLuauFlowFragment>(VisualEntity);
            Fragment && Fragment->Handle == Handle)
        {
            *Fragment = {};
        }
    }
    return true;
}

bool ULuauFlowMassSubsystem::DestroyLogicalEntity(FLuauFlowHandle Handle, uint8 Reason)
{
    check(IsInGameThread());
    return Flow && !bClearingBindings && FindBinding(Handle) && Flow->DestroyEntity(Handle, Reason);
}

bool ULuauFlowMassSubsystem::BeforeDestroyEntity(FLuauFlowHandle Handle)
{
    if (bClearingBindings)
    {
        return false;
    }
    if (FindBinding(Handle))
    {
        if (const FMassEntityManager* Manager = TryGetEntityManager();
            Manager && Manager->IsProcessing() && !PhaseContext && ObservedDespawn != Handle)
        {
            UE_LOG(LogLuauFlow, Error, TEXT("LuauFlow Mass cannot unbind an entity during unrelated Mass processing"));
            return false;
        }
        FMassLogicalEntityBinding Binding;
        Bindings.RemoveAndCopyValue(Handle.GetEntityId(), Binding);
        Unbind(MoveTemp(Binding));
    }
    return true;
}

void ULuauFlowMassSubsystem::Unbind(FMassLogicalEntityBinding Binding)
{
    FMassEntityManager* Manager = TryGetEntityManager();
    if (!Manager)
    {
        return;
    }
    const FMassEntityHandle Visual = Binding.OptionalVisualEntity;
    if (Binding.CachedExecutor)
    {
        Binding.CachedExecutor->OnEntityUnbinding(*Manager, Binding.LogicalHandle,
            Manager->IsEntityActive(Visual) ? Visual : FMassEntityHandle{});
        Manager = TryGetEntityManager();
    }
    if (Manager && Manager->IsEntityActive(Visual))
    {
        if (auto* Fragment = Manager->GetFragmentDataPtr<FMassLuauFlowFragment>(Visual);
            Fragment && Fragment->RuntimeKey == InstanceKey && Fragment->Handle == Binding.LogicalHandle)
        {
            *Fragment = {};
        }
    }
}

void ULuauFlowMassSubsystem::ClearBindings()
{
    bHostConfigured = false;
    if (bClearingBindings)
    {
        return;
    }
    TGuardValue<bool> Clearing(bClearingBindings, true);
    PendingSpawns.Reset();
    PendingDespawns.Reset();
    PositionSnapshot.Reset();
    bInOutOfPhaseStep = false;
    auto OldBindings = MoveTemp(Bindings);
    for (auto& Entry : OldBindings)
    {
        Unbind(MoveTemp(Entry.Value));
    }
}

void ULuauFlowMassSubsystem::ObserveSpawn(FMassEntityHandle Entity, FMassLuauFlowFragment& Fragment,
    const FMassLuauFlowConfigSharedFragment& Config)
{
    check(IsInGameThread());
    if (!bHostConfigured || Config.RuntimeKey != InstanceKey || bClearingBindings || !Flow || !Flow->ShouldRunVM() ||
        Flow->GetEntitySpawnPolicy() != ELuauFlowEntitySpawnPolicy::HostLifecycleAuto || Fragment.Handle.IsValid())
    {
        return;
    }
    if (Flow->GetVMState() == ELuauFlowVMState::DebugPaused)
    {
        PendingSpawns.Add(Entity);
        return;
    }

    const FLuauFlowHandle Handle = CreateBinding(Config.ScriptModule, Config.SpawnFlags, Config.ExecutorId, Entity, 0);
    if (Handle.IsValid())
    {
        Fragment.RuntimeKey = InstanceKey;
        Fragment.RuntimeId = Flow->GetRuntimeId();
        Fragment.Handle = Handle;
        Fragment.HostEpoch = 1;
        Fragment.Flags |= FMassLuauFlowFragment::Spawned;
    }
}

void ULuauFlowMassSubsystem::BindExistingEntities()
{
    FMassEntityManager* Manager = TryGetEntityManager();
    if (!bHostConfigured || !Manager || Flow->GetEntitySpawnPolicy() != ELuauFlowEntitySpawnPolicy::HostLifecycleAuto)
    {
        return;
    }
    if (Manager->IsProcessing())
    {
        Flow->FaultRuntime(TEXT("LuauFlow Mass automatic binding at boot requires a GT boundary outside Mass processing"));
        return;
    }

    FMassFragmentRequirements Requirements;
    Requirements.Initialize(Manager->AsShared());
    Requirements.AddRequirement<FMassLuauFlowFragment>(EMassFragmentAccess::ReadWrite);
    Requirements.AddTagRequirement<FMassLuauFlowTag>(EMassFragmentPresence::All);
    Requirements.AddTagRequirement<FMassLuauFlowMigratingTag>(EMassFragmentPresence::None);
    TArray<FMassArchetypeHandle> Archetypes;
    Manager->GetMatchingArchetypes(Requirements, Archetypes);
    for (const auto& Archetype : Archetypes)
    {
        Manager->ForEachArchetypeChunkEntityList(Archetype, [this](TConstArrayView<FMassEntityHandle> Chunk)
        {
            for (FMassEntityHandle Entity : Chunk)
            {
                BindObservedEntity(Entity);
            }
        });
    }
}

void ULuauFlowMassSubsystem::BindObservedEntity(FMassEntityHandle Entity)
{
    FMassEntityManager* Manager = TryGetEntityManager();
    if (!Manager || !Manager->IsEntityActive(Entity) || !Manager->DoesEntityHaveElement<FMassLuauFlowTag>(Entity) ||
        Manager->DoesEntityHaveElement<FMassLuauFlowMigratingTag>(Entity))
    {
        return;
    }
    auto* Fragment = Manager->GetFragmentDataPtr<FMassLuauFlowFragment>(Entity);
    const auto* Config = Manager->GetConstSharedFragmentDataPtr<FMassLuauFlowConfigSharedFragment>(Entity);
    if (Fragment && Config)
    {
        ObserveSpawn(Entity, *Fragment, *Config);
    }
}

void ULuauFlowMassSubsystem::DrainPendingLifecycle()
{
    for (FLuauFlowHandle Handle : PendingDespawns)
    {
        if (LuauFlow::ResolveHandle(*Flow, Handle.GetEntityId()).Handle == LuauFlow::FromUE(Handle) &&
            !Flow->DestroyEntity(Handle, 0) && Flow->GetVMState() == ELuauFlowVMState::Running)
        {
            Flow->FaultRuntime(TEXT("LuauFlow Mass could not submit a deferred despawn"));
        }
    }
    PendingDespawns.Reset();
    for (FMassEntityHandle Entity : PendingSpawns)
    {
        BindObservedEntity(Entity);
    }
    PendingSpawns.Reset();
}

void ULuauFlowMassSubsystem::ObserveDespawn(FMassEntityHandle Entity, FMassLuauFlowFragment& Fragment)
{
    check(IsInGameThread());
    if (bClearingBindings || !Flow || !Flow->ShouldRunVM())
    {
        return;
    }
    if (Fragment.RuntimeKey != InstanceKey || Fragment.RuntimeId != Flow->GetRuntimeId()) return;
    FMassLogicalEntityBinding* Binding = FindBindingMutable(Fragment.Handle);
    if (!Binding || Binding->OptionalVisualEntity != Entity)
    {
        return;
    }
    if (Flow->GetEntitySpawnPolicy() == ELuauFlowEntitySpawnPolicy::ExternalCommandOnly)
    {
        Binding->OptionalVisualEntity = {};
        Fragment = {};
        return;
    }

    const FLuauFlowHandle Handle = Binding->LogicalHandle;
    // The observer owns the departing fragment even while its processing scope is active.
    TGuardValue<FLuauFlowHandle> Observing(ObservedDespawn, Handle);
    if (Flow->DestroyEntity(Handle, 0))
    {
        return;
    }

    if (Flow->GetVMState() == ELuauFlowVMState::DebugPaused)
    {
        PendingDespawns.Add(Handle);
    }
    // Revoke the executor while the visual entity is still accessible, even if the VM is paused or faulted.
    BeforeDestroyEntity(Handle);
}

void ULuauFlowMassSubsystem::AddPhasePrerequisite(FTickFunction& Tick, UObject& PhaseOwner,
    const FMassProcessingPhaseManager& PhaseManager, EMassProcessingPhase Phase)
{
    // MassSimulation exposes its live manager as const. The tick API records a mutable tick-function pointer.
    Tick.AddPrerequisite(&PhaseOwner, const_cast<FTickFunction&>(PhaseManager.GetProcessingPhaseTickFunction(Phase)));
}

void ULuauFlowMassSubsystem::AddDefaultWorldTickPrerequisite(UObject& PhaseOwner,
    const FMassProcessingPhaseManager& PhaseManager, EMassProcessingPhase Phase)
{
    Flow->AddDefaultWorldTickPrerequisite(PhaseOwner,
        const_cast<FTickFunction&>(PhaseManager.GetProcessingPhaseTickFunction(Phase)));
}

void ULuauFlowMassSubsystem::RefreshPositionSnapshot(const FMassEntityManager& Manager)
{
    PositionSnapshot.Reset();
    if (Flow->IsDeterministicExecution())
    {
        return;
    }
    for (const auto& Entry : Bindings)
    {
        const FMassLogicalEntityBinding& Binding = Entry.Value;
        if (!Manager.IsEntityActive(Binding.OptionalVisualEntity))
        {
            continue;
        }
        if (const auto* Transform = Manager.GetFragmentDataPtr<FTransformFragment>(Binding.OptionalVisualEntity))
        {
            PositionSnapshot.Add(Binding.LogicalHandle.Raw, Transform->GetTransform().GetLocation());
        }
    }
}

void ULuauFlowMassSubsystem::PrepareFrame()
{
    if (!bHostConfigured) return;
    FMassEntityManager* Manager = TryGetEntityManager();
    if (!Manager || PhaseContext)
    {
        return;
    }

    if (Manager->IsProcessing() || Manager->Defer().HasPendingCommands())
    {
        Flow->FaultRuntime(TEXT("LuauFlow Mass frame barrier started with an active phase or pending Mass commands"));
        return;
    }

    bInOutOfPhaseStep = true;
    RefreshPositionSnapshot(*Manager);
}

void ULuauFlowMassSubsystem::FinishFrame()
{
    if (!bHostConfigured && !bInOutOfPhaseStep) return;
    FMassEntityManager* Manager = TryGetEntityManager();
    if (!Manager)
    {
        bInOutOfPhaseStep = false;
        return;
    }
    if (bInOutOfPhaseStep)
    {
        if (Manager->IsProcessing())
        {
            Flow->FaultRuntime(TEXT("LuauFlow Mass cannot flush deferred commands during Mass processing"));
        }
        else
        {
            Manager->FlushCommands();
            if (Manager->Defer().HasPendingCommands())
            {
                Flow->FaultRuntime(TEXT("LuauFlow Mass deferred commands did not drain after FlushCommands"));
            }
        }
        bInOutOfPhaseStep = false;
    }
    if (Flow->GetVMState() == ELuauFlowVMState::Running &&
        (!PendingDespawns.IsEmpty() || !PendingSpawns.IsEmpty()))
    {
        DrainPendingLifecycle();
    }
}

bool ULuauFlowMassSubsystem::ExecuteExternalBarrierFrame(const FLuauFlowStepDriverToken& Token, uint32 FrameIndex,
    double LogicDeltaTime)
{
    check(IsInGameThread());
    return !PhaseContext && Flow && Flow->ExecuteStep(Token, FrameIndex, LogicDeltaTime);
}

void UMassLuauFlowStepProcessor::Execute(FMassEntityManager& EntityManager, FMassExecutionContext& Context)
{
    check(IsInGameThread());
    UWorld* World = EntityManager.GetWorld();
    auto* Root = ULuauFlowSubsystem::Find(World, 0);
    if (!Root) return;
    for (uint32 RuntimeKey : Root->GetRuntimeKeys())
    {
        auto* Mass = ULuauFlowMassSubsystem::Find(World, RuntimeKey);
        if (!Mass || !Mass->Flow || !Mass->PhaseDriver || Mass->Flow->GetVMState() != ELuauFlowVMState::Running)
        {
            continue;
        }

        auto& Driver = *Mass->PhaseDriver;
        ULuauFlowSubsystem& Runtime = *Mass->Flow;
        if (Driver.bSelected)
        {
            TGuardValue<FMassExecutionContext*> PhaseScope(Mass->PhaseContext, &Context);
            const uint32 Frame = Driver.LastFrame + 1;
            if (Runtime.ExecuteStep(Driver.Token, Frame, Context.GetDeltaTimeSeconds()))
            {
                Driver.LastFrame = Frame;
            }
            continue;
        }

        const FMassStepConsumerKey Key(Driver);
        Runtime.DrainAuthorizedExternalFramesForMassPhase(Key, ExternalFrames);
        if (!ExternalFrames.IsEmpty())
        {
            TGuardValue<FMassExecutionContext*> PhaseScope(Mass->PhaseContext, &Context);
            Runtime.ExecuteAuthorizedExternalFrameForMassPhase(Key, ExternalFrames[0]);
        }
    }
}
