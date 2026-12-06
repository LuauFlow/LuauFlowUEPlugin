// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#include "LuauFlowRuntimeModule.h"

#include "Containers/StringConv.h"
#include "Logging/LogMacros.h"
#include "Modules/ModuleManager.h"
#include "luauflow/export.hpp"

DEFINE_LOG_CATEGORY(LogLuauFlow);

void FLuauFlowRuntimeModule::StartupModule()
{
    const char* CoreVersion = lf::GetCoreVersion();
    UE_LOG(LogLuauFlow, Log, TEXT("LuauFlow Core %s"), UTF8_TO_TCHAR(CoreVersion));
}

IMPLEMENT_MODULE(FLuauFlowRuntimeModule, LuauFlowRuntime);
