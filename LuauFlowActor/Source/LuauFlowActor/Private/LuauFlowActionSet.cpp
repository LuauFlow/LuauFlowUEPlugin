// Copyright 2026 TXH Cat. Licensed under the Apache License, Version 2.0.
#include "LuauFlowActionSet.h"

#include "Animation/AnimMontage.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(LuauFlowActionSet)

UAnimMontage* ULuauFlowActionSet::FindMontage(uint8 ActionId) const
{
    const TObjectPtr<UAnimMontage>* Montage = ActionId != 0 ? Montages.Find(ActionId) : nullptr;
    return Montage ? Montage->Get() : nullptr;
}
