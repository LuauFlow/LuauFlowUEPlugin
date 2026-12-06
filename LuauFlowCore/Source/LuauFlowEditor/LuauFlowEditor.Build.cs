// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
using UnrealBuildTool;

public class LuauFlowEditor : ModuleRules
{
    public LuauFlowEditor(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        CppStandard = CppStandardVersion.Cpp20;
        if (Target.Type != TargetType.Editor)
        {
            throw new BuildException("LuauFlowEditor requires an Editor Target.");
        }
        PublicDependencyModuleNames.Add("Core");
        PrivateDependencyModuleNames.AddRange(new[]
        {
            "CoreUObject", "Engine", "Slate", "SlateCore",
            "DirectoryWatcher", "ToolMenus", "Projects", "UnrealEd", "LuauFlowRuntime",
            "Sockets", "Networking", "Json", "JsonUtilities"
        });
    }
}
