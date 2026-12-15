// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#include "LuauFlowMassAdapters.h"

#include "LuauFlowRuntimeModule.h"
#include "LuauFlowSubsystem.h"
#include "Mass/EntityFragments.h"
#include "MassEntityManager.h"
#include "MassExecutionContext.h"

bool FLuauFlowMassDispatcher::Dispatch(const lf::MessageView& Message, FLuauFlowHandle ResolvedTarget,
    const FLuauFlowActionTicket* OptionalTicket)
{
    check(IsInGameThread());
    // Native Runtime already filtered destroyed subjects before choosing the host dispatcher.
    FMassLogicalEntityBinding* Binding = Mass.FindBindingMutable(ResolvedTarget);
    FMassEntityManager* Manager = Mass.TryGetEntityManager();
    if (!Binding || !Manager)
    {
        return false;
    }

    FMassExecutionContext* PhaseContext = Mass.PhaseContext;
    const TSharedPtr<ILuauFlowMassIntentExecutor> Executor = Binding->CachedExecutor;
    if (!PhaseContext && Manager->IsProcessing())
    {
        UE_LOG(LogLuauFlow, Error, TEXT("LuauFlow Mass cannot dispatch outside its phase context during Mass processing"));
        return false;
    }
    if (!Executor)
    {
        return false;
    }

    const FMassEntityHandle Visual = Manager->IsEntityActive(Binding->OptionalVisualEntity)
        ? Binding->OptionalVisualEntity : FMassEntityHandle{};
    FLuauFlowMassDispatchContext Context{
        *Manager, PhaseContext ? PhaseContext->Defer() : Manager->Defer(), PhaseContext, Mass, *Mass.Flow};

    if (const auto Cancel = Message.ReadAs<lf::gen::Core::CancelAction>())
    {
        Executor->CancelAction(Context, ResolvedTarget, Visual, Cancel->Token);
        return true;
    }
    if (const auto Despawn = Message.ReadAs<lf::gen::Core::RequestDespawn>())
    {
        if (!Binding->bDespawnRequested)
        {
            Binding->bDespawnRequested = true;
            Executor->HandleRequestDespawn(Context, ResolvedTarget, Visual, Despawn->Reason);
        }
        return true;
    }
    // Runtime owns the single Failed submission for an unaccepted ticket, including a missing executor.
    return Executor->SupportsIntent(Message.MessageId) &&
        Executor->ExecuteIntent(Context, ResolvedTarget, Visual, Message, OptionalTicket);
}

FLuauFlowMassQueryProvider::FLuauFlowMassQueryProvider(ULuauFlowMassSubsystem& Mass)
    : Functions{
        {"massPosition", "(handle: number) -> vector?", &Position, &Mass, false},
        {"massDistance", "(a: number, b: number) -> number?", &Distance, &Mass, false}}
{
}

const FLuauFlowQueryFnMeta* FLuauFlowMassQueryProvider::GetFunctions(std::size_t& Count) const
{
    Count = UE_ARRAY_COUNT(Functions);
    return Functions;
}

bool FLuauFlowMassQueryProvider::ReadPosition(const ULuauFlowMassSubsystem& Mass, const lf::ResolvedHandle& Entity,
    FVector& OutPosition)
{
    const FLuauFlowHandle Handle = LuauFlow::ToUE(Entity.Handle);
    if (Mass.bInOutOfPhaseStep)
    {
        if (const FVector* Position = Mass.PositionSnapshot.Find(Handle.Raw))
        {
            OutPosition = *Position;
            return true;
        }
        return false;
    }
    if (!Mass.PhaseContext || !Mass.GetAccessRegistry().Allows(*FTransformFragment::StaticStruct(),
        EMassFragmentAccessScope::Indirect, EMassFragmentAccess::ReadOnly))
    {
        return false;
    }

    const FMassLogicalEntityBinding* Binding = Mass.FindBinding(Handle);
    const FMassEntityManager* Manager = Mass.TryGetEntityManager();
    if (Binding && Manager && Manager->IsEntityActive(Binding->OptionalVisualEntity))
    {
        // The owned query reserves indirect access for the entire processor, even across archetypes.
        if (const auto* Transform = Manager->GetFragmentDataPtr<FTransformFragment>(Binding->OptionalVisualEntity))
        {
            OutPosition = Transform->GetTransform().GetLocation();
            return true;
        }
    }
    return false;
}

int FLuauFlowMassQueryProvider::Position(lua_State* State, const FLuauFlowQueryContext& Context, void* UserData)
{
    const auto Entity = Context.CheckHandle(State, 1);
    FVector PositionValue;
    if (ReadPosition(*static_cast<const ULuauFlowMassSubsystem*>(UserData), Entity, PositionValue))
    {
        const lf::Vec3f Position = LuauFlow::FromUE(PositionValue);
        Context.PushVector(State, Position.X, Position.Y, Position.Z);
    }
    else
    {
        Context.PushNil(State);
    }
    return 1;
}

int FLuauFlowMassQueryProvider::Distance(lua_State* State, const FLuauFlowQueryContext& Context, void* UserData)
{
    const auto A = Context.CheckHandle(State, 1);
    const auto B = Context.CheckHandle(State, 2);
    const auto& Mass = *static_cast<const ULuauFlowMassSubsystem*>(UserData);
    FVector PositionA;
    FVector PositionB;
    if (ReadPosition(Mass, A, PositionA) && ReadPosition(Mass, B, PositionB))
    {
        Context.PushNumber(State, FVector::Dist(PositionA, PositionB));
    }
    else
    {
        Context.PushNil(State);
    }
    return 1;
}
