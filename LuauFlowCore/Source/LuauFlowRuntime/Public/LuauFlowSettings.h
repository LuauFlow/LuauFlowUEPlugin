// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#pragma once

#include "Engine/DeveloperSettings.h"
#include "LuauFlowTypes.h"
#include "LuauFlowSettings.generated.h"

UCLASS(Config = LuauFlow, DefaultConfig, meta = (DisplayName = "LuauFlow"))
class LUAUFLOWRUNTIME_API ULuauFlowSettings : public UDeveloperSettings
{
    GENERATED_BODY()

public:
    UPROPERTY(Config, EditAnywhere, Category = "Runtime")
    FLuauFlowWorldConfig WorldConfig;
};
