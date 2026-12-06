// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
using UnrealBuildTool;

public class LuauFlowMassActorBridge : ModuleRules
{
    public LuauFlowMassActorBridge(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        CppStandard = CppStandardVersion.Cpp20;
        PublicDependencyModuleNames.AddRange(new[] { "Core", "CoreUObject", "Engine", "LuauFlowRuntime" });
        PrivateDependencyModuleNames.AddRange(new[]
        {
            "MassActors", "MassRepresentation", "LuauFlowMass", "MassCore", "MassEntity", "LuauFlowNative"
        });
    }
}
