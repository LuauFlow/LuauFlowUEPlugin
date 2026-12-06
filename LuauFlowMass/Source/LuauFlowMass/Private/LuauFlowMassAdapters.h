// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#pragma once

#include "LuauFlowMassSubsystem.h"

class FLuauFlowMassDispatcher final : public ILuauFlowBufferDispatcher
{
public:
    explicit FLuauFlowMassDispatcher(ULuauFlowMassSubsystem& InMass) : Mass(InMass) {}
    bool Dispatch(const lf::MessageView& Message, FLuauFlowHandle ResolvedTarget,
        const FLuauFlowActionTicket* OptionalTicket) override;

private:
    ULuauFlowMassSubsystem& Mass;
};

class FLuauFlowMassQueryProvider final : public ILuauFlowQueryProvider
{
public:
    explicit FLuauFlowMassQueryProvider(ULuauFlowMassSubsystem& Mass);
    const FLuauFlowQueryFnMeta* GetFunctions(std::size_t& Count) const override;

private:
    static bool ReadPosition(const ULuauFlowMassSubsystem& Mass, const lf::ResolvedHandle& Entity,
        FVector& OutPosition);
    static int Position(lua_State* State, const FLuauFlowQueryContext& Context, void* UserData);
    static int Distance(lua_State* State, const FLuauFlowQueryContext& Context, void* UserData);

    FLuauFlowQueryFnMeta Functions[2];
};
