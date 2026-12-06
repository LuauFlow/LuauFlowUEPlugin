// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#pragma once

#include "CoreMinimal.h"
#include "Templates/Function.h"

class ULuauFlowSubsystem;

namespace LuauFlowEditor
{
LUAUFLOWEDITOR_API bool ExportTypeDefinitions(const FString& ProjectDirectory, const FString& PluginDirectory,
    TConstArrayView<ULuauFlowSubsystem*> Subsystems, FString& OutError);

class LUAUFLOWEDITOR_API IDebugServer
{
public:
    virtual ~IDebugServer() = default;
    virtual uint16 GetPort() const = 0;
    virtual void Tick() = 0;
    virtual void EndSession() = 0;
};

// Port zero selects an available loopback port. The resolver and Tick run on the GameThread.
LUAUFLOWEDITOR_API TUniquePtr<IDebugServer> StartDebugServer(uint16 Port,
    TUniqueFunction<ULuauFlowSubsystem*()> ResolveSubsystem);
}
