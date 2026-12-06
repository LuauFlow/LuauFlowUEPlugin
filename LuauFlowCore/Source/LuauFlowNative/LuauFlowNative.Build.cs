// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
using UnrealBuildTool;

public class LuauFlowNative : ModuleRules
{
    public LuauFlowNative(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.NoPCHs;
        bUseUnity = false;
        bEnableExceptions = false;
        bUseRTTI = false;
        CppStandard = CppStandardVersion.Cpp20;

        PublicDefinitions.Add("LF_API=LUAUFLOWNATIVE_API");
        // UBT expands the module API to DLLEXPORT in DLL builds. CoreSrc
        // has no UE platform header to provide the Win64 definition.
        PrivateDefinitions.Add("DLLEXPORT=__declspec(dllexport)");
        PrivateDependencyModuleNames.AddRange(new[] { "Core", "LuauThirdParty" });
    }
}
