// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#include "LuauFlowEditorToolPaths.h"
#include "LuauFlowEditorTools.h"
#include "LuauFlowEditorVisLog.h"

#include "Containers/StringView.h"
#include "Containers/Ticker.h"
#include "DirectoryWatcherModule.h"
#include "Editor.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Framework/Application/SlateApplication.h"
#include "Framework/Notifications/NotificationManager.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformProcess.h"
#include "IDirectoryWatcher.h"
#include "Interfaces/IPluginManager.h"
#include "LuauFlowSubsystem.h"
#include "Misc/App.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "ToolMenus.h"
#include "Widgets/Notifications/SNotificationList.h"

#define LOCTEXT_NAMESPACE "LuauFlowEditor"

DEFINE_LOG_CATEGORY_STATIC(LogLuauFlowEditor, Log, All);

namespace
{
const FName EditorOwner(TEXT("LuauFlowEditor"));
const FName ToolsMenu(TEXT("LevelEditor.MainMenu.Tools"));
const FName LuauFlowMenu(TEXT("LevelEditor.MainMenu.Tools.LuauFlow"));
TAutoConsoleVariable<int32> DapEnable(TEXT("luauflow.dap.Enable"), 0, TEXT("Enable the localhost LuauFlow DAP listener."));
TAutoConsoleVariable<int32> DapPort(TEXT("luauflow.dap.Port"), 4711, TEXT("TCP loopback port for LuauFlow DAP."));

TAutoConsoleVariable<FString> SelectedRuntime(TEXT("luauflow.RuntimeKey"), TEXT("0"), TEXT("Logical runtime key for PIE reload, types and DAP."));
TAutoConsoleVariable<int32> SelectedPIE(TEXT("luauflow.PIEInstance"), -1, TEXT("PIE instance for LuauFlow tools (-1 selects all eligible worlds)."));

ULuauFlowSubsystem* SelectedSubsystem(const FWorldContext& Context)
{
    const int32 PIE = SelectedPIE.GetValueOnGameThread();
    if (PIE != -1 && Context.PIEInstance != PIE) return nullptr;
    const FString Value = SelectedRuntime.GetValueOnGameThread();
    uint64 Key = 0;
    if (Value.IsEmpty()) return nullptr;
    for (TCHAR Digit : Value)
    {
        if (Digit < '0' || Digit > '9') return nullptr;
        Key = Key * 10 + (Digit - '0');
        if (Key > MAX_uint32) return nullptr;
    }
    return ULuauFlowSubsystem::Find(Context.World(), static_cast<uint32>(Key));
}

enum class ETool { Generate, Sync, Validate, Analyze };

FString Quote(const FString& Path)
{
    return FString::Printf(TEXT("\"%s\""), *Path);
}

FString FindOnPath(const TCHAR* Executable)
{
    TArray<FString> Directories;
    FPlatformMisc::GetEnvironmentVariable(TEXT("PATH")).ParseIntoArray(Directories, TEXT(";"));
    for (FString& Directory : Directories)
    {
        Directory.TrimQuotesInline();
        FPaths::NormalizeDirectoryName(Directory);
        const FString Candidate = Directory / Executable;
        if (!Directory.EndsWith(TEXT("/WindowsApps")) && !FPaths::IsRelative(Candidate) &&
            FPaths::FileExists(Candidate))
        {
            return Candidate;
        }
    }
    return {};
}

FString FindPython(FString& Arguments)
{
    FString Python = FindOnPath(TEXT("python.exe"));
    if (!Python.IsEmpty())
    {
        return Python;
    }
    const FString LocalAppData = FPlatformMisc::GetEnvironmentVariable(TEXT("LOCALAPPDATA"));
    const FString ProgramFiles = FPlatformMisc::GetEnvironmentVariable(TEXT("ProgramFiles"));
    for (const FString& Candidate : {LocalAppData / TEXT("Programs/Python/Python313/python.exe"),
        ProgramFiles / TEXT("Python313/python.exe")})
    {
        if (!FPaths::IsRelative(Candidate) && FPaths::FileExists(Candidate))
        {
            return Candidate;
        }
    }
    Python = FindOnPath(TEXT("py.exe"));
    if (!Python.IsEmpty())
    {
        Arguments = TEXT("-3 ");
    }
    return Python;
}

void Notify(const FText& Text, SNotificationItem::ECompletionState State)
{
    if (FSlateApplication::IsInitialized() && !FApp::IsUnattended())
    {
        FNotificationInfo Info(Text);
        Info.ExpireDuration = 6.0f;
        if (const TSharedPtr<SNotificationItem> Item = FSlateNotificationManager::Get().AddNotification(Info))
        {
            Item->SetCompletionState(State);
        }
    }
}
}

