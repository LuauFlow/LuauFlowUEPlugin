// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#include "LuauFlowEditorToolPaths.h"

#include "Misc/Paths.h"

FLuauFlowEditorToolPaths FLuauFlowEditorToolPaths::Resolve(const FString& PluginDir, const FString& ProjectDir)
{
    const FString Plugin = FPaths::ConvertRelativePathToFull(PluginDir);
    FLuauFlowEditorToolPaths Paths;
    Paths.CoreScriptsDir = Plugin / TEXT("Scripts");
    const FString BundledGenerator = Plugin / TEXT("Tools/LuauFlowBufferGen.py");
    if (FPaths::FileExists(BundledGenerator))
    {
        Paths.BufferGenerator = BundledGenerator;
        Paths.CoreProtocolsDir = Plugin / TEXT("Protocols");
        Paths.bBundled = true;
        return Paths;
    }

    // The checkout keeps the UE project under RepoRoot/LuauFlowWorkspace/LuauFlowUE.
    FString Workspace = FPaths::ConvertRelativePathToFull(ProjectDir);
    FPaths::NormalizeDirectoryName(Workspace);
    const FString Repo = FPaths::GetPath(FPaths::GetPath(Workspace));
    if (FPaths::IsSamePath(Workspace, Repo / TEXT("LuauFlowWorkspace/LuauFlowUE")))
    {
        const FString Core = Repo / TEXT("LuauFlow");
        const FString Generator = Core / TEXT("Tools/LuauFlowBufferGen.py");
        const FString Sync = Core / TEXT("Tools/SyncToUE.py");
        if (FPaths::FileExists(Generator))
        {
            Paths.BufferGenerator = Generator;
            Paths.CoreProtocolsDir = Core / TEXT("Protocols");
            Paths.CoreScriptsDir = Core / TEXT("Scripts");
            if (FPaths::FileExists(Sync))
            {
                Paths.SyncScript = Sync;
            }
        }
    }
    return Paths;
}

FString FLuauFlowEditorToolPaths::BuildBufferGeneratorArguments(const FString& ProjectDir, bool bCheck) const
{
    FString Arguments = FString::Printf(TEXT("\"%s\" --scan \"%s\" --scan \"%s\""),
        *BufferGenerator, *CoreProtocolsDir, *ProjectDir);
    if (bBundled)
    {
        Arguments += TEXT(" --targets cpp,luau");
    }
    if (bCheck)
    {
        Arguments += TEXT(" --check");
    }
    return Arguments;
}
