// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#pragma once

#include "LuauFlowTypes.h"

class UMassLuauFlowStepProcessor;

class ILuauFlowStepDriver
{
public:
    virtual ~ILuauFlowStepDriver() = default;

    // Mode and ID remain stable while registered. IDs are nonzero and unique within the world.
    virtual ELuauFlowStepDriver GetDriverMode() const = 0;
    virtual uint64 GetDriverId() const = 0;
    virtual void OnSelected(ULuauFlowSubsystem* Subsystem, FLuauFlowStepDriverToken Token) = 0;
    virtual void OnDeselected() = 0;
};

class FMassStepConsumerKey final
{
    friend class UMassLuauFlowStepProcessor;
    friend class ULuauFlowSubsystem;
#if WITH_DEV_AUTOMATION_TESTS
    friend class FLuauFlowExternalFrameQueueTest;
#endif

    explicit FMassStepConsumerKey(const ILuauFlowStepDriver& InProvider) : Provider(&InProvider) {}

    const ILuauFlowStepDriver* Provider;
};

struct FLuauFlowPendingExternalFrame
{
    uint32 LogicalFrameIndex = 0;
    double LogicDeltaTime = 0.0;
};
