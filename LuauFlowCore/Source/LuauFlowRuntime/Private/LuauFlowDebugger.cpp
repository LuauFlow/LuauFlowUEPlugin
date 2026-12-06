// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#include "LuauFlowSubsystem.h"

#if WITH_EDITOR

#include "Containers/StringConv.h"

namespace
{
FString CopyDebugText(std::string_view Text)
{
    if (Text.empty())
    {
        return {};
    }
    const FUTF8ToTCHAR Converted(Text.data(), static_cast<int32>(Text.size()));
    return FString(Converted.Length(), Converted.Get());
}

void AppendDebugVariable(void* Context, const lf::DebugVariableView& Variable)
{
    auto& Out = *static_cast<TArray<FLuauFlowDebugVariable>*>(Context);
    Out.Add({CopyDebugText(Variable.Name), CopyDebugText(Variable.Value), CopyDebugText(Variable.Type), Variable.TableId});
}
}

bool ULuauFlowSubsystem::AttachDebugger()
{
    check(IsInGameThread());
    return Runtime && !bInStep && !bHotReloading && !bDeinitializing && VMState == ELuauFlowVMState::Running &&
        Runtime->SetDebuggerAttached(true);
}

void ULuauFlowSubsystem::DetachDebugger()
{
    check(IsInGameThread());
    if (Runtime && !bInStep && !bHotReloading && !bDeinitializing && Runtime->SetDebuggerAttached(false) &&
        VMState == ELuauFlowVMState::DebugPaused)
    {
        ResumeDebugStep();
    }
}

bool ULuauFlowSubsystem::SetDebugBreakpoints(const FString& Source, TArray<FLuauFlowDebugBreakpoint>& Breakpoints)
{
    check(IsInGameThread());
    if (!Runtime || bInStep || bHotReloading)
    {
        return false;
    }
    std::vector<lf::DebugBreakpoint> Native;
    Native.reserve(Breakpoints.Num());
    for (const auto& Breakpoint : Breakpoints)
    {
        Native.push_back({Breakpoint.Line, TCHAR_TO_UTF8(*Breakpoint.Condition)});
    }
    if (!Runtime->SetDebugBreakpoints(TCHAR_TO_UTF8(*Source), Native))
    {
        return false;
    }
    for (int32 Index = 0; Index < Breakpoints.Num(); ++Index)
    {
        Breakpoints[Index].bAccepted = Native[Index].Accepted;
        Breakpoints[Index].ResolvedLine = Native[Index].ResolvedLine;
    }
    return true;
}

bool ULuauFlowSubsystem::RequestDebugPause()
{
    check(IsInGameThread());
    return Runtime && !bInStep && !bHotReloading && Runtime->RequestDebugPause();
}

bool ULuauFlowSubsystem::ResumeDebugStep(ELuauFlowDebugResume Mode)
{
    return ResumeDebugStepInternal(Mode);
}

ELuauFlowDebugStop ULuauFlowSubsystem::GetDebugStopReason() const
{
    check(IsInGameThread());
    return Runtime ? static_cast<ELuauFlowDebugStop>(Runtime->GetDebugStopReason()) : ELuauFlowDebugStop::Pause;
}

void ULuauFlowSubsystem::GetDebugStack(TArray<FLuauFlowDebugFrame>& OutFrames) const
{
    check(IsInGameThread());
    OutFrames.Reset();
    if (Runtime && !bInStep)
    {
        Runtime->GetDebugStack([](void* Context, const lf::DebugStackFrameView& Frame)
        {
            auto& Out = *static_cast<TArray<FLuauFlowDebugFrame>*>(Context);
            Out.Add({Frame.Id, CopyDebugText(Frame.Source), CopyDebugText(Frame.Name), Frame.Line});
        }, &OutFrames);
    }
}

bool ULuauFlowSubsystem::GetDebugVariables(int32 FrameId, bool bUpvalues, TArray<FLuauFlowDebugVariable>& OutVariables)
{
    check(IsInGameThread());
    OutVariables.Reset();
    return Runtime && !bInStep && Runtime->GetDebugVariables(FrameId,
        bUpvalues ? lf::DebugScope::Upvalues : lf::DebugScope::Locals, AppendDebugVariable, &OutVariables);
}

bool ULuauFlowSubsystem::GetDebugTable(int32 TableId, TArray<FLuauFlowDebugVariable>& OutVariables)
{
    check(IsInGameThread());
    OutVariables.Reset();
    return Runtime && !bInStep && Runtime->GetDebugTable(TableId, AppendDebugVariable, &OutVariables);
}

#endif
