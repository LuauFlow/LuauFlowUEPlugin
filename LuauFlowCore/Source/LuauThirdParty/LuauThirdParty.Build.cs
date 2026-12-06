// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
using System.IO;
using UnrealBuildTool;

public class LuauThirdParty : ModuleRules
{
    public LuauThirdParty(ReadOnlyTargetRules Target) : base(Target)
    {
        Type = ModuleType.External;
        if (Target.Platform != UnrealTargetPlatform.Win64 || Target.Architecture != UnrealArch.X64)
        {
            throw new BuildException("LuauThirdParty requires the Win64 x64 Luau libraries.");
        }

        string PlatformDirectory = Path.Combine(ModuleDirectory, "Win64");
        string IncludeDirectory = Path.Combine(PlatformDirectory, "include");
        if (!Directory.Exists(IncludeDirectory))
        {
            throw new BuildException($"Missing Luau headers at {IncludeDirectory}. Run LuauFlow/Tools/BuildLuau.py --output \"{PlatformDirectory}\".");
        }
        PublicSystemIncludePaths.Add(IncludeDirectory);

        string[] Libraries =
        {
            "Luau.Ast.lib",
            "Luau.Bytecode.lib",
            "Luau.CodeGen.lib",
            "Luau.Common.lib",
            "Luau.Compiler.lib",
            "Luau.VM.lib",
            "LuauFlowThirdPartyBridge.lib",
        };
        foreach (string Library in Libraries)
        {
            string LibraryPath = Path.Combine(PlatformDirectory, "lib", Library);
            if (!File.Exists(LibraryPath))
            {
                throw new BuildException($"Missing {LibraryPath}. Run LuauFlow/Tools/BuildLuau.py --output \"{PlatformDirectory}\".");
            }
            PublicAdditionalLibraries.Add(LibraryPath);
        }
    }
}
