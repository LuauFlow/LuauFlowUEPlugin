// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
using UnrealBuildTool;

public class LuauFlowMass : ModuleRules
{
    public LuauFlowMass(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        CppStandard = CppStandardVersion.Cpp20;
        PublicDependencyModuleNames.AddRange(new[]
        {
            "Core", "CoreUObject", "Engine", "MassEntity", "MassCommon",
            "MassSignals", "MassSpawner", "LuauFlowRuntime"
        });
        PrivateDependencyModuleNames.AddRange(new[] { "MassCore", "LuauFlowNative" });
    }
}