class FLuauFlowEditorModule final : public IModuleInterface
{
public:
    void StartupModule() override
    {
        ProjectDir = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir());
        FPaths::NormalizeDirectoryName(ProjectDir);
        if (const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("LuauFlowCore")))
        {
            PluginDir = FPaths::ConvertRelativePathToFull(Plugin->GetBaseDir());
            FPaths::NormalizeDirectoryName(PluginDir);
        }

        // PostEngineInit can extend registered menus directly, including in headless editor tests.
        RegisterMenus();
        ReloadCommand = IConsoleManager::Get().RegisterConsoleCommand(TEXT("luauflow.reload"),
            TEXT("Reload loaded project scripts, or supply one or more @alias/path modules."),
            FConsoleCommandWithWorldAndArgsDelegate::CreateRaw(this, &FLuauFlowEditorModule::ManualReload));
        bWatchFiles = !IsRunningCommandlet() && !FApp::IsUnattended();
        if (bWatchFiles)
        {
            StartWatching();
        }
        Ticker = FTSTicker::GetCoreTicker().AddTicker(
            FTickerDelegate::CreateRaw(this, &FLuauFlowEditorModule::Tick), 0.05f);
        EndPIE = FEditorDelegates::EndPIE.AddRaw(this, &FLuauFlowEditorModule::OnEndPIE);
#if ENABLE_VISUAL_LOG && !UE_BUILD_SHIPPING
        VisLog.Start();
#endif
    }

    void ShutdownModule() override
    {
        FEditorDelegates::EndPIE.Remove(EndPIE);
        DebugServer.Reset();
#if ENABLE_VISUAL_LOG && !UE_BUILD_SHIPPING
        VisLog.Stop();
#endif
        if (Ticker.IsValid())
        {
            FTSTicker::RemoveTicker(Ticker);
        }
        CloseToolHandles(true);
        if (ReloadCommand)
        {
            IConsoleManager::Get().UnregisterConsoleObject(ReloadCommand);
        }
        for (const auto& Observed : ObservedReloads)
        {
            if (ULuauFlowSubsystem* Subsystem = Observed.Get())
            {
                Subsystem->OnHotReloadCompleteDelegate.RemoveAll(this);
            }
        }
        UToolMenus::UnregisterOwner(EditorOwner);

        if (FDirectoryWatcherModule* Module = FModuleManager::GetModulePtr<FDirectoryWatcherModule>(TEXT("DirectoryWatcher")))
        {
            if (IDirectoryWatcher* Watcher = Module->Get())
            {
                for (const auto& Watch : Watches)
                {
                    Watcher->UnregisterDirectoryChangedCallback_Handle(Watch.Key, Watch.Value);
                }
                for (const auto& Watch : ScriptWatches)
                {
                    Watcher->UnregisterDirectoryChangedCallback_Handle(Watch.Key, Watch.Value);
                }
            }
        }
        Watches.Reset();
    }

