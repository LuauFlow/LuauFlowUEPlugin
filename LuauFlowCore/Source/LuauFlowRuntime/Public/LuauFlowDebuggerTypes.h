// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#pragma once

#include "CoreMinimal.h"

enum class ELuauFlowDebugResume : uint8 { Continue, StepOver, StepInto, StepOut };
enum class ELuauFlowDebugStop : uint8 { Breakpoint, Step, Pause };

struct FLuauFlowDebugBreakpoint
{
    int32 Line = 0;
    FString Condition;
    int32 ResolvedLine = 0;
    bool bAccepted = false;
};

struct FLuauFlowDebugFrame
{
    int32 Id = 0;
    FString Source;
    FString Name;
    int32 Line = 0;
};

struct FLuauFlowDebugVariable
{
    FString Name;
    FString Value;
    FString Type;
    int32 TableId = 0;
};
