// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#pragma once

#include "Containers/UnrealString.h"

struct LUAUFLOWEDITOR_API FLuauFlowEditorToolPaths
{
    static FLuauFlowEditorToolPaths Resolve(const FString& PluginDir, const FString& ProjectDir);
    FString BuildBufferGeneratorArguments(const FString& ProjectDir, bool bCheck) const;

    FString BufferGenerator;
    FString CoreProtocolsDir;
    FString CoreScriptsDir;
    FString SyncScript;

private:
    bool bBundled = false;
};
