// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#include "LuauFlowMassStandardTraits.h"

#include "Engine/World.h"
#include "HAL/IConsoleManager.h"
#include "LuauFlowMassReplication.h"
#include "LuauFlowMassStandardExecutor.h"
#include "LuauFlowMassStandardSubsystem.h"
#include "LuauFlowMassSubsystem.h"
#include "LuauFlowRuntimeModule.h"
#include "Mass/EntityFragments.h"
#include "MassEntityTemplateRegistry.h"
#include "MassEntityUtils.h"
#include "MassNavigationFragments.h"
#include "MassReplicationSubsystem.h"
#include "MassReplicationTrait.h"
#include "Modules/ModuleManager.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(LuauFlowMassStandardTraits)
#include UE_INLINE_GENERATED_CPP_BY_NAME(LuauFlowMassStandardTypes)
#include UE_INLINE_GENERATED_CPP_BY_NAME(LuauFlowMassStandardSubsystem)

IMPLEMENT_MODULE(FDefaultModuleImpl, LuauFlowMassStandard)

void FMassLuauFlowSyncedStateFragment::ApplyState(const FLuauFlowSyncedState& State, float WorldTime, bool bInitial)
{
    if (State.ActionId == 0)
    {
        ActionStartTime = 0.0f;
    }
    else if (bInitial || State.ActionId != SyncedState.ActionId || State.ActionCounter != SyncedState.ActionCounter)
    {
        ActionStartTime = WorldTime;
    }
    SyncedState = State;
}

const FLuauFlowMassActionTableEntry* ULuauFlowMassActionTable::FindAction(uint8 ActionId) const
{
    return ActionId != 0 ? Actions.Find(ActionId) : nullptr;
}

FLuauFlowMassVATData FLuauFlowMassVATData::FromState(const FMassLuauFlowSyncedStateFragment& State,
    const FMassLuauFlowActionStateFragment& Action, const FMassLuauFlowPresentationSettings& Settings)
{
    const uint8 ActionId = State.SyncedState.ActionId;
    const FLuauFlowMassActionTableEntry* Entry = Settings.ActionTable ? Settings.ActionTable->FindAction(ActionId) : nullptr;
    FLuauFlowMassVATData Result;
    const uint32 Flags = State.SyncedState.StateFlags;
    Result.StateFlags = static_cast<float>(Flags);
    Result.StateFlagsLow = Settings.bUseLegacyVATLayout ? Result.StateFlags : static_cast<float>(Flags & 0xffffu);
    Result.StateFlagsHigh = Settings.bUseLegacyVATLayout ? 0.0f : static_cast<float>(Flags >> 16);
    Result.RowIndex = static_cast<float>(Entry ? Entry->VATRowIndex : Settings.IdleVATRowIndex);
    if (Entry)
    {
        Result.StartTime = State.ActionStartTime;
        Result.PlayRate = Action.CurrentActionId == ActionId ? Action.PlayRate : 1.0f;
    }
    return Result;
}

void UMassLuauFlowStandardMoveTrait::BuildTemplate(FMassEntityTemplateBuildContext& BuildContext, const UWorld& World) const
{
    FMassEntityManager& Manager = UE::Mass::Utils::GetEntityManagerChecked(World);
    BuildContext.AddFragment<FMassLuauFlowStandardMoveFragment>();
    BuildContext.AddTag<FMassLuauFlowStandardMoveTag>();
    BuildContext.AddFragment<FTransformFragment>();
    BuildContext.AddFragment<FMassVelocityFragment>();
    BuildContext.AddFragment<FMassMoveTargetFragment>();
    BuildContext.AddFragment<FMassDesiredMovementFragment>();
    BuildContext.AddTag<FMassCodeDrivenMovementTag>();
    if (!Steering.bDirectSteering)
    {
        BuildContext.AddFragment<FMassForceFragment>();
    }
    BuildContext.AddConstSharedFragment(Manager.GetOrCreateConstSharedFragment(Movement.GetValidated()));
    BuildContext.AddConstSharedFragment(Manager.GetOrCreateConstSharedFragment(Steering));
}

void UMassLuauFlowPresentationTrait::BuildTemplate(FMassEntityTemplateBuildContext& BuildContext, const UWorld& World) const
{
    FMassEntityManager& Manager = UE::Mass::Utils::GetEntityManagerChecked(World);
    BuildContext.AddTag<FMassLuauFlowPresentationTag>();
    BuildContext.AddFragment<FMassLuauFlowSyncedStateFragment>();
    BuildContext.AddFragment<FMassLuauFlowActionStateFragment>();
    FMassLuauFlowPresentationSettings Settings;
    Settings.ActionTable = ActionTable;
    Settings.IdleVATRowIndex = IdleVATRowIndex;
    Settings.bUseLegacyVATLayout = bUseLegacyVATLayout;
    BuildContext.AddConstSharedFragment(Manager.GetOrCreateConstSharedFragment(Settings));

    if (bEnableBubbleReplication)
    {
        const IConsoleVariable* UseProcessingQueue = IConsoleManager::Get().FindConsoleVariable(TEXT("mass.UseProcessingQueue"));
        if (UseProcessingQueue && UseProcessingQueue->GetInt() != 0)
        {
            UE_LOG(LogLuauFlow, Warning, TEXT("LuauFlow Mass Bubble replication on UE 5.8.3 requires mass.UseProcessingQueue=0 in [ConsoleVariables] of DefaultEngine.ini to avoid the UMassReplicationProcessor copied-query assertion."));
        }
        BuildContext.AddFragment<FTransformFragment>();
        UMassReplicationTrait* Trait = NewObject<UMassReplicationTrait>();
        if (const FMassReplicationParameters* Params = Replication.GetPtr())
        {
            Trait->Params = *Params;
        }
        Trait->Params.BubbleInfoClass = AMassLuauFlowClientBubbleInfo::StaticClass();
        Trait->Params.ReplicatorClass = UMassLuauFlowReplicator::StaticClass();
        // MassReplication owns the non-exported shared fragment constructor.
        Trait->BuildTemplate(BuildContext, World);
    }
}

bool ULuauFlowMassStandardSubsystem::DoesSupportWorldType(EWorldType::Type WorldType) const
{
    return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

void ULuauFlowMassStandardSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
    Super::Initialize(Collection);
    if (ULuauFlowMassSubsystem* Mass = Collection.InitializeDependency<ULuauFlowMassSubsystem>())
    {
        ensure(Mass->RegisterExecutor(FLuauFlowMassStandardMoveExecutor::GetExecutorId(),
            MakeShared<FLuauFlowMassStandardMoveExecutor>()));
    }
    if (UMassReplicationSubsystem* Replication = Collection.InitializeDependency<UMassReplicationSubsystem>())
    {
        Replication->RegisterBubbleInfoClass(AMassLuauFlowClientBubbleInfo::StaticClass());
    }
}
