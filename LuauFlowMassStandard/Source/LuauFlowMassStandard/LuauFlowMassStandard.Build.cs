// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
using UnrealBuildTool;

public class LuauFlowMassStandard : ModuleRules
{
    public LuauFlowMassStandard(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        CppStandard = CppStandardVersion.Cpp20;
        PublicDependencyModuleNames.AddRange(new[]
        {
            "Core", "CoreUObject", "Engine", "MassCore", "MassEntity", "MassMovement",
            "MassReplication", "MassSpawner", "LuauFlowMass", "LuauFlowRuntime"
        });
        PrivateDependencyModuleNames.AddRange(new[]
        {
            "LuauFlowNative", "MassCommon", "MassLOD", "MassNavigation", "MassRepresentation", "NetCore"
        });
    }
}
