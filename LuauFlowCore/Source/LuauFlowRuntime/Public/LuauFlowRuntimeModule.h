// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#pragma once

#include "Modules/ModuleInterface.h"
#include "Logging/LogMacros.h"

LUAUFLOWRUNTIME_API DECLARE_LOG_CATEGORY_EXTERN(LogLuauFlow, Log, All);

class FLuauFlowRuntimeModule final : public IModuleInterface
{
public:
    void StartupModule() override;
};