private:
    FLuauFlowEditorToolPaths ResolvePaths() const
    {
        return FLuauFlowEditorToolPaths::Resolve(PluginDir, ProjectDir);
    }

    void RegisterMenus()
    {
        FToolMenuOwnerScoped Owner(EditorOwner);
        UToolMenus* Menus = UToolMenus::Get();
        UToolMenu* Tools = Menus->ExtendMenu(ToolsMenu);
        UToolMenu* Submenu = Tools->AddSubMenu(EditorOwner, TEXT("LuauFlow"), TEXT("LuauFlow"),
            LOCTEXT("MenuLabel", "LuauFlow"));
        FToolMenuSection& Section = Submenu->FindOrAddSection(TEXT("Tools"));
        Section.AddMenuEntry(TEXT("HotReloadScripts"), LOCTEXT("HotReload", "Hot Reload Scripts"),
            LOCTEXT("HotReloadTooltip", "Reload project scripts in the running PIE world."), FSlateIcon(),
            FUIAction(FExecuteAction::CreateLambda([this]() { ManualReload({}, nullptr); })));
        AddTool(Section, TEXT("GenerateBufferProtocols"), LOCTEXT("Generate", "Generate Buffer Protocols"),
            LOCTEXT("GenerateTooltip", "Generate protocol files from the Buffer schemas."), ETool::Generate);
        if (!ResolvePaths().SyncScript.IsEmpty())
        {
            AddTool(Section, TEXT("SyncNativeCore"), LOCTEXT("Sync", "Sync Native Core to UE"),
                LOCTEXT("SyncTooltip", "Refresh the native core and built-in scripts from this repository."), ETool::Sync);
        }
        AddTool(Section, TEXT("ValidateProtocols"), LOCTEXT("Validate", "Validate Protocols (--check)"),
            LOCTEXT("ValidateTooltip", "Check the generated protocol files against their schemas."), ETool::Validate);
        AddTool(Section, TEXT("RunLuauStaticTypeCheck"), LOCTEXT("Analyze", "Run Luau Static Type Check"),
            LOCTEXT("AnalyzeTooltip", "Run luau-lsp analyze with the project's Luau configuration."), ETool::Analyze);
        Section.AddMenuEntry(TEXT("ExportLuauTypeDefinitions"), LOCTEXT("ExportTypes", "Export Luau Type Definitions"),
            LOCTEXT("ExportTypesTooltip", "Export native types and the queries registered by active PIE worlds."), FSlateIcon(),
            FUIAction(FExecuteAction::CreateRaw(this, &FLuauFlowEditorModule::ExportTypes)));
        Section.AddMenuEntry(TEXT("EnableDap"), LOCTEXT("EnableDap", "Enable DAP Debugger"),
            LOCTEXT("EnableDapTooltip", "Listen for VS Code on the configured localhost port."), FSlateIcon(),
            FUIAction(FExecuteAction::CreateLambda([]()
            {
                DapEnable.AsVariable()->Set(DapEnable.GetValueOnGameThread() ? 0 : 1, ECVF_SetByConsole);
            }), FCanExecuteAction(), FIsActionChecked::CreateLambda([]() { return DapEnable.GetValueOnGameThread() != 0; })),
            EUserInterfaceActionType::ToggleButton);

        UToolMenu* Toolbar = Menus->ExtendMenu(TEXT("LevelEditor.LevelEditorToolBar.User"));
        Toolbar->FindOrAddSection(TEXT("LuauFlow")).AddEntry(FToolMenuEntry::InitComboButton(
            TEXT("LuauFlow"), FToolUIActionChoice(), FOnGetContent::CreateLambda([]()
            {
                return UToolMenus::Get()->GenerateWidget(LuauFlowMenu, FToolMenuContext());
            }), LOCTEXT("MenuLabel", "LuauFlow"), LOCTEXT("ToolbarTooltip", "Open LuauFlow tools.")));
    }

    void AddTool(FToolMenuSection& Section, FName Name, const FText& Label, const FText& Tooltip, ETool Tool)
    {
        Section.AddMenuEntry(Name, Label, Tooltip, FSlateIcon(), FUIAction(
            FExecuteAction::CreateRaw(this, &FLuauFlowEditorModule::RunTool, Tool, Label),
            FCanExecuteAction::CreateLambda([this]() { return !Process.IsValid(); })));
    }

    void RunTool(ETool Tool, FText Label)
    {
        if (Process.IsValid())
        {
            return;
        }

        const FLuauFlowEditorToolPaths Paths = ResolvePaths();
        FString Arguments;
        FString Program;
        if (Tool == ETool::Analyze)
        {
            Program = FindOnPath(TEXT("luau-lsp.exe"));
            if (Program.IsEmpty())
            {
                ReportFailure(LOCTEXT("LspMissing", "luau-lsp.exe was not found on PATH."));
                return;
            }
            const FString ProjectScripts = ProjectDir / TEXT("Scripts");
            Arguments = TEXT("analyze --platform=standard");
            const FString Definitions = ProjectDir / TEXT("Saved/LuauFlow/luauflow.d.luau");
            if (FPaths::FileExists(Definitions))
            {
                Arguments += TEXT(" --definitions ") + Quote(Definitions);
            }
            if (FPaths::IsSamePath(Paths.CoreScriptsDir, PluginDir / TEXT("Scripts")))
            {
                // Bundled scripts have no checkout .luaurc. Project configuration can override these defaults.
                const FString ConfigDir = ProjectDir / TEXT("Intermediate/LuauFlow");
                const FString Config = ConfigDir / TEXT("Base.luaurc");
                const FString Defaults = FString::Printf(
                    TEXT("{\"languageMode\":\"strict\",\"aliases\":{\"luauflow\":\"%s\",\"luauflow-gen\":\"%s\",\"game\":\"%s\"}}"),
                    *(Paths.CoreScriptsDir / TEXT("LuauFlow")).ReplaceCharWithEscapedChar(),
                    *(Paths.CoreScriptsDir / TEXT("Generated")).ReplaceCharWithEscapedChar(),
                    *ProjectScripts.ReplaceCharWithEscapedChar());
                if (!IFileManager::Get().MakeDirectory(*ConfigDir, true) ||
                    !FFileHelper::SaveStringToFile(Defaults, *Config, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
                {
                    ReportFailure(LOCTEXT("LspConfigFailed", "Could not write the bundled Luau analysis configuration."));
                    return;
                }
                Arguments += TEXT(" --base-luaurc ") + Quote(Config);
            }
            Arguments += TEXT(" ") + Quote(Paths.CoreScriptsDir);
            if (FPaths::DirectoryExists(ProjectScripts))
            {
                Arguments += TEXT(" ") + Quote(ProjectScripts);
            }
        }
        else
        {
            const bool bSync = Tool == ETool::Sync;
            const FString& Script = bSync ? Paths.SyncScript : Paths.BufferGenerator;
            if (Script.IsEmpty())
            {
                ReportFailure(LOCTEXT("ToolMissing", "The LuauFlow Python script was not found."));
                return;
            }
            Program = FindPython(Arguments);
            if (Program.IsEmpty())
            {
                ReportFailure(LOCTEXT("PythonMissing", "Python 3 was not found. Add python.exe to PATH."));
                return;
            }
            if (bSync)
            {
                Arguments += Quote(Script) + TEXT(" --copy --clean");
            }
            else
            {
                Arguments += Paths.BuildBufferGeneratorArguments(ProjectDir, Tool == ETool::Validate);
            }
        }

        UE_LOG(LogLuauFlowEditor, Log, TEXT("Running \"%s\" %s"), *Program, *Arguments);
        if (!FPlatformProcess::CreatePipe(ReadPipe, WritePipe))
        {
            CloseToolHandles();
            ReportFailure(LOCTEXT("PipeFailed", "Could not create the external tool output pipe."));
            return;
        }
        Process = FPlatformProcess::CreateProc(*Program, *Arguments, false, true, true,
            nullptr, 0, *ProjectDir, WritePipe, nullptr, WritePipe);
        if (!Process.IsValid())
        {
            CloseToolHandles();
            ReportFailure(FText::Format(LOCTEXT("LaunchFailed", "Could not start {0}."),
                FText::FromString(Program)));
            return;
        }
        FPlatformProcess::ClosePipe(nullptr, WritePipe);
        WritePipe = nullptr;
        ActiveToolLabel = MoveTemp(Label);
    }

    void CloseToolHandles(bool bTerminate = false)
    {
        if (Process.IsValid())
        {
            if (bTerminate && FPlatformProcess::IsProcRunning(Process))
            {
                FPlatformProcess::TerminateProc(Process, true);
            }
            FPlatformProcess::CloseProc(Process);
        }
        if (ReadPipe || WritePipe)
        {
            FPlatformProcess::ClosePipe(ReadPipe, WritePipe);
            ReadPipe = WritePipe = nullptr;
        }
    }

    void PollTool()
    {
        if (!Process.IsValid())
        {
            return;
        }

        // Check liveness first so a completed process gets a final read before closing its pipe.
        const bool bRunning = FPlatformProcess::IsProcRunning(Process);
        TArray<uint8> Chunk;
        if (FPlatformProcess::ReadPipeToArray(ReadPipe, Chunk))
        {
            ToolOutput.Append(Chunk);
        }
        if (bRunning)
        {
            return;
        }

        int32 ExitCode = 0;
        const bool bHasExitCode = FPlatformProcess::GetProcReturnCode(Process, &ExitCode);
        CloseToolHandles();
        if (!ToolOutput.IsEmpty())
        {
            const FUtf8StringView Output(reinterpret_cast<const UTF8CHAR*>(ToolOutput.GetData()), ToolOutput.Num());
            UE_LOG(LogLuauFlowEditor, Log, TEXT("%s"), *FString(Output));
            ToolOutput.Reset();
        }
        if (!bHasExitCode)
        {
            ReportFailure(FText::Format(LOCTEXT("ExitCodeFailed", "Could not read the exit code for {0}."),
                ActiveToolLabel));
        }
        else if (ExitCode == 0)
        {
            Notify(FText::Format(LOCTEXT("ToolSuccess", "{0} completed."), ActiveToolLabel),
                SNotificationItem::CS_Success);
        }
        else
        {
            ReportFailure(FText::Format(LOCTEXT("ToolFailed", "{0} failed with exit code {1}. See the Output Log."),
                ActiveToolLabel, FText::AsNumber(ExitCode)));
        }
    }

    void ReportFailure(const FText& Message)
    {
        UE_LOG(LogLuauFlowEditor, Error, TEXT("%s"), *Message.ToString());
        Notify(Message, SNotificationItem::CS_Fail);
    }

    void StartWatching()
    {
        const FLuauFlowEditorToolPaths Paths = ResolvePaths();
        TArray<FString> Directories{ProjectDir};
        if (!Paths.CoreProtocolsDir.IsEmpty() && !FPaths::IsUnderDirectory(Paths.CoreProtocolsDir, ProjectDir))
        {
            Directories.Add(Paths.CoreProtocolsDir);
            Directories.Add(FPaths::GetPath(Paths.CoreProtocolsDir) / TEXT("include"));
        }
        if (!PluginDir.IsEmpty() && !FPaths::IsUnderDirectory(PluginDir, ProjectDir))
        {
            Directories.AddUnique(PluginDir);
        }
        if (IDirectoryWatcher* Watcher = FModuleManager::LoadModuleChecked<FDirectoryWatcherModule>(
            TEXT("DirectoryWatcher")).Get())
        {
            for (const FString& Directory : Directories)
            {
                FDelegateHandle Handle;
                if (FPaths::DirectoryExists(Directory) &&
                    Watcher->RegisterDirectoryChangedCallback_Handle(Directory,
                        IDirectoryWatcher::FDirectoryChanged::CreateRaw(this, &FLuauFlowEditorModule::OnFilesChanged), Handle))
                {
                    Watches.Add(Directory, Handle);
                }
            }
        }
    }

    void OnFilesChanged(const TArray<FFileChangeData>& Changes)
    {
        for (const FFileChangeData& Change : Changes)
        {
            const bool bSchema = Change.Filename.EndsWith(TEXT(".buffer.yaml"));
            const bool bHeader = Change.Filename.EndsWith(TEXT(".gen.hpp"));
            if (bSchema || bHeader)
            {
                bSchemaChanged |= bSchema;
                bHeaderChanged |= bHeader;
                NotifyAfter = FPlatformTime::Seconds() + 0.15;
            }
        }
    }

    TArray<ULuauFlowSubsystem*> RunningPIE(UWorld* OnlyWorld = nullptr) const
    {
        TArray<ULuauFlowSubsystem*> Subsystems;
        if (GEngine)
        {
            for (const FWorldContext& Context : GEngine->GetWorldContexts())
            {
                UWorld* World = Context.World();
                if (Context.WorldType == EWorldType::PIE && World && (!OnlyWorld || OnlyWorld == World))
                {
                    ULuauFlowSubsystem* Subsystem = SelectedSubsystem(Context);
                    if (Subsystem && Subsystem->GetVMState() == ELuauFlowVMState::Running)
                    {
                        Subsystems.Add(Subsystem);
                    }
                }
            }
        }
        return Subsystems;
    }

    void ShowReloadResult(const FLuauFlowHotReloadResult& Result)
    {
        const FString Diagnostics = FString::Join(Result.Diagnostics, TEXT("\n"));
        if (Result.Status != lf::HotReloadStatus::Ok)
        {
            UE_LOG(LogLuauFlowEditor, Warning, TEXT("%s"), *Diagnostics);
            Notify(FText::FromString(Diagnostics), SNotificationItem::CS_Fail);
        }
        else if (!Result.ReloadedModules.IsEmpty() || !Diagnostics.IsEmpty())
        {
            const FString Summary = FString::Printf(TEXT("LuauFlow reloaded %d modules and updated %d entities in %.1f ms."),
                Result.ReloadedModules.Num(), Result.MigratedEntities, Result.ElapsedMs);
            const FString Text = Diagnostics.IsEmpty() ? Summary : Summary + TEXT("\n") + Diagnostics;
            UE_LOG(LogLuauFlowEditor, Log, TEXT("%s"), *Text);
            Notify(FText::FromString(Text), Diagnostics.IsEmpty() ? SNotificationItem::CS_Success : SNotificationItem::CS_None);
        }
    }

    void ManualReload(const TArray<FString>& Modules, UWorld* World)
    {
        const auto Subsystems = RunningPIE(World && World->WorldType == EWorldType::PIE ? World : nullptr);
        if (Subsystems.IsEmpty())
        {
            const FText Message = LOCTEXT("NoReloadWorld", "Start PIE with a running LuauFlow subsystem to hot reload scripts.");
            UE_LOG(LogLuauFlowEditor, Warning, TEXT("%s"), *Message.ToString());
            Notify(Message, SNotificationItem::CS_Fail);
            return;
        }
        for (ULuauFlowSubsystem* Subsystem : Subsystems)
        {
            ShowReloadResult(Subsystem->ExecuteHotReloadNow(Modules));
        }
    }

    void OnScriptFilesChanged(const TArray<FFileChangeData>& Changes)
    {
        for (const FFileChangeData& Change : Changes)
        {
            if (!Change.Filename.EndsWith(TEXT(".luau"), ESearchCase::CaseSensitive) ||
                Change.Filename.EndsWith(TEXT(".tmp")) || Change.Filename.EndsWith(TEXT("~")))
            {
                continue;
            }
            FString Path = FPaths::ConvertRelativePathToFull(Change.Filename);
            FPaths::NormalizeFilename(Path);
            FPaths::CollapseRelativeDirectories(Path);
            for (auto* Flow : RunningPIE())
            {
                auto& Pending = ChangedScripts.FindOrAdd(Flow);
                if (Pending.Generation != Flow->GetRuntimeId()) Pending.Paths.Reset();
                Pending.Generation = Flow->GetRuntimeId();
                Pending.Paths.Add(Path);
            }
            ReloadAfter = FPlatformTime::Seconds() + 0.15;
        }
    }

    void TickScriptWatches()
    {
        const auto Subsystems = RunningPIE();
        TSet<FString> Roots;
        for (const ULuauFlowSubsystem* Subsystem : Subsystems)
        {
            if (!Subsystem->IsDeterministicExecution())
            {
                for (const auto& Root : Subsystem->GetScriptRoots())
                {
                    Roots.Add(Root.Value);
                }
            }
        }
        if (IDirectoryWatcher* Watcher = FModuleManager::GetModuleChecked<FDirectoryWatcherModule>(TEXT("DirectoryWatcher")).Get())
        {
            for (auto It = ScriptWatches.CreateIterator(); It; ++It)
            {
                if (!Roots.Contains(It.Key()))
                {
                    Watcher->UnregisterDirectoryChangedCallback_Handle(It.Key(), It.Value());
                    It.RemoveCurrent();
                }
            }
            for (const FString& Root : Roots)
            {
                FDelegateHandle Handle;
                if (!ScriptWatches.Contains(Root) && FPaths::DirectoryExists(Root) &&
                    Watcher->RegisterDirectoryChangedCallback_Handle(Root,
                        IDirectoryWatcher::FDirectoryChanged::CreateRaw(this, &FLuauFlowEditorModule::OnScriptFilesChanged), Handle))
                {
                    ScriptWatches.Add(Root, Handle);
                }
            }
        }
        if (ChangedScripts.IsEmpty() || FPlatformTime::Seconds() < ReloadAfter)
        {
            return;
        }
        for (auto It = ObservedReloads.CreateIterator(); It; ++It)
        {
            if (!It->IsValid())
            {
                It.RemoveCurrent();
            }
        }
        for (ULuauFlowSubsystem* Subsystem : Subsystems)
        {
            if (Subsystem->IsDeterministicExecution())
            {
                continue;
            }
            const auto* Pending = ChangedScripts.Find(Subsystem);
            if (!Pending || Pending->Generation != Subsystem->GetRuntimeId()) continue;
            TArray<FString> Modules;
            for (const auto& Root : Subsystem->GetScriptRoots())
            {
                const FString Prefix = Root.Value + TEXT("/");
                for (const FString& Path : Pending->Paths)
                {
                    if (FPaths::IsUnderDirectory(Path, Root.Value))
                    {
                        FString Relative = Path;
                        if (FPaths::MakePathRelativeTo(Relative, *Prefix))
                        {
                            Relative.RemoveFromEnd(TEXT(".luau"), ESearchCase::CaseSensitive);
                            Modules.AddUnique(TEXT("@") + Root.Key / Relative);
                        }
                    }
                }
            }
            if (Subsystem->RequestHotReload(Modules) && !ObservedReloads.Contains(Subsystem))
            {
                ObservedReloads.Add(Subsystem);
                Subsystem->OnHotReloadCompleteDelegate.AddRaw(this, &FLuauFlowEditorModule::ShowReloadResult);
            }
        }
        ChangedScripts.Reset();
    }

    static TArray<ULuauFlowSubsystem*> FindPIESubsystems()
    {
        TArray<ULuauFlowSubsystem*> Worlds;
        if (GEngine)
        {
            for (const FWorldContext& Context : GEngine->GetWorldContexts())
            {
                UWorld* World = Context.World();
                ULuauFlowSubsystem* Flow = World && World->WorldType == EWorldType::PIE
                    ? SelectedSubsystem(Context) : nullptr;
                if (Flow && (Flow->GetVMState() == ELuauFlowVMState::Running || Flow->GetVMState() == ELuauFlowVMState::DebugPaused))
                {
                    Worlds.Add(Flow);
                }
            }
        }
        return Worlds;
    }

    void ExportTypes()
    {
        FString Error;
        const auto Worlds = FindPIESubsystems();
        if (LuauFlowEditor::ExportTypeDefinitions(ProjectDir, PluginDir, Worlds, Error))
        {
            Notify(LOCTEXT("TypesExported", "Luau definitions exported to Saved/LuauFlow."), SNotificationItem::CS_Success);
        }
        else
        {
            ReportFailure(FText::FromString(Error));
        }
    }

    void OnEndPIE(bool)
    {
        ChangedScripts.Reset();
        if (DebugServer)
        {
            DebugServer->EndSession();
        }
    }

    void TickDebugger()
    {
        const int32 RequestedPort = DapEnable.GetValueOnGameThread() ? DapPort.GetValueOnGameThread() : 0;
        if (LastRuntime != SelectedRuntime.GetValueOnGameThread() || LastPIE != SelectedPIE.GetValueOnGameThread())
        {
            if (DebugServer) DebugServer->EndSession();
            ChangedScripts.Reset();
            LastRuntime = SelectedRuntime.GetValueOnGameThread();
            LastPIE = SelectedPIE.GetValueOnGameThread();
        }
        if (RequestedPort != LastDapPort)
        {
            DebugServer.Reset();
            LastDapPort = RequestedPort;
            if (RequestedPort > 0 && RequestedPort <= MAX_uint16)
            {
                DebugServer = LuauFlowEditor::StartDebugServer(static_cast<uint16>(RequestedPort), []()
                {
                    for (ULuauFlowSubsystem* Flow : FindPIESubsystems())
                    {
                        if (!Flow->IsDeterministicExecution() && Flow->GetWorld()->GetNetMode() != NM_Client)
                        {
                            return Flow;
                        }
                    }
                    return static_cast<ULuauFlowSubsystem*>(nullptr);
                });
            }
            if (RequestedPort)
            {
                if (DebugServer)
                {
                    UE_LOG(LogLuauFlowEditor, Display, TEXT("LuauFlow DAP listening on 127.0.0.1:%d"), RequestedPort);
                }
                else
                {
                    UE_LOG(LogLuauFlowEditor, Warning, TEXT("Could not listen for LuauFlow DAP on 127.0.0.1:%d"), RequestedPort);
                }
            }
        }
        if (DebugServer)
        {
            DebugServer->Tick();
        }
    }

    bool Tick(float)
    {
        TickDebugger();
        PollTool();
        if (bWatchFiles)
        {
            TickScriptWatches();
        }
        if ((bSchemaChanged || bHeaderChanged) && FPlatformTime::Seconds() >= NotifyAfter)
        {
            if (bSchemaChanged && bHeaderChanged)
            {
                Notify(LOCTEXT("SchemaAndHeaderChanged", "Buffer schemas and generated headers changed. Regenerate the protocols and recompile C++ or run Live Coding."),
                    SNotificationItem::CS_None);
            }
            else if (bSchemaChanged)
            {
                Notify(LOCTEXT("SchemaChanged", "Buffer schemas changed. Use Tools > LuauFlow > Generate Buffer Protocols."),
                    SNotificationItem::CS_None);
            }
            else
            {
                Notify(LOCTEXT("HeaderChanged", "Generated Buffer headers changed. Recompile C++ or run Live Coding."),
                    SNotificationItem::CS_None);
            }
            bSchemaChanged = bHeaderChanged = false;
        }
        return true;
    }

    FString ProjectDir;
    FString PluginDir;
    FText ActiveToolLabel;
    FProcHandle Process;
    void* ReadPipe = nullptr;
    void* WritePipe = nullptr;
    TArray<uint8> ToolOutput;
    FTSTicker::FDelegateHandle Ticker;
    FDelegateHandle EndPIE;
    TUniquePtr<LuauFlowEditor::IDebugServer> DebugServer;
    FString LastRuntime;
    int32 LastPIE = -1;
    int32 LastDapPort = 0;
    TMap<FString, FDelegateHandle> Watches;
    TMap<FString, FDelegateHandle> ScriptWatches;
    TSet<TWeakObjectPtr<ULuauFlowSubsystem>> ObservedReloads;
    struct FPendingScripts
    {
        uint64 Generation = 0;
        TSet<FString> Paths;
    };
    TMap<TWeakObjectPtr<ULuauFlowSubsystem>, FPendingScripts> ChangedScripts;
    IConsoleObject* ReloadCommand = nullptr;
    double ReloadAfter = 0;
    double NotifyAfter = 0;
    bool bSchemaChanged = false;
    bool bHeaderChanged = false;
    bool bWatchFiles = false;
#if ENABLE_VISUAL_LOG && !UE_BUILD_SHIPPING
    FLuauFlowEditorVisLog VisLog;
#endif
};

IMPLEMENT_MODULE(FLuauFlowEditorModule, LuauFlowEditor);

#undef LOCTEXT_NAMESPACE
