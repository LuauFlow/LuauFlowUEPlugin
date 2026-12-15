// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#include "LuauFlowSubsystem.h"

#include "HAL/FileManager.h"
#include "HAL/PlatformProperties.h"
#include "LuauFlowStats.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Serialization/Archive.h"

bool FLuauFlowRuntimeBootContext::RegisterScriptRoot(const FString& Alias, const FString& Directory)
{
    return Subsystem.Runtime && Subsystem.RegisterScriptRoot(Alias, Directory);
}

bool ULuauFlowSubsystem::RegisterScriptRoot(const FString& Alias, const FString& Directory)
{
    if (Directory.IsEmpty())
    {
        return false;
    }

    FString FullDirectory = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir(), Directory);
    FPaths::NormalizeDirectoryName(FullDirectory);
    FPaths::CollapseRelativeDirectories(FullDirectory);
    const FTCHARToUTF8 Utf8Alias(*Alias, Alias.Len());
    const FTCHARToUTF8 Utf8Directory(*FullDirectory, FullDirectory.Len());
    if (!Runtime->RegisterScriptRoot({Utf8Alias.Get(), static_cast<std::size_t>(Utf8Alias.Length())},
        {Utf8Directory.Get(), static_cast<std::size_t>(Utf8Directory.Length())}))
    {
        return false;
    }

    FString Key = Alias;
    Key.RemoveFromStart(TEXT("@"), ESearchCase::CaseSensitive);
    VfsRoots.Add(MoveTemp(Key), FullDirectory);
    return true;
}

bool ULuauFlowSubsystem::ConfigureVfs(FString& OutError)
{
    BytecodeDirectory.Reset();
    const bool bCooked = FPlatformProperties::RequiresCookedData();
    if (bCooked || WorldConfig.bBytecodeOnly || FParse::Param(FCommandLine::Get(), TEXT("LuauFlowBytecodeOnly")))
    {
        BytecodeDirectory = FPaths::ConvertRelativePathToFull(FPaths::ProjectContentDir()) / TEXT("LuauFlowBytecode");
#if WITH_EDITOR
        if (!bCooked && !WorldConfig.EditorBytecodeDirectory.IsEmpty())
        {
            BytecodeDirectory = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir(), WorldConfig.EditorBytecodeDirectory);
        }
#endif
        const FString DeterministicManifest = BytecodeDirectory / TEXT("deterministic_verified.manifest");
        if (IsDeterministicExecution() && !IFileManager::Get().FileExists(*DeterministicManifest) &&
            !IFileManager::Get().FileExists(*(BytecodeDirectory / TEXT("det_verified.manifest"))))
        {
            OutError = FString::Printf(TEXT("Deterministic bytecode-only boot requires %s"), *DeterministicManifest);
            return false;
        }
    }

    const FString PluginScripts = FPaths::ConvertRelativePathToFull(FPaths::ProjectPluginsDir()) / TEXT("LuauFlowCore/Scripts");
    TMap<FString, FString> Roots;
    Roots.Add(TEXT("luauflow"), PluginScripts / TEXT("LuauFlow"));
    Roots.Add(TEXT("luauflow-gen"), PluginScripts / TEXT("Generated"));
    Roots.Add(TEXT("game"), FPaths::ConvertRelativePathToFull(FPaths::ProjectDir()) / TEXT("Scripts"));
    if (!BytecodeDirectory.IsEmpty())
    {
        // Plugin source directories can be absent in a cooked project. Register the
        // reserved aliases so the staged files can resolve independently of loose sources.
        for (const TCHAR* Alias : {TEXT("luauflow-actor"), TEXT("luauflow-mass"), TEXT("luauflow-actor-gas")})
        {
            Roots.Add(Alias, BytecodeDirectory / Alias);
        }
    }

    TSet<FString> ConfiguredAliases;
    for (const TPair<FString, FString>& Entry : WorldConfig.ScriptRoots)
    {
        FString Alias = Entry.Key;
        Alias.RemoveFromStart(TEXT("@"), ESearchCase::CaseSensitive);
        if (ConfiguredAliases.Contains(Alias) || Entry.Value.IsEmpty() || Alias.StartsWith(TEXT("@")))
        {
            OutError = FString::Printf(TEXT("Duplicate script alias or empty root for '%s'"), *Entry.Key);
            return false;
        }
        ConfiguredAliases.Add(Alias);
        Roots.Add(Alias, Entry.Value);
    }

    for (const TPair<FString, FString>& Root : Roots)
    {
        if (!RegisterScriptRoot(Root.Key, Root.Value))
        {
            OutError = FString::Printf(TEXT("Invalid script root '@%s'"), *Root.Key);
            return false;
        }
    }
    return true;
}

