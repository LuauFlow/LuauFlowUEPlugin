// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#include "LuauFlowTypeExporter.h"

#include "Dom/JsonObject.h"
#include "HAL/FileManager.h"
#include "Interfaces/IPluginManager.h"
#include "LuauFlowEditorToolPaths.h"
#include "LuauFlowEditorTools.h"
#include "LuauFlowSubsystem.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonSerializer.h"

#if PLATFORM_WINDOWS
#include "Windows/WindowsHWrapper.h"
#else
#include <cstdio>
#endif

namespace
{
constexpr const TCHAR* DefinitionPath = TEXT("Saved/LuauFlow/luauflow.d.luau");
constexpr const TCHAR* DefinitionsSetting = TEXT("luau-lsp.types.definitionFiles");

// VS Code settings may use comments and trailing commas.
bool NormalizeJsonc(const FString& Input, FString& Output)
{
    Output.Reserve(Input.Len());
    bool bInString = false;
    int32 TrailingComma = INDEX_NONE;
    for (int32 Index = 0; Index < Input.Len(); ++Index)
    {
        const TCHAR Char = Input[Index];
        if (bInString)
        {
            Output.AppendChar(Char);
            if (Char == TEXT('\\') && Index + 1 < Input.Len())
            {
                Output.AppendChar(Input[++Index]);
            }
            else if (Char == TEXT('"'))
            {
                bInString = false;
            }
            continue;
        }
        if (Char == TEXT('/') && Index + 1 < Input.Len() && Input[Index + 1] == TEXT('/'))
        {
            while (Index + 1 < Input.Len() && Input[Index + 1] != TEXT('\n'))
            {
                ++Index;
            }
            continue;
        }
        if (Char == TEXT('/') && Index + 1 < Input.Len() && Input[Index + 1] == TEXT('*'))
        {
            Index += 2;
            while (Index + 1 < Input.Len() && (Input[Index] != TEXT('*') || Input[Index + 1] != TEXT('/')))
            {
                ++Index;
            }
            if (Index + 1 >= Input.Len())
            {
                return false;
            }
            ++Index;
            Output.AppendChar(TEXT(' '));
            continue;
        }
        if ((Char == TEXT('}') || Char == TEXT(']')) && TrailingComma != INDEX_NONE)
        {
            Output[TrailingComma] = TEXT(' ');
        }
        if (!FChar::IsWhitespace(Char))
        {
            TrailingComma = Char == TEXT(',') ? Output.Len() : INDEX_NONE;
        }
        Output.AppendChar(Char);
        bInString = Char == TEXT('"');
    }
    return !bInString;
}

bool ReadObject(const FString& Path, TSharedPtr<FJsonObject>& Out, FString& Error)
{
    if (!FPaths::FileExists(Path))
    {
        Out = MakeShared<FJsonObject>();
        return true;
    }
    FString Text, Json;
    if (FFileHelper::LoadFileToString(Text, *Path) && NormalizeJsonc(Text, Json) &&
        FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json), Out) && Out.IsValid())
    {
        return true;
    }
    Error = FString::Printf(TEXT("Could not read the JSON configuration at %s"), *Path);
    return false;
}

