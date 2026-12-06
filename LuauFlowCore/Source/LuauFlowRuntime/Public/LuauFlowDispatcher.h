// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#pragma once

#include "LuauFlowUEConvert.h"
#include "luauflow/dispatcher.hpp"
#include <cstddef>
#include <string_view>

struct lua_State;
class ULuauFlowSubsystem;

namespace lf
{
class NameTable;
}

namespace LuauFlow
{
LUAUFLOWRUNTIME_API lf::ResolvedHandle ResolveHandle(const ULuauFlowSubsystem& Subsystem, uint64 EntityId);
}

class ILuauFlowBufferDispatcher : public lf::IBufferDispatcher
{
public:
    // The message and its payload are borrowed until Dispatch returns. Copy the ticket for async work.
    virtual bool Dispatch(const lf::MessageView& Message, FLuauFlowHandle ResolvedTarget,
        const FLuauFlowActionTicket* OptionalTicket) = 0;

private:
    bool Dispatch(const lf::MessageView& Message, lf::Handle ResolvedTarget,
        const lf::ActionTicket* OptionalTicket) final override
    {
        if (OptionalTicket)
        {
            const FLuauFlowActionTicket Ticket = LuauFlow::ToUE(*OptionalTicket);
            return Dispatch(Message, LuauFlow::ToUE(ResolvedTarget), &Ticket);
        }
        return Dispatch(Message, LuauFlow::ToUE(ResolvedTarget), nullptr);
    }
};

// Borrowed for a single query invocation on the game thread.
class LUAUFLOWRUNTIME_API FLuauFlowQueryContext final
{
public:
    FLuauFlowQueryContext(const FLuauFlowQueryContext&) = delete;
    FLuauFlowQueryContext& operator=(const FLuauFlowQueryContext&) = delete;

    const lf::Runtime& GetRuntime() const;
    lf::ResolvedHandle CheckHandle(lua_State* State, int Index) const;
    int GetArgCount(lua_State* State) const;
    bool GetNumber(lua_State* State, int Index, double& Out) const;
    void PushNil(lua_State* State) const;
    void PushBool(lua_State* State, bool Value) const;
    void PushNumber(lua_State* State, double Value) const;
    void PushVector(lua_State* State, float X, float Y, float Z) const;
    void PushString(lua_State* State, std::string_view Value) const;
#if WITH_DEV_AUTOMATION_TESTS
    int BreakDebugStepForTest(lua_State* State) const;
#endif
    const lf::HandleRegistry& GetHandleRegistry() const;
    const lf::NameTable& GetNameTable() const;
    uint64 GetRuntimeId() const;

private:
    friend class ULuauFlowSubsystem;
    explicit FLuauFlowQueryContext(const lf::Runtime& InRuntime) : Runtime(InRuntime) {}

    const lf::Runtime& Runtime;
};

// Luau APIs can longjmp out of a query. Keep nontrivial locals and held locks off that path.
using FLuauFlowQueryFn = int (*)(lua_State*, const FLuauFlowQueryContext&, void* UserData);

struct FLuauFlowQueryFnMeta
{
    const char* Name = nullptr;
    const char* Signature = nullptr;
    FLuauFlowQueryFn Function = nullptr;
    void* UserData = nullptr;
    bool bDeterministic = false;
};

class ILuauFlowQueryProvider
{
public:
    virtual ~ILuauFlowQueryProvider() = default;
    // Metadata is copied during registration. Keep callback code and UserData valid for the boot cycle.
    virtual const FLuauFlowQueryFnMeta* GetFunctions(std::size_t& Count) const = 0;
};