lf::ScriptReadResult ULuauFlowSubsystem::ReadScript(void* Context, const char* VirtualPath, std::uint8_t** OutData,
    std::size_t* OutSize, bool* bOutBytecode, lf::VfsFreeFn* OutFree)
{
    auto& Subsystem = *static_cast<ULuauFlowSubsystem*>(Context);
    const bool bBytecodeOnly = !Subsystem.BytecodeDirectory.IsEmpty();
    const FString Request = UTF8_TO_TCHAR(VirtualPath);
    const bool bBytecode = Request.EndsWith(TEXT(".luauc"), ESearchCase::CaseSensitive);
    const bool bManifest = Request.Equals(TEXT("@luauflow-gen/det_verified.manifest"), ESearchCase::CaseSensitive) ||
        Request.Equals(TEXT("@luauflow-gen/deterministic_verified.manifest"), ESearchCase::CaseSensitive) ||
        Request.Equals(TEXT("@luauflow-gen/numeric_verified.manifest"), ESearchCase::CaseSensitive);
    // The core probes bytecode first. Loose-source builds load the current .luau files.
    const bool bLegacy = Subsystem.ScriptLoad == lf::ScriptLoadPolicy::Legacy;
    if ((bBytecodeOnly && !bBytecode && !bManifest) ||
        (!bBytecodeOnly && bLegacy && (bBytecode || bManifest)))
    {
        return lf::ScriptReadResult::Missing;
    }

    // The core supplies a canonical, registered @alias path with relative segments resolved.
    int32 Slash = INDEX_NONE;
    if (!Request.FindChar(TEXT('/'), Slash) || Slash < 2)
    {
        return lf::ScriptReadResult::Error;
    }
    const FString Alias = Request.Mid(1, Slash - 1);
    const FString* Root = Subsystem.VfsRoots.Find(Alias);
    if (!Root)
    {
        return lf::ScriptReadResult::Error;
    }

    const FString RelativePath = Request.Mid(Slash + 1);
    const FString Path = bManifest && bBytecodeOnly ? Subsystem.BytecodeDirectory / RelativePath :
        bBytecodeOnly ? Subsystem.BytecodeDirectory / Alias / RelativePath : *Root / RelativePath;

    LLM_SCOPE_BYTAG(LuauFlow);
    TUniquePtr<FArchive> File(IFileManager::Get().CreateFileReader(*Path));
    if (!File)
    {
        return IFileManager::Get().FileExists(*Path) ? lf::ScriptReadResult::Error : lf::ScriptReadResult::Missing;
    }
    const int64 Size = File->TotalSize();
    if (Size < 0 || static_cast<uint64>(Size) > MAX_uint32 ||
        (Subsystem.ModuleSizeLimit && static_cast<uint64>(Size) > Subsystem.ModuleSizeLimit))
    {
        return lf::ScriptReadResult::Error;
    }
    uint8* Data = static_cast<uint8*>(FMemory::Malloc(static_cast<SIZE_T>(FMath::Max<int64>(Size, 1))));
    if (!Data)
    {
        return lf::ScriptReadResult::Error;
    }
    File->Serialize(Data, Size);
    if (File->IsError())
    {
        FreeScript(nullptr, Data);
        return lf::ScriptReadResult::Error;
    }
    *OutData = Data;
    *OutSize = static_cast<std::size_t>(Size);
    *bOutBytecode = bBytecode;
    *OutFree = &FreeScript;
    return lf::ScriptReadResult::Found;
}

void ULuauFlowSubsystem::FreeScript(void*, std::uint8_t* Data)
{
    FMemory::Free(Data);
}
