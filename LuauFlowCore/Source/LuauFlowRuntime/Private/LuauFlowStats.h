// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#pragma once

#include "HAL/LowLevelMemTracker.h"
#include "Stats/Stats.h"

LLM_DECLARE_TAG(LuauFlow);

DECLARE_STATS_GROUP(TEXT("LuauFlow"), STATGROUP_LuauFlow, STATCAT_Advanced);
DECLARE_CYCLE_STAT_EXTERN(TEXT("Logic step"), STAT_LuauFlow_Step, STATGROUP_LuauFlow, );
DECLARE_CYCLE_STAT_EXTERN(TEXT("Outbound dispatch"), STAT_LuauFlow_Dispatch, STATGROUP_LuauFlow, );
DECLARE_CYCLE_STAT_EXTERN(TEXT("Numeric formula evaluation"), STAT_LuauFlow_NumericEval, STATGROUP_LuauFlow, );
DECLARE_FLOAT_COUNTER_STAT_EXTERN(TEXT("GC (ms)"), STAT_LuauFlow_GC, STATGROUP_LuauFlow, );

namespace LuauFlow::RuntimeConsole
{
bool IsStepEnabled();
bool IsVisualLogEnabled();
int32 GetBufferLogLevel();
int32 GetGCStepKB();
uint32 GetManualGCRequest();
int32 GetWatchdogMs();
int32 GetBootWatchdogMs();
int32 GetHotReloadWatchdogMs();
int32 GetFirstStepWatchdogMs();
bool LogWatchdogTimings();
}