bool ReplaceExportFile(const FString& From, const FString& To)
{
#if PLATFORM_WINDOWS
    return ::MoveFileExW(*From, *To, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
    return std::rename(TCHAR_TO_UTF8(*From), TCHAR_TO_UTF8(*To)) == 0;
#endif
}

struct FTypeExportFile
{
    FString Path;
    FString Text;
    TArray<uint8> OriginalBytes;
    FString Staged;
    FString Backup;
};

bool CommitTypeExport(TArrayView<FTypeExportFile> Outputs, FString& Error)
{
    const FString Suffix = TEXT(".") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
    IFileManager& Files = IFileManager::Get();
    for (FTypeExportFile& Output : Outputs)
    {
        Files.MakeDirectory(*FPaths::GetPath(Output.Path), true);
        if (Files.FileExists(*Output.Path))
        {
            if (!FFileHelper::LoadFileToArray(Output.OriginalBytes, *Output.Path))
            {
                Error = FString::Printf(TEXT("Could not back up %s"), *Output.Path);
                break;
            }
            // Prepare rollback from the original bytes before publishing any output.
            Output.Backup = Output.Path + Suffix + TEXT(".bak");
            if (!FFileHelper::SaveArrayToFile(Output.OriginalBytes, *Output.Backup))
            {
                Error = FString::Printf(TEXT("Could not stage the backup of %s"), *Output.Path);
                break;
            }
        }
        Output.Staged = Output.Path + Suffix + TEXT(".tmp");
        if (!FFileHelper::SaveStringToFile(Output.Text, *Output.Staged, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
        {
            Error = FString::Printf(TEXT("Could not stage %s"), *Output.Path);
            break;
        }
    }

    int32 Published = 0;
    if (Error.IsEmpty())
    {
        for (const FTypeExportFile& Output : Outputs)
        {
            if (!ReplaceExportFile(Output.Staged, Output.Path))
            {
                Error = FString::Printf(TEXT("Could not replace %s"), *Output.Path);
                break;
            }
            ++Published;
        }
    }
    if (!Error.IsEmpty())
    {
        while (Published > 0)
        {
            FTypeExportFile& Output = Outputs[--Published];
            if (Output.Backup.IsEmpty())
            {
                if (!Files.Delete(*Output.Path))
                {
                    Error += FString::Printf(TEXT("\nCould not remove newly created %s during rollback"), *Output.Path);
                }
            }
            else if (!ReplaceExportFile(Output.Backup, Output.Path))
            {
                Error += FString::Printf(TEXT("\nCould not restore %s during rollback. Original bytes saved at %s"),
                    *Output.Path, *Output.Backup);
                Output.Backup.Reset();
            }
        }
    }
    for (const FTypeExportFile& Output : Outputs)
    {
        if (!Output.Staged.IsEmpty())
        {
            Files.Delete(*Output.Staged);
        }
        if (!Output.Backup.IsEmpty())
        {
            Files.Delete(*Output.Backup);
        }
    }
    return Error.IsEmpty();
}

FString SerializeObject(const TSharedPtr<FJsonObject>& Object)
{
    FString Text;
    const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Text);
    FJsonSerializer::Serialize(Object.ToSharedRef(), Writer);
    return Text + LINE_TERMINATOR;
}

bool IsQueryIdentifier(const FString& Name)
{
    const auto IsLetter = [](TCHAR Character)
    {
        return (Character >= TEXT('a') && Character <= TEXT('z')) ||
            (Character >= TEXT('A') && Character <= TEXT('Z')) || Character == TEXT('_');
    };
    if (Name.IsEmpty() || !IsLetter(Name[0]))
    {
        return false;
    }
    for (TCHAR Character : Name)
    {
        if (!IsLetter(Character) && (Character < TEXT('0') || Character > TEXT('9')))
        {
            return false;
        }
    }
    return true;
}

FString BuildDefinitions(const TMap<FString, FLuauFlowQueryType>& Queries)
{
    FString Source = TEXT("-- LuauFlow native bindings\n");
    const auto Types = ULuauFlowSubsystem::GetBuiltinFunctionTypes();
    const auto EmitFunctions = [&](ELuauFlowNativeTypeGroup Group)
    {
        for (const auto& Type : Types)
        {
            if (Type.Group == Group)
            {
                Source += FString::Printf(TEXT("    %s: %s%s%s,\n"), *Type.Name, Type.bOptional ? TEXT("(") : TEXT(""),
                    *Type.Signature, Type.bOptional ? TEXT(")?") : TEXT(""));
            }
        }
    };
    Source += TEXT("type LuauFlowNative = {\n");
    EmitFunctions(ELuauFlowNativeTypeGroup::Native);
    Source += TEXT("}\ntype LuauFlowDeterministic = {\n");
    EmitFunctions(ELuauFlowNativeTypeGroup::Deterministic);
    // A provider can be absent from the exported worlds. Preserve dynamic lookup
    // for those names while explicitly declared queries use their signatures.
    Source += TEXT("}\ntype LuauFlowQueries = {\n    [string]: any,\n");
    TArray<FString> Names;
    Queries.GetKeys(Names);
    Names.Sort();
    for (const FString& Name : Names)
    {
        const FLuauFlowQueryType& Query = Queries[Name];
        Source += FString::Printf(TEXT("    [\"%s\"]: %s, -- %s\n"), *Name, *Query.Signature,
            Query.bDeterministic ? TEXT("deterministic") : TEXT("host only"));
    }
    Source += TEXT(R"luau(}
type LuauFlowCore = {
    DEBUG: boolean,
    query: LuauFlowQueries,
    det: LuauFlowDeterministic?,
    actionId: ((nameId: number) -> number)?,
    entity: (id: number) -> { id: number, bb: { [string]: any } }?,
    name: (name: string) -> number,
    emitSignal: (ctx: { id: number }, name: number, param: number, other: number?) -> boolean,
    requestDespawn: (ctx: { id: number }, reason: number) -> boolean,
    now: () -> number,
    frame: () -> number,
    dt: () -> number,
    log: (ctx: { id: number }?, level: number, text: number, value: number?) -> boolean,
    assert: (condition: any, message: string?) -> any,
}
type LuauFlowBindings = {
    native: LuauFlowNative,
    query: LuauFlowQueries,
    det: LuauFlowDeterministic?,
    enabledModules: { string },
    DEBUG: boolean?,
)luau");
    EmitFunctions(ELuauFlowNativeTypeGroup::Global);
    Source += TEXT("}\ndeclare LF: LuauFlowBindings\ndeclare _G: { LF: LuauFlowBindings, [string]: any }\n");
    return Source;
}

void MergeDefinitionSetting(FJsonObject& Settings)
{
    const TArray<TSharedPtr<FJsonValue>>* ExistingList = nullptr;
    if (Settings.TryGetArrayField(DefinitionsSetting, ExistingList))
    {
        TArray<TSharedPtr<FJsonValue>> Files = *ExistingList;
        if (!Files.ContainsByPredicate([](const TSharedPtr<FJsonValue>& Value)
            { return Value && Value->Type == EJson::String && Value->AsString() == DefinitionPath; }))
        {
            Files.Add(MakeShared<FJsonValueString>(DefinitionPath));
            Settings.SetArrayField(DefinitionsSetting, MoveTemp(Files));
        }
        return;
    }
    const TSharedPtr<FJsonObject>* Existing = nullptr;
    TSharedPtr<FJsonObject> Files = Settings.TryGetObjectField(DefinitionsSetting, Existing)
        ? *Existing : MakeShared<FJsonObject>();
    for (const auto& Entry : Files->Values)
    {
        if (Entry.Value->Type == EJson::String && Entry.Value->AsString() == DefinitionPath)
        {
            return;
        }
    }
    FString Key = TEXT("@luauflow");
    for (int32 Suffix = 2; Files->HasField(Key); ++Suffix)
    {
        Key = FString::Printf(TEXT("@luauflow-%d"), Suffix);
    }
    Files->SetStringField(Key, DefinitionPath);
    Settings.SetObjectField(DefinitionsSetting, Files);
}
}

bool FLuauFlowTypeExporter::Export(const FString& ProjectDirectory, const FString& PluginDirectory,
    TConstArrayView<ULuauFlowSubsystem*> Subsystems, FString& OutError)
{
    check(IsInGameThread());
    OutError.Reset();
    const FString Project = FPaths::ConvertRelativePathToFull(ProjectDirectory) / TEXT("");
    const bool bCurrentProject = FPaths::IsSamePath(Project, FPaths::ProjectDir());
    const FLuauFlowEditorToolPaths Tools = FLuauFlowEditorToolPaths::Resolve(PluginDirectory, Project);
    TMap<FString, FString> Roots{
        {TEXT("game"), Project / TEXT("Scripts")},
        {TEXT("luauflow"), Tools.CoreScriptsDir / TEXT("LuauFlow")},
        {TEXT("luauflow-gen"), Tools.CoreScriptsDir / TEXT("Generated")}
    };
    const TPair<const TCHAR*, const TCHAR*> PluginAliases[] = {
        {TEXT("LuauFlowActor"), TEXT("luauflow-actor")}, {TEXT("LuauFlowMass"), TEXT("luauflow-mass")},
        {TEXT("LuauFlowActorGAS"), TEXT("luauflow-actor-gas")}
    };
    for (const auto& Entry : PluginAliases)
    {
        if (IPluginManager::Get().FindEnabledPlugin(Entry.Key))
        {
            const FString Scripts = Project / TEXT("Plugins") / Entry.Key / TEXT("Scripts");
            if (FPaths::DirectoryExists(Scripts))
            {
                Roots.Add(Entry.Value, Scripts);
            }
        }
    }
    TMap<FString, FLuauFlowQueryType> Queries;
    for (const ULuauFlowSubsystem* Subsystem : Subsystems)
    {
        TArray<FLuauFlowQueryType> Registered;
        Subsystem->GetRegisteredQueryTypes(Registered);
        if (bCurrentProject)
        {
            for (const auto& Entry : Subsystem->GetScriptRoots())
            {
                if (Entry.Key != TEXT("luauflow") && Entry.Key != TEXT("luauflow-gen"))
                {
                    Roots.Add(Entry.Key, Entry.Value);
                }
            }
        }
        for (const auto& Query : Registered)
        {
            if (!IsQueryIdentifier(Query.Name) || !Query.Signature.StartsWith(TEXT("(")) ||
                Query.Signature.Contains(TEXT("\n")) || Query.Signature.Contains(TEXT("\r")))
            {
                OutError = FString::Printf(TEXT("Invalid Luau query type metadata for '%s'"), *Query.Name);
                return false;
            }
            if (const auto* Existing = Queries.Find(Query.Name); Existing &&
                (Existing->Signature != Query.Signature || Existing->bDeterministic != Query.bDeterministic))
            {
                OutError = FString::Printf(TEXT("PIE worlds registered conflicting query metadata for '%s'"), *Query.Name);
                return false;
            }
            Queries.Add(Query.Name, Query);
        }
    }

    const FString ConfigPath = Project / TEXT(".luaurc");
    const FString SettingsPath = Project / TEXT(".vscode/settings.json");
    TSharedPtr<FJsonObject> Config, Settings;
    if (!ReadObject(ConfigPath, Config, OutError) || !ReadObject(SettingsPath, Settings, OutError))
    {
        return false;
    }
    if (!Config->HasField(TEXT("languageMode")))
    {
        Config->SetStringField(TEXT("languageMode"), TEXT("strict"));
    }
    const TSharedPtr<FJsonObject>* ExistingAliases = nullptr;
    TSharedPtr<FJsonObject> Aliases = Config->TryGetObjectField(TEXT("aliases"), ExistingAliases)
        ? *ExistingAliases : MakeShared<FJsonObject>();
    const FString RelativeBase = Project / TEXT(".luaurc");
    for (const auto& Root : Roots)
    {
        FString Existing;
        const bool bCoreAlias = Root.Key == TEXT("luauflow") || Root.Key == TEXT("luauflow-gen");
        if (Aliases->TryGetStringField(Root.Key, Existing) && !Existing.IsEmpty())
        {
            FString Full = FPaths::ConvertRelativePathToFull(Project, Existing);
            FPaths::NormalizeDirectoryName(Full);
            FPaths::CollapseRelativeDirectories(Full);
            const auto ScriptFolder = Root.Key == TEXT("luauflow") ? TEXT("LuauFlow") : TEXT("Generated");
            const bool bManaged = bCoreAlias && (Full.EndsWith(FString(TEXT("/LuauFlow/Scripts/")) + ScriptFolder) ||
                Full.EndsWith(FString(TEXT("/LuauFlowCore/Scripts/")) + ScriptFolder));
            if (!bManaged && FPaths::DirectoryExists(Full))
            {
                continue;
            }
        }
        FString Relative = Root.Value;
        FPaths::MakePathRelativeTo(Relative, *RelativeBase);
        FPaths::NormalizeDirectoryName(Relative);
        Aliases->SetStringField(Root.Key, Relative);
    }
    Config->SetObjectField(TEXT("aliases"), Aliases);
    MergeDefinitionSetting(*Settings);
    FTypeExportFile Outputs[] = {
        {Project / DefinitionPath, BuildDefinitions(Queries), {}, {}, {}},
        {ConfigPath, SerializeObject(Config), {}, {}, {}},
        {SettingsPath, SerializeObject(Settings), {}, {}, {}},
    };
    return CommitTypeExport(Outputs, OutError);
}

bool LuauFlowEditor::ExportTypeDefinitions(const FString& ProjectDirectory, const FString& PluginDirectory,
    TConstArrayView<ULuauFlowSubsystem*> Subsystems, FString& OutError)
{
    return FLuauFlowTypeExporter::Export(ProjectDirectory, PluginDirectory, Subsystems, OutError);
}
