// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#include "LuauFlowStats.h"

#include "HAL/IConsoleManager.h"

#include <atomic>

LLM_DEFINE_TAG(LuauFlow);

DEFINE_STAT(STAT_LuauFlow_Step);
DEFINE_STAT(STAT_LuauFlow_Dispatch);
DEFINE_STAT(STAT_LuauFlow_NumericEval);
DEFINE_STAT(STAT_LuauFlow_GC);

namespace
{
TAutoConsoleVariable<int32> CVarLogBuffers(TEXT("luauflow.debug.LogBuffers"), 0,
    TEXT("Outbound buffer logging: 0 off, 1 frame summaries, 2 include message IDs."));
TAutoConsoleVariable<int32> CVarVisLog(TEXT("luauflow.debug.VisLog"), 0,
    TEXT("Enable LuauFlow Visual Logger output from registered observers."));
TAutoConsoleVariable<int32> CVarStepEnabled(TEXT("luauflow.step.Enabled"), 1,
    TEXT("Allow LuauFlow logical frames to execute."));
TAutoConsoleVariable<int32> CVarGCStepKB(TEXT("luauflow.gc.StepKB"), -1,
    TEXT("Incremental GC budget in KB selected at Boot. -1 uses the world setting."));
TAutoConsoleVariable<int32> CVarWatchdogMs(TEXT("luauflow.watchdog.Ms"), -1,
    TEXT("Regular frame limit in ms at Boot. -1 inherits, 0 disables all wall-clock watchdogs."));
TAutoConsoleVariable<int32> CVarBootWatchdogMs(TEXT("luauflow.watchdog.BootMs"), -1,
    TEXT("Boot limit in ms at next Boot. -1 inherits, 0 disables this phase."));
TAutoConsoleVariable<int32> CVarHotReloadWatchdogMs(TEXT("luauflow.watchdog.HotReloadMs"), -1,
    TEXT("Hot reload preparation limit in ms at next Boot. -1 inherits, 0 disables this phase."));
TAutoConsoleVariable<int32> CVarFirstStepWatchdogMs(TEXT("luauflow.watchdog.FirstStepMs"), -1,
    TEXT("First logical frame limit in ms at next Boot. -1 inherits, 0 disables this phase."));
TAutoConsoleVariable<int32> CVarLogWatchdogTimings(TEXT("luauflow.watchdog.LogTimings"), 0,
    TEXT("Log successful LuauFlow Boot and hot reload module timings."));

std::atomic<uint32> ManualGCRequest{0};
TAutoConsoleVariable<int32> CVarManualGC(TEXT("luauflow.gc.Manual"), 0,
    TEXT("Set to a nonzero value to request full GC at the next completed step in each running world."),
    FConsoleVariableDelegate::CreateLambda([](IConsoleVariable* Variable)
    {
        if (Variable->GetInt() != 0)
        {
            ManualGCRequest.fetch_add(1, std::memory_order_relaxed);
        }
    }));
}

bool LuauFlow::RuntimeConsole::IsStepEnabled() { return CVarStepEnabled.GetValueOnGameThread() != 0; }
bool LuauFlow::RuntimeConsole::IsVisualLogEnabled() { return CVarVisLog.GetValueOnGameThread() != 0; }
int32 LuauFlow::RuntimeConsole::GetBufferLogLevel() { return CVarLogBuffers.GetValueOnGameThread(); }
int32 LuauFlow::RuntimeConsole::GetGCStepKB() { return CVarGCStepKB.GetValueOnGameThread(); }
uint32 LuauFlow::RuntimeConsole::GetManualGCRequest() { return ManualGCRequest.load(std::memory_order_relaxed); }
int32 LuauFlow::RuntimeConsole::GetWatchdogMs() { return CVarWatchdogMs.GetValueOnGameThread(); }
int32 LuauFlow::RuntimeConsole::GetBootWatchdogMs() { return CVarBootWatchdogMs.GetValueOnGameThread(); }
int32 LuauFlow::RuntimeConsole::GetHotReloadWatchdogMs() { return CVarHotReloadWatchdogMs.GetValueOnGameThread(); }
int32 LuauFlow::RuntimeConsole::GetFirstStepWatchdogMs() { return CVarFirstStepWatchdogMs.GetValueOnGameThread(); }
bool LuauFlow::RuntimeConsole::LogWatchdogTimings() { return CVarLogWatchdogTimings.GetValueOnGameThread() != 0; }
