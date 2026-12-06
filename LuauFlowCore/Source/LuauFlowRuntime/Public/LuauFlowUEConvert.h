// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#pragma once

#include "LuauFlowPresentationTypes.h"
#include "luauflow/presentation.hpp"

namespace LuauFlow
{
inline FLuauFlowHandle ToUE(lf::Handle Handle)
{
    FLuauFlowHandle Result;
    Result.Raw = Handle.Raw;
    return Result;
}

inline lf::Handle FromUE(FLuauFlowHandle Handle)
{
    return {Handle.Raw};
}

inline FLuauFlowActionTicket ToUE(const lf::ActionTicket& Ticket)
{
    return {Ticket.RuntimeId, ToUE(Ticket.Handle), Ticket.Token, Ticket.StartEpoch};
}

inline lf::ActionTicket FromUE(const FLuauFlowActionTicket& Ticket)
{
    return {Ticket.GetRuntimeId(), FromUE(Ticket.GetHandle()), Ticket.GetToken(), Ticket.GetStartEpoch()};
}

inline FVector ToUE(const lf::Vec3f& Vector)
{
    return FVector(Vector.X, Vector.Y, Vector.Z);
}

inline FVector3f ToUEVector3f(const lf::Vec3f& Vector)
{
    return FVector3f(Vector.X, Vector.Y, Vector.Z);
}

inline lf::Vec3f FromUE(const FVector3f& Vector)
{
    return {Vector.X, Vector.Y, Vector.Z};
}

inline lf::Vec3f FromUE(const FVector& Vector)
{
    return {static_cast<float>(Vector.X), static_cast<float>(Vector.Y), static_cast<float>(Vector.Z)};
}

inline FLuauFlowSyncedState ToUE(const lf::SyncedState& State)
{
    FLuauFlowSyncedState Result;
    Result.StateFlags = State.StateFlags;
    Result.Stance = State.Stance;
    Result.ActionId = State.ActionId;
    Result.ActionCounter = State.ActionCounter;
    Result.Reserved = State.Reserved;
    Result.LookAt = ToUE(State.LookAt);
    return Result;
}

inline lf::SyncedState FromUE(const FLuauFlowSyncedState& State)
{
    return {State.StateFlags, State.Stance, State.ActionId, State.ActionCounter, State.Reserved, FromUE(State.LookAt)};
}
}
