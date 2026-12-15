// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#pragma once

#include "LuauFlowPresentationTypes.h"
#include "UObject/Interface.h"
#include "luauflow/generated/Core.buffer.gen.hpp"
#include "LuauFlowMigrationTarget.generated.h"

UINTERFACE(MinimalAPI, meta = (CannotImplementInterfaceInBlueprint))
class ULuauFlowMigrationTarget : public UInterface
{
    GENERATED_BODY()
};

class LUAUFLOWRUNTIME_API ILuauFlowMigrationTarget
{
    GENERATED_BODY()

public:
    virtual uint32 GetMigrationRuntimeKey() const { return 0; }
    // Prepare an unbound receiver for BindMigratedHandle once Rebind commits.
    virtual bool CanCommitMigrationTarget() const { return true; }
    virtual bool PrepareForMigrationTarget(FLuauFlowHandle IncomingHandle) { return false; }
    virtual bool GetMigrationSourceHandle(FLuauFlowHandle& OutHandle, uint16& OutHostEpoch) const { return false; }

    virtual void BindMigratedHandle(FLuauFlowHandle ExistingHandle, uint16 NewHostEpoch,
        const FLuauFlowSyncedState* OptionalState) = 0;
    virtual void DetachForMigration(FLuauFlowHandle& OutHandle, bool& bOutHasState,
        FLuauFlowSyncedState& OutState) = 0;

    virtual lf::gen::Core::MigrationHandoffPolicy QueryMigrationHandoffPolicy(uint32 ActiveToken) const
    {
        return lf::gen::Core::MigrationHandoffPolicy::Cancel;
    }
    // A true result promises to adopt the replacement ticket for ActiveToken. The query is read-only.
    virtual bool CanAcceptContinuedTicket(uint32 ActiveToken) const { return false; }
    virtual void CancelActiveForMigration(uint32 ActiveToken) {}
    virtual void NotifyMigrationTicketIssued(const FLuauFlowActionTicket& NewTicket) {}
};
