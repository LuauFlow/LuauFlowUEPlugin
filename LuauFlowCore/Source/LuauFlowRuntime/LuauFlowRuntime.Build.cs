// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
using UnrealBuildTool;

public class LuauFlowRuntime : ModuleRules
{
    public LuauFlowRuntime(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        CppStandard = CppStandardVersion.Cpp20;
        PublicDependencyModuleNames.AddRange(new[] { "Core", "CoreUObject", "Engine", "LuauFlowNative" });
        // The public ULuauFlowSettings type derives from a class in this engine runtime module.
        PublicDependencyModuleNames.Add("DeveloperSettings");
        PrivateDependencyModuleNames.Add("LuauThirdParty");
    }
}
