// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#pragma once

#include "CoreMinimal.h"

class ULuauFlowSubsystem;

class FLuauFlowTypeExporter
{
public:
    static bool Export(const FString& ProjectDirectory, const FString& PluginDirectory,
        TConstArrayView<ULuauFlowSubsystem*> Subsystems, FString& OutError);
};
